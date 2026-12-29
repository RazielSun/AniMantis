// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "AniMantisMirrorTable.h"

#if WITH_EDITOR

#include "Animation/AnimationSettings.h"
#include "Animation/MirrorDataTable.h"
#include "Animation/Skeleton.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Misc/PackageName.h"
#include "Runtime/Launch/Resources/Version.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

UMirrorDataTable* AniMantisMirrorTable::Make(UObject* Outer, const FName Name, USkeleton& Skeleton, const EObjectFlags Flags, FString& OutWhy)
{
	UMirrorDataTable* Table = NewObject<UMirrorDataTable>(Outer, Name, Flags);
	Table->RowStruct = FMirrorTableRow::StaticStruct(); // the asset factory sets it; NewObject does not
	Table->Skeleton = &Skeleton;
	Table->MirrorAxis = EAxis::X;
	// The asset factory copies the project's find / replace rules; NewObject leaves them empty (every bone maps to itself).
	if (const UAnimationSettings* Settings = UAnimationSettings::Get(); Settings && !Settings->MirrorFindReplaceExpressions.IsEmpty())
	{
		Table->MirrorFindReplaceExpressions = Settings->MirrorFindReplaceExpressions;
	}
	else
	{
		for (const TPair<const TCHAR*, const TCHAR*>& Pair : {TPair<const TCHAR*, const TCHAR*>(TEXT("_l"), TEXT("_r")), TPair<const TCHAR*, const TCHAR*>(TEXT("_r"), TEXT("_l")),
			TPair<const TCHAR*, const TCHAR*>(TEXT("_L"), TEXT("_R")), TPair<const TCHAR*, const TCHAR*>(TEXT("_R"), TEXT("_L"))})
		{
			Table->MirrorFindReplaceExpressions.Add(FMirrorFindReplaceExpression(Pair.Key, Pair.Value, EMirrorFindReplaceMethod::Suffix));
		}
		for (const TPair<const TCHAR*, const TCHAR*>& Pair : {TPair<const TCHAR*, const TCHAR*>(TEXT("l_"), TEXT("r_")), TPair<const TCHAR*, const TCHAR*>(TEXT("r_"), TEXT("l_"))})
		{
			Table->MirrorFindReplaceExpressions.Add(FMirrorFindReplaceExpression(Pair.Key, Pair.Value, EMirrorFindReplaceMethod::Prefix));
		}
	}
#if ENGINE_MAJOR_VERSION > 5 || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 8)
	Table->UpdateFromFindReplaceExpressions(UMirrorDataTable::FFindReplaceOptions::AddMissingOnly());
#else
	Table->FindReplaceMirroredNames();
#endif
	Table->PostEditChange(); // fills the runtime mirror arrays (FillMirrorArrays is protected)
	if (Table->GetRowMap().IsEmpty())
	{
		OutWhy = FString::Printf(TEXT("no mirrored bone pairs found on %s (left / right naming rules in the animation settings)"), *Skeleton.GetName());
		return nullptr;
	}
	return Table;
}

FString AniMantisMirrorTable::Save(const FString& Folder, const FString& Name, USkeleton& Skeleton, FString& OutWhy)
{
	const FString PackageName = Folder / (TEXT("MDT_") + Name);
	UPackage* Package = CreatePackage(*PackageName);
	UMirrorDataTable* Table = Make(Package, FName(FPackageName::GetShortName(PackageName)), Skeleton, RF_Public | RF_Standalone, OutWhy);
	if (!Table)
	{
		return FString();
	}
	FAssetRegistryModule::AssetCreated(Table);
	Package->MarkPackageDirty();
	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	const FString File = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
	if (!UPackage::SavePackage(Package, Table, *File, Args))
	{
		OutWhy = FString::Printf(TEXT("could not save %s"), *File);
		return FString();
	}
	return Table->GetPathName();
}

#endif // WITH_EDITOR
