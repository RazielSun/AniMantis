// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "AniMantisGraphAssetsCommandlet.h"

#include "AniMantisGraphAsset.h"
#include "AniMantisLog.h"
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AniMantisGraphAssetsCommandlet)

UAniMantisGraphAssetsCommandlet::UAniMantisGraphAssetsCommandlet()
{
	IsClient = false;
	IsEditor = true;
	IsServer = false;
	LogToConsole = true;
}

int32 UAniMantisGraphAssetsCommandlet::Main(const FString& Params)
{
#if WITH_EDITOR
	const bool bCheck = FParse::Param(*Params, TEXT("check"));
	const bool bCreate = FParse::Param(*Params, TEXT("create"));
	FString Folder = TEXT("/Game/AniMantis/Graphs");
	FParse::Value(*Params, TEXT("folder="), Folder);

	IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	Registry.SearchAllAssets(true);
	TArray<FAssetData> Assets;
	Registry.GetAssetsByClass(UAniMantisGraphAsset::StaticClass()->GetClassPathName(), Assets, true);

	// Source file -> folder of the asset that already stands for it.
	TMap<FString, FString> Existing;
	int32 Stale = 0;
	int32 Missing = 0;
	for (const FAssetData& Data : Assets)
	{
		UAniMantisGraphAsset* Asset = Cast<UAniMantisGraphAsset>(Data.GetAsset());
		if (!Asset || Asset->SourceFile.IsEmpty())
		{
			continue;
		}
		Existing.Add(Asset->SourceFile, FPackageName::GetLongPackagePath(Data.PackageName.ToString()));
		if (!FPaths::FileExists(FPaths::ProjectDir() / Asset->SourceFile))
		{
			UE_LOG(LogAniMantis, Warning, TEXT("AniMantisGraphAssets: %s names %s, which is not on disk"), *Data.PackageName.ToString(), *Asset->SourceFile);
			++Missing;
			continue;
		}
		if (!bCheck)
		{
			continue; // SaveFromFile below decides (a refresh here would leave text in memory, read as an older save)
		}
		// The saved asset is the file path plus the resources (its text is not saved): stale when the file now names
		// other resources, or when it is an older save that still carries the text. Refreshed in memory only.
		const bool bOldSave = !Asset->Source.IsEmpty();
		const TArray<TObjectPtr<UObject>> OldResources = Asset->Resources;
		FString Why;
		if (!Asset->RefreshFromSource(Why) || bOldSave || OldResources != Asset->Resources)
		{
			UE_LOG(LogAniMantis, Display, TEXT("AniMantisGraphAssets: %s is stale (%s)"), *Data.PackageName.ToString(),
				!Why.IsEmpty() ? *Why : bOldSave ? TEXT("an older save with the graph text") : TEXT("its resources changed"));
			++Stale;
		}
	}
	TArray<FString> Uncovered;
	for (const FString& File : UAniMantisGraphAsset::CollectProjectGraphFiles())
	{
		if (!Existing.Contains(File))
		{
			Uncovered.Add(File);
		}
	}
	if (bCheck)
	{
		for (const FString& File : Uncovered)
		{
			UE_LOG(LogAniMantis, Display, TEXT("AniMantisGraphAssets: %s has no graph asset"), *File);
		}
		UE_LOG(LogAniMantis, Display, TEXT("AniMantisGraphAssets check: %d assets, %d stale, %d without a source file, %d sources without an asset"),
			Existing.Num(), Stale, Missing, Uncovered.Num());
		// An asset whose source is gone cannot cook, so it fails the check too.
		return Stale > 0 || Missing > 0 ? 1 : 0;
	}

	int32 Saved = 0;
	int32 Failed = 0;
	auto Make = [&Saved, &Failed](const FString& File, const FString& InFolder)
	{
		FString Why;
		bool bSaved = false;
		if (UAniMantisGraphAsset::SaveFromFile(File, InFolder, Why, &bSaved).IsEmpty())
		{
			UE_LOG(LogAniMantis, Error, TEXT("AniMantisGraphAssets: %s failed: %s"), *File, *Why);
			++Failed;
		}
		else if (bSaved)
		{
			UE_LOG(LogAniMantis, Display, TEXT("AniMantisGraphAssets: saved the graph asset of %s"), *File);
			++Saved;
		}
	};
	for (const TPair<FString, FString>& Pair : Existing)
	{
		if (FPaths::FileExists(FPaths::ProjectDir() / Pair.Key))
		{
			Make(Pair.Key, Pair.Value);
		}
	}
	if (bCreate)
	{
		for (const FString& File : Uncovered)
		{
			Make(File, Folder);
		}
	}
	UE_LOG(LogAniMantis, Display, TEXT("AniMantisGraphAssets: %d saved, %d failed, %d without a source file, %d assets, %d sources without an asset%s"),
		Saved, Failed, Missing, Existing.Num(), bCreate ? 0 : Uncovered.Num(), bCreate ? TEXT("") : TEXT(" (-create makes them)"));
	return Failed > 0 || Missing > 0 ? 1 : 0;
#else
	return 1;
#endif
}
