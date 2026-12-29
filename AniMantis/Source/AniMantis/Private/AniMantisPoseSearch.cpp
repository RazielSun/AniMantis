// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "AniMantisPoseSearch.h"

#include "PoseSearch/PoseSearchDatabase.h"

bool AniMantisPoseSearch::ParseBiasOption(const FString& Argument, FAniMantisDatabaseBias& InOut, FString& OutWhy)
{
	FString Key;
	FString Text;
	if (!Argument.Split(TEXT("="), &Key, &Text))
	{
		return false;
	}
	TOptional<float>* Slot = Key.Equals(TEXT("base_bias"), ESearchCase::CaseSensitive) ? &InOut.Base
		: Key.Equals(TEXT("continuing_bias"), ESearchCase::CaseSensitive) ? &InOut.Continuing
		: Key.Equals(TEXT("looping_bias"), ESearchCase::CaseSensitive) ? &InOut.Looping : nullptr;
	if (!Slot)
	{
		OutWhy += FString::Printf(TEXT("unknown option '%s' (base_bias, continuing_bias, looping_bias); "), *Key);
		return true;
	}
	if (Text.IsEmpty() || !Text.IsNumeric())
	{
		OutWhy += FString::Printf(TEXT("'%s' needs a number; "), *Argument);
		return true;
	}
	const float Value = FCString::Atof(*Text);
	if (!FMath::IsFinite(Value))
	{
		OutWhy += FString::Printf(TEXT("'%s' needs a finite number; "), *Argument);
		return true;
	}
	*Slot = Value;
	return true;
}

void AniMantisPoseSearch::ApplyBias(UPoseSearchDatabase& Database, const FAniMantisDatabaseBias& Bias)
{
	if (Bias.Base.IsSet())
	{
		Database.BaseCostBias = Bias.Base.GetValue();
	}
	if (Bias.Continuing.IsSet())
	{
		Database.ContinuingPoseCostBias = Bias.Continuing.GetValue();
	}
	if (Bias.Looping.IsSet())
	{
		Database.LoopingCostBias = Bias.Looping.GetValue();
	}
}

#if WITH_EDITOR

#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Modules/ModuleManager.h"
#include "Misc/PackageName.h"
#include "PoseSearch/PoseSearchDatabase.h"
#include "PoseSearch/PoseSearchDerivedData.h"
#include "PoseSearch/PoseSearchSchema.h"
#include "StructUtils/InstancedStruct.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "Runtime/Launch/Resources/Version.h"

UPoseSearchDatabase* AniMantisPoseSearch::MakeDatabase(UObject* SchemaOuter, const FName SchemaName, UObject* DatabaseOuter,
	const FName DatabaseName, USkeleton& Skeleton, TConstArrayView<UAnimationAsset*> Clips, const EObjectFlags Flags, FString& OutWhy,
	const FAniMantisDatabaseBias& Bias)
{
	if (Clips.IsEmpty())
	{
		OutWhy = TEXT("no clips");
		return nullptr;
	}
	UPoseSearchSchema* Schema = NewObject<UPoseSearchSchema>(SchemaOuter, SchemaName, Flags);
	Schema->AddSkeleton(&Skeleton);
	Schema->AddDefaultChannels();
	Schema->PostEditChange();

	UPoseSearchDatabase* Database = NewObject<UPoseSearchDatabase>(DatabaseOuter, DatabaseName, Flags);
	Database->Schema = Schema;
	for (UAnimationAsset* Clip : Clips)
	{
#if ENGINE_MAJOR_VERSION > 5 || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 7)
		// 5.7+: one entry type for every asset kind (the FInstancedStruct overload upgrades only legacy types).
		FPoseSearchDatabaseAnimationAsset Entry;
		Entry.AnimAsset = Clip;
		Database->AddAnimationAsset(Entry);
#else
		// 5.6: an entry type per asset kind; AniMantis builds sequence databases.
		UAnimSequence* Sequence = Cast<UAnimSequence>(Clip);
		if (!Sequence)
		{
			continue;
		}
		FPoseSearchDatabaseSequence Entry;
		Entry.Sequence = Sequence;
		// Make<T> explicitly: Make(nonConstValue) would pick the forwarding overload.
		Database->AddAnimationAsset(FInstancedStruct::Make<FPoseSearchDatabaseSequence>(Entry));
#endif
	}
	ApplyBias(*Database, Bias);
	Database->PostEditChange();
	return Database;
}

bool AniMantisPoseSearch::BuildIndexNow(const UPoseSearchDatabase& Database)
{
	using namespace UE::PoseSearch;
	return FAsyncPoseSearchDatabasesManagement::RequestAsyncBuildIndex(&Database,
		ERequestAsyncBuildFlag::NewRequest | ERequestAsyncBuildFlag::WaitForCompletion) == EAsyncBuildIndexResult::Success;
}

TArray<UAnimationAsset*> AniMantisPoseSearch::ResolveClips(TConstArrayView<FString> Arguments, FString& OutWhy)
{
	TArray<UAnimationAsset*> Clips;
	IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	for (const FString& Argument : Arguments)
	{
		if (!Argument.Contains(TEXT("*")))
		{
			if (UAnimationAsset* Clip = LoadObject<UAnimationAsset>(nullptr, *Argument))
			{
				Clips.AddUnique(Clip);
			}
			else
			{
				OutWhy += FString::Printf(TEXT("no animation %s; "), *Argument);
			}
			continue;
		}
		const FString Folder = FPaths::GetPath(Argument);
		const FString Pattern = FPaths::GetCleanFilename(Argument);
		TArray<FAssetData> Assets;
		Registry.GetAssetsByPath(FName(*Folder), Assets, false);
		int32 Matched = 0;
		for (const FAssetData& Asset : Assets)
		{
			if (Asset.AssetName.ToString().MatchesWildcard(Pattern))
			{
				if (UAnimSequence* Sequence = Cast<UAnimSequence>(Asset.GetAsset()))
				{
					Clips.AddUnique(Sequence);
					++Matched;
				}
			}
		}
		if (Matched == 0)
		{
			OutWhy += FString::Printf(TEXT("%s matched no sequence; "), *Argument);
		}
	}
	return Clips;
}

FString AniMantisPoseSearch::SaveDatabaseAssets(const FString& Folder, const FString& BaseName, USkeleton& Skeleton,
	TConstArrayView<UAnimationAsset*> Clips, FString& OutWhy, const FAniMantisDatabaseBias& Bias)
{
	const FString SchemaPackageName = Folder / (TEXT("PSS_") + BaseName);
	const FString DatabasePackageName = Folder / (TEXT("PSD_") + BaseName);
	UPackage* SchemaPackage = CreatePackage(*SchemaPackageName);
	UPackage* DatabasePackage = CreatePackage(*DatabasePackageName);
	UPoseSearchDatabase* Database = MakeDatabase(SchemaPackage, FName(FPackageName::GetShortName(SchemaPackageName)), DatabasePackage,
		FName(FPackageName::GetShortName(DatabasePackageName)), Skeleton, Clips, RF_Public | RF_Standalone, OutWhy, Bias);
	if (!Database)
	{
		return FString();
	}
	UObject* Schema = const_cast<UPoseSearchSchema*>(Database->Schema.Get());
	FAssetRegistryModule::AssetCreated(Schema);
	FAssetRegistryModule::AssetCreated(Database);
	if (!BuildIndexNow(*Database))
	{
		OutWhy = TEXT("the search index did not build");
		return FString();
	}
	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	for (const TPair<UPackage*, UObject*>& Item : {TPair<UPackage*, UObject*>(SchemaPackage, Schema), TPair<UPackage*, UObject*>(DatabasePackage, Database)})
	{
		Item.Key->MarkPackageDirty();
		const FString File = FPackageName::LongPackageNameToFilename(Item.Key->GetName(), FPackageName::GetAssetPackageExtension());
		if (!UPackage::SavePackage(Item.Key, Item.Value, *File, Args))
		{
			OutWhy = FString::Printf(TEXT("could not save %s"), *File);
			return FString();
		}
	}
	return Database->GetPathName();
}

#endif // WITH_EDITOR
