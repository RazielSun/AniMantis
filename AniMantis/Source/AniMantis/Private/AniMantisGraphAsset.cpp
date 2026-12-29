// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "AniMantisGraphAsset.h"

#include <atomic>

#include "AniMantisLog.h"
#include "Compiler/AniMantisSourcePath.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_EDITOR
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Cooker/CookDependency.h"
#include "Cooker/CookEvents.h"
#include "Modules/ModuleManager.h"
#include "Misc/PackageName.h"
#include "UObject/ObjectSaveContext.h"
#include "UObject/SavePackage.h"
#endif

#include UE_INLINE_GENERATED_CPP_BY_NAME(AniMantisGraphAsset)

namespace AniMantisGraphAssetPrivate
{
	struct FEntry
	{
		/** UAniMantisGraphAsset::GetSourceRevision of the text compiled. */
		uint32 Revision = 0;
		uint32 Environment = 0;
		FAniMantisDefinitionPtr Definition;
		/** The asset stays loaded once used (no synchronous package load on the next spawn after a GC). */
		TStrongObjectPtr<const UAniMantisGraphAsset> Asset;
	};

	/** Game thread only (like the file cache): asset path -> definition of its text. */
	TMap<FString, FEntry>& Cache()
	{
		static TMap<FString, FEntry> Entries;
		return Entries;
	}

	void Fail(FAniMantisDiagnosticList& Out, const FString& Path, const FString& Message)
	{
		FAniMantisDiagnostic D;
		D.SourcePath = Path;
		D.Code = EAniMantisDiagnosticCode::GraphAssetNotFound;
		D.Message = Message;
		Out.Add(MoveTemp(D));
	}
}

void UAniMantisGraphAsset::PostLoad()
{
	Super::PostLoad();
	// Cooked data only: the editor computes folded layouts itself (and an editor-saved asset carries none).
	if (FPlatformProperties::RequiresCookedData() && !FoldedLayouts.IsEmpty() && IsInGameThread())
	{
		UAniMantisFoldedData::RegisterCookedLayouts(FoldedLayouts, GetPathName());
	}
}

uint32 UAniMantisGraphAsset::NextSourceRevision()
{
	static std::atomic<uint32> Counter{0};
	return Counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

void UAniMantisGraphAsset::SetSource(const FString& Text)
{
	Source = Text;
	SourceRevision = NextSourceRevision();
}

#if WITH_EDITOR
void UAniMantisGraphAsset::PostEditChangeProperty(FPropertyChangedEvent& Event)
{
	Super::PostEditChangeProperty(Event);
	SourceRevision = NextSourceRevision();
}
#endif

void UAniMantisGraphAsset::Serialize(FArchive& Ar)
{
#if WITH_EDITOR
	// An editor save of an asset with a SourceFile leaves the text out (header); a cook keeps it (ModifyCook refreshed it).
	if (Ar.IsSaving() && Ar.IsPersistent() && !Ar.IsCooking() && !Ar.IsTransacting() && !SourceFile.IsEmpty())
	{
		FString Text = MoveTemp(Source);
		Source.Reset();
		Super::Serialize(Ar);
		Source = MoveTemp(Text);
		return;
	}
#endif
	Super::Serialize(Ar);
}

void UAniMantisGraphAsset::ReleaseCache()
{
	AniMantisGraphAssetPrivate::Cache().Reset();
}

bool UAniMantisGraphAsset::IsAssetPath(const FString& GraphPath)
{
	return GraphPath.StartsWith(TEXT("/")) && !GraphPath.EndsWith(TEXT(".xml"), ESearchCase::IgnoreCase) && !GraphPath.EndsWith(TEXT(".ng"), ESearchCase::IgnoreCase);
}

FString UAniMantisGraphAsset::TextSourcePath(const FString& GraphPath, const FString& Text)
{
	// A text-only asset names no file, and readers are chosen by extension: a NodeLang header ("#! nodelang", after
	// an optional BOM and leading whitespace) marks NodeLang text, anything else is read as XML, as before.
	int32 At = 0;
	if (Text.Len() > 0 && Text[0] == 0xFEFF)
	{
		++At;
	}
	while (At < Text.Len() && FChar::IsWhitespace(Text[At]))
	{
		++At;
	}
	return Text.Mid(At, 11).StartsWith(TEXT("#!"), ESearchCase::CaseSensitive) && Text.Mid(At, 40).Contains(TEXT("nodelang"))
		? GraphPath + TEXT(".ng") : GraphPath;
}

FAniMantisDefinitionPtr UAniMantisGraphAsset::CompileCached(const FString& GraphPath, FAniMantisDiagnosticList& Out, const bool bForceRecompile)
{
	using namespace AniMantisGraphAssetPrivate;
	check(IsInGameThread());
	Out.Reset(FAniMantisCompileLimits().MaxDiagnostics);
#if WITH_EDITOR
	const UAniMantisGraphAsset* Asset = LoadObject<UAniMantisGraphAsset>(nullptr, *GraphPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
#else
	// A game never reloads a package, so the asset the cache keeps alive is the one at GraphPath: no load by
	// string per spawn and weapon swap.
	const FEntry* Known = bForceRecompile ? nullptr : Cache().Find(GraphPath);
	const UAniMantisGraphAsset* Asset = Known && Known->Asset ? Known->Asset.Get() : LoadObject<UAniMantisGraphAsset>(nullptr, *GraphPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
#endif
	if (!Asset)
	{
		Fail(Out, GraphPath, TEXT("graph asset not found (an AniMantisGraphAsset object path, e.g. /Game/AniMantis/Graphs/GA_unarmed.GA_unarmed)"));
		return nullptr;
	}
#if WITH_EDITOR
	// The editor follows the XML: same cache as a file path, and editing the file hot-reloads.
	if (!Asset->SourceFile.IsEmpty() && FPaths::FileExists(FPaths::ProjectDir() / Asset->SourceFile))
	{
		Cache().FindOrAdd(GraphPath).Asset.Reset(Asset);
		return AniMantisCompiler::CompileFileCached(Asset->SourceFile, Out, bForceRecompile);
	}
#endif
	// The text's revision, not a hash of it (36 KB for a large graph, per spawn and weapon swap, per layer).
	const uint32 Revision = Asset->GetSourceRevision();
	const uint32 Environment = AniMantisCompiler::EnvironmentStamp();
	if (!bForceRecompile)
	{
		if (const FEntry* Entry = Cache().Find(GraphPath); Entry && Entry->Revision == Revision && Entry->Environment == Environment && Entry->Asset.Get() == Asset)
		{
			return Entry->Definition;
		}
	}
	const FString SourcePath = Asset->SourceFile.IsEmpty() ? UAniMantisGraphAsset::TextSourcePath(GraphPath, Asset->Source) : Asset->SourceFile;
	FAniMantisDefinitionPtr Definition = AniMantisCompiler::CompileString(SourcePath, Asset->Source, Out);
	if (Definition.IsValid() && !Out.HasErrors())
	{
		FEntry& Entry = Cache().FindOrAdd(GraphPath);
		Entry.Revision = Revision;
		Entry.Environment = Environment;
		Entry.Definition = Definition;
		Entry.Asset.Reset(Asset);
	}
	return Definition;
}

#if WITH_EDITOR

bool UAniMantisGraphAsset::RefreshFromSource(FString& OutWhy)
{
	FAniMantisDiagnosticList Diagnostics;
	FString Relative;
	FString Absolute;
	if (!AniMantisSourcePath::Normalize(SourceFile, FPaths::ProjectDir(), Relative, Absolute, Diagnostics))
	{
		OutWhy = Diagnostics.Items.Num() ? Diagnostics.Items[0].ToString() : TEXT("bad source path");
		return false;
	}
	ReadSourceFiles = {Absolute};
	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *Absolute))
	{
		OutWhy = FString::Printf(TEXT("could not read %s"), *Relative);
		return false;
	}
	const FAniMantisDefinitionPtr Definition = AniMantisCompiler::CompileString(Relative, Text, Diagnostics);
	if (!Definition.IsValid() || Diagnostics.HasErrors())
	{
		OutWhy = Diagnostics.Items.Num() ? Diagnostics.Items[0].ToString() : TEXT("compile failed");
		return false;
	}
	TArray<TObjectPtr<UObject>> Loaded;
	// Layer graphs: a graph asset is a hard reference like any resource; an XML layer graph (staged with the project's
	// graphs) brings the resources it names, recursively.
	TFunction<bool(const FAniMantisDefinition&, const FString&, int32)> Collect = [&](const FAniMantisDefinition& Graph, const FString& Where, const int32 Depth)
	{
		for (const FAniMantisResourceDesc& Resource : Graph.Resources)
		{
			if (Resource.Kind == EAniMantisResourceKind::Graph && !IsAssetPath(Resource.GraphPath))
			{
				ReadSourceFiles.AddUnique(FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / Resource.GraphPath));
				FAniMantisDiagnosticList Inner;
				const FAniMantisDefinitionPtr Layer = Depth < 8 ? AniMantisCompiler::CompileFile(Resource.GraphPath, Inner) : nullptr;
				if (!Layer.IsValid() || Inner.HasErrors())
				{
					OutWhy = FString::Printf(TEXT("%s: layer graph %s: %s"), *Where, *Resource.GraphPath,
						Inner.Items.Num() ? *Inner.Items[0].ToString() : TEXT("nests more than 8 deep"));
					return false;
				}
				if (!Collect(*Layer, Resource.GraphPath, Depth + 1))
				{
					return false;
				}
				continue;
			}
			const FString ObjectPath = Resource.Kind == EAniMantisResourceKind::Graph ? Resource.GraphPath : Resource.Path.ToString();
			UObject* Object = LoadObject<UObject>(nullptr, *ObjectPath);
			if (!Object)
			{
				OutWhy = FString::Printf(TEXT("%s: resource %s not found (%s)"), *Where, *Resource.Id.ToString(), *ObjectPath);
				return false;
			}
			Loaded.AddUnique(Object);
		}
		return true;
	};
	if (!Collect(*Definition, Relative, 0))
	{
		return false;
	}
	if (Source != Text || Resources != Loaded || SourceFile != Relative)
	{
		Modify();
		Source = MoveTemp(Text);
		SourceRevision = NextSourceRevision();
		Resources = MoveTemp(Loaded);
		SourceFile = Relative;
	}
	return true;
}

TArray<FString> UAniMantisGraphAsset::CollectProjectGraphFiles()
{
	TArray<FString> Files;
	const FString Root = FPaths::ProjectContentDir() / TEXT("AniMantis");
	for (const TCHAR* Pattern : {TEXT("*.xml"), TEXT("*.ng")})
	{
		TArray<FString> Found;
		IFileManager::Get().FindFilesRecursive(Found, *Root, Pattern, true, false);
		for (FString& Absolute : Found)
		{
			FPaths::MakePathRelativeTo(Absolute, *FPaths::ProjectDir());
			Files.Add(MoveTemp(Absolute));
		}
	}
	Files.Sort();
	return Files;
}

FString UAniMantisGraphAsset::SaveFromFile(const FString& ProjectRelativeXml, const FString& Folder, FString& OutWhy, bool* bOutSaved)
{
	if (bOutSaved)
	{
		*bOutSaved = false;
	}
	FAniMantisDiagnosticList Diagnostics;
	FString Relative;
	FString Absolute;
	if (!AniMantisSourcePath::Normalize(ProjectRelativeXml, FPaths::ProjectDir(), Relative, Absolute, Diagnostics))
	{
		OutWhy = Diagnostics.Items.Num() ? Diagnostics.Items[0].ToString() : TEXT("bad source path");
		return FString();
	}
	// x.xml and x.anim.ng both become GA_x (a dot is not allowed in a package name).
	FString Base = FPaths::GetBaseFilename(Relative);
	Base.RemoveFromEnd(TEXT(".anim"));
	const FString Name = TEXT("GA_") + Base;
	const FString PackageName = Folder / Name;
	if (!FPackageName::IsValidLongPackageName(PackageName))
	{
		OutWhy = FString::Printf(TEXT("%s is not a valid package name"), *PackageName);
		return FString();
	}
	UAniMantisGraphAsset* Asset = LoadObject<UAniMantisGraphAsset>(nullptr, *(PackageName + TEXT(".") + Name), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (Asset && !Asset->SourceFile.IsEmpty() && Asset->SourceFile != Relative)
	{
		// Same basename, another file: overwriting would silently retarget every reference to this asset.
		OutWhy = FString::Printf(TEXT("%s already belongs to %s"), *PackageName, *Asset->SourceFile);
		return FString();
	}
	UPackage* Package = Asset ? Asset->GetPackage() : CreatePackage(*PackageName);
	if (!Asset)
	{
		Asset = NewObject<UAniMantisGraphAsset>(Package, FName(Name), RF_Public | RF_Standalone);
		FAssetRegistryModule::AssetCreated(Asset);
	}
	const bool bExisted = Asset->SourceFile == Relative;
	const FString OldSource = Asset->Source;
	const TArray<TObjectPtr<UObject>> OldResources = Asset->Resources;
	Asset->SourceFile = Relative;
	if (!Asset->RefreshFromSource(OutWhy))
	{
		return FString();
	}
	// An asset already up to date with its file is not saved again (no binary churn in version control). Its text is not
	// saved (Serialize), so a loaded asset has none; one that still carries text is an older save and is saved once more.
	if (bExisted && OldSource.IsEmpty() && OldResources == Asset->Resources)
	{
		return Asset->GetPathName();
	}
	Package->MarkPackageDirty();
	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	const FString File = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
	if (!UPackage::SavePackage(Package, Asset, *File, Args))
	{
		OutWhy = FString::Printf(TEXT("could not save %s"), *File);
		return FString();
	}
	if (bOutSaved)
	{
		*bOutSaved = true;
	}
	return Asset->GetPathName();
}

namespace AniMantisGraphAssetPrivate
{
	/** The folded layouts of this engine, as the ABPs of this cook see them; every cooked graph asset carries them
	 *  so a cooked game never relies on a table written for another patch. Captured once per process. */
	const TArray<FAniMantisFoldedLayoutRecord>& CookLayouts()
	{
		static const TArray<FAniMantisFoldedLayoutRecord> Layouts = []
		{
			TArray<FAniMantisFoldedLayoutRecord> Records;
			for (const UScriptStruct* Struct : UAniMantisFoldedData::FoldedStructs())
			{
				FAniMantisFoldedLayoutRecord Record;
				if (UAniMantisFoldedData::CaptureLayout(*Struct, Record))
				{
					UE_LOG(LogAniMantis, Display, TEXT("cook: folded layout of %s on %s: %d properties, %d folded"), *Record.StructPath, *Record.EngineVersion, Record.Count, Record.FoldNames.Num());
					Records.Add(MoveTemp(Record));
				}
			}
			return Records;
		}();
		return Layouts;
	}
}

void UAniMantisGraphAsset::PrepareForCook()
{
	bPreparedForCook = false;
	FString Why;
	if (!SourceFile.IsEmpty() && !RefreshFromSource(Why))
	{
		UE_LOG(LogAniMantis, Error, TEXT("graph asset %s is not cookable: %s"), *GetPackage()->GetName(), *Why);
		return;
	}
	FoldedLayouts = AniMantisGraphAssetPrivate::CookLayouts();
	bPreparedForCook = true;
	UE_LOG(LogAniMantis, Display, TEXT("cooking graph asset %s (%d resources)"), *GetPackage()->GetName(), Resources.Num());
}

void UAniMantisGraphAsset::PreSave(FObjectPreSaveContext Context)
{
	Super::PreSave(Context);
	if (!Context.IsCooking())
	{
		// An editor that cooked before still holds the cook's layouts; they belong to cooked files only.
		FoldedLayouts.Reset();
		bPreparedForCook = false;
	}
	else if (!bPreparedForCook)
	{
		PrepareForCook();
	}
}

void UAniMantisGraphAsset::OnCookEvent(const UE::Cook::ECookEvent CookEvent, UE::Cook::FCookEventContext& CookContext)
{
	Super::OnCookEvent(CookEvent, CookContext);
	if (CookEvent != UE::Cook::ECookEvent::PlatformCookDependencies || !CookContext.IsCooking() || SourceFile.IsEmpty())
	{
		return;
	}
	if (ReadSourceFiles.IsEmpty())
	{
		// Asked as another package's dependency, without a save: the asset was not refreshed.
		ReadSourceFiles.Add(FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / SourceFile));
	}
	for (const FString& File : ReadSourceFiles)
	{
		CookContext.AddSaveBuildDependency(UE::Cook::FCookDependency::File(File));
	}
}

void UAniMantisGraphAsset::ModifyCook(TConstArrayView<const ITargetPlatform*> Platforms, TArray<FName>& InOutPackagesToCook, TArray<FName>& InOutPackagesToNeverCook)
{
	IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	Registry.SearchAllAssets(true);
	TArray<FAssetData> Assets;
	Registry.GetAssetsByClass(UAniMantisGraphAsset::StaticClass()->GetClassPathName(), Assets, true);
	for (const FAssetData& Data : Assets)
	{
		InOutPackagesToCook.AddUnique(Data.PackageName);
		// Loaded now, refreshed in memory: the cooker saves the loaded object, so the cooked text and resources match the XML.
		if (UAniMantisGraphAsset* Asset = Cast<UAniMantisGraphAsset>(Data.GetAsset()))
		{
			Asset->PrepareForCook();
		}
	}
}

#endif // WITH_EDITOR
