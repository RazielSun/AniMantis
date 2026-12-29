// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "CoreMinimal.h"
#include "Compiler/AniMantisCompiler.h"
#include "Engine/DataAsset.h"
#include "Runtime/AniMantisFoldedData.h"

#include "AniMantisGraphAsset.generated.h"

class ITargetPlatform;

/**
 * A graph for cooked builds: the XML text plus hard references to every resource it names, so the cooker packages the
 * animations, rigs and pose databases a graph needs (XML files reference them only by path).
 *
 * Wherever a graph path is accepted (adoption rules, UAniMantisGraphComponent::GraphPath, AniMantis.Use) an asset path
 * such as /Game/AniMantis/Graphs/GA_unarmed.GA_unarmed works too. In the editor the graph still compiles from SourceFile,
 * so editing the XML hot-reloads as before. The cook adds every graph asset automatically and refreshes its Source and
 * Resources from SourceFile first, so a cooked graph never lags the XML. Make one with AniMantis.MakeGraphAsset <xml|all>.
 */
UCLASS(BlueprintType)
class ANIMANTIS_API UAniMantisGraphAsset : public UDataAsset
{
	GENERATED_BODY()

public:
	/** Project-relative XML the graph comes from (Content/AniMantis/<name>.xml); empty for a text-only asset. */
	UPROPERTY(EditAnywhere, Category = "AniMantis")
	FString SourceFile;

	/**
	 * The graph text, used by cooked builds (and in the editor when SourceFile is empty or missing). With a SourceFile
	 * the editor does not save it: the file is the source, and the cook refreshes the text from it (ModifyCook). The
	 * asset on disk is then the file path plus the resource references, and editing the graph leaves it unchanged.
	 */
	UPROPERTY(EditAnywhere, Category = "AniMantis", meta = (MultiLine = true))
	FString Source;

	/**
	 * Replaces Source and bumps its revision, which CompileCached compares instead of hashing the text on
	 * every call. Code that writes Source directly must recompile with bForceRecompile (UAniMantisGraphComponent::Reload
	 * does); the details panel and RefreshFromSource bump it themselves.
	 */
	void SetSource(const FString& Text);
	uint32 GetSourceRevision() const { return SourceRevision; }

	/** Every resource the graph names: hard references for the cooker. */
	UPROPERTY(VisibleAnywhere, Category = "AniMantis")
	TArray<TObjectPtr<UObject>> Resources;

	/**
	 * The folded data layouts of the stock nodes AniMantis attaches folded data to (motion matching), captured by
	 * the cook (ModifyCook) on the engine that cooks. A cooked game registers them on load and uses them only on that
	 * exact engine version. Not saved by the editor (filled in memory for the cook).
	 */
	UPROPERTY()
	TArray<FAniMantisFoldedLayoutRecord> FoldedLayouts;

	virtual void PostLoad() override;
	virtual void Serialize(FArchive& Ar) override;
#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& Event) override;
	/** A cook worker process loads its own copy, which ModifyCook (the director process) never refreshed: done here. */
	virtual void PreSave(FObjectPreSaveContext Context) override;
	/** The graph files are no packages: an incremental cook must learn that this asset's cooked text comes from them. */
	virtual void OnCookEvent(UE::Cook::ECookEvent CookEvent, UE::Cook::FCookEventContext& CookContext) override;
	/** The files the cooked text and resources were last read from (absolute): SourceFile, then its layer graph files. */
	TConstArrayView<FString> GetReadSourceFiles() const { return ReadSourceFiles; }
#endif

	/** True for an object path (/Game/... or /Plugin/...), false for a project-relative XML file. */
	static bool IsAssetPath(const FString& GraphPath);

	/** The path text-only graph text is compiled under: GraphPath, or GraphPath + ".ng" for NodeLang text (header). */
	static FString TextSourcePath(const FString& GraphPath, const FString& Text);

	/**
	 * Game thread. The definition of the graph asset at GraphPath, through a process-wide cache (by asset and text).
	 * Editor builds compile SourceFile when it exists (CompileFileCached: same cache, hot reload).
	 */
	static FAniMantisDefinitionPtr CompileCached(const FString& GraphPath, FAniMantisDiagnosticList& Out, bool bForceRecompile = false);

	/** Drops the cache (and the references it keeps to used graph assets): module shutdown. */
	static void ReleaseCache();

#if WITH_EDITOR
	/** Re-reads SourceFile, compiles it, and loads the resources it names; false (with a reason) on any error. */
	bool RefreshFromSource(FString& OutWhy);

	/**
	 * Creates or updates <Folder>/GA_<file base name> from a project-relative XML and saves it; returns the object path
	 * (empty with a reason on failure).
	 */
	static FString SaveFromFile(const FString& ProjectRelativeXml, const FString& Folder, FString& OutWhy, bool* bOutSaved = nullptr);

	/** Every graph source under Content/AniMantis (subfolders included): .xml and .ng, project-relative. */
	static TArray<FString> CollectProjectGraphFiles();

	/** Cook start (FGameDelegates::ModifyCookDelegate): adds every graph asset to the cook, refreshed from its XML. */
	static void ModifyCook(TConstArrayView<const ITargetPlatform*> Platforms, TArray<FName>& InOutPackagesToCook, TArray<FName>& InOutPackagesToNeverCook);
#endif

private:
#if WITH_EDITOR
	/** The text, resources and folded layouts a cooked asset carries; logs an error when the source does not compile. */
	void PrepareForCook();

	/** Refreshed for the running cook: by ModifyCook in the cooking process, by PreSave in a cook worker. */
	bool bPreparedForCook = false;
	TArray<FString> ReadSourceFiles;
#endif

	/** Process-unique, renewed by every change of Source this asset makes (SetSource, RefreshFromSource, an edit in the
	 *  details panel) and by construction: an object made again at the same path and address never matches the cache. */
	static uint32 NextSourceRevision();
	uint32 SourceRevision = NextSourceRevision();
};
