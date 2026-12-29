// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS && WITH_EDITOR
#include "AniMantisGraphAsset.h"
#include "CQTest.h"
#include "HAL/FileManager.h"
#include "Interfaces/ITargetPlatformManagerModule.h"
#include "Misc/Paths.h"
#include "Support/AniMantisCompileTestUtils.h"
#include "Support/AniMantisRuntimeTestUtils.h"
#include "UObject/ObjectSaveContext.h"
#include "UObject/Package.h"

namespace FAniMantisGraphAssetCookSpecPrivate
{
	/** A graph without resources, so no host content is needed. */
	FString TinyGraph(const TCHAR* Comment, const FString& Resources = FString(), const TCHAR* Extra = TEXT(""))
	{
		return FString::Printf(TEXT("<animantis version=\"2\">\n  <!-- %s -->\n%s  <graph output=\"Out\">\n    <slot id=\"Out\" source=\"Zero\"/>\n    <additive_identity id=\"Zero\"/>\n%s  </graph>\n</animantis>\n"),
			Comment, *Resources, Extra);
	}

	UAniMantisGraphAsset* MakeAsset(const FString& SourceFile)
	{
		UAniMantisGraphAsset* Asset = NewObject<UAniMantisGraphAsset>(GetTransientPackage(), NAME_None, RF_Transient);
		Asset->SourceFile = SourceFile;
		return Asset;
	}

	/** What SavePackage calls on the object before it is written: Platform for a cook, null for an editor save. */
	void PreSave(UAniMantisGraphAsset& Asset, const ITargetPlatform* Platform)
	{
		FObjectSaveContextData Data(Asset.GetPackage(), Platform, TEXT(""), SAVE_None);
		Asset.PreSave(FObjectPreSaveContext(Data));
	}
}

using namespace FAniMantisGraphAssetCookSpecPrivate;

/** What a cook puts into a graph asset; a cook worker has only PreSave for it. */
TEST_CLASS_WITH_FLAGS(FAniMantisGraphAssetCookSpec, "AniMantis.Content.GraphAssetCook",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	const ITargetPlatform* Platform = nullptr;

	BEFORE_EACH()
	{
		Platform = GetTargetPlatformManagerRef().GetRunningTargetPlatform();
		ASSERT_THAT(IsNotNull(Platform));
	}

	TEST_METHOD(ACookSaveTakesTheTextFromTheFile)
	{
		UAniMantisGraphAsset* Asset = MakeAsset(AniMantisRuntimeTest::WriteGraph(TEXT("cook_text"), TinyGraph(TEXT("first"))));
		PreSave(*Asset, Platform);
		ASSERT_THAT(IsTrue(Asset->Source.Contains(TEXT("first")), TEXT("the cooked asset carries the file's text")));
		ASSERT_THAT(IsFalse(Asset->FoldedLayouts.IsEmpty()));
	}

	/** An editor that cooked holds the layouts of that cook; the next save must not write them, the next cook must refresh. */
	TEST_METHOD(AnEditorSaveDropsTheCookedState)
	{
		const FString File = AniMantisRuntimeTest::WriteGraph(TEXT("cook_twice"), TinyGraph(TEXT("first")));
		UAniMantisGraphAsset* Asset = MakeAsset(File);
		PreSave(*Asset, Platform);
		PreSave(*Asset, nullptr);
		ASSERT_THAT(IsTrue(Asset->FoldedLayouts.IsEmpty(), TEXT("cook data does not stay in the editor's file")));
		AniMantisRuntimeTest::WriteGraph(TEXT("cook_twice"), TinyGraph(TEXT("second")));
		PreSave(*Asset, Platform);
		ASSERT_THAT(IsTrue(Asset->Source.Contains(TEXT("second")), TEXT("the second cook reads the file again")));
	}

	/** Layouts found in the asset do not count as prepared: the text still comes from the file. */
	TEST_METHOD(SavedLayoutsDoNotSkipTheRefresh)
	{
		UAniMantisGraphAsset* Asset = MakeAsset(AniMantisRuntimeTest::WriteGraph(TEXT("cook_stale"), TinyGraph(TEXT("fresh"))));
		Asset->FoldedLayouts.AddDefaulted();
		PreSave(*Asset, Platform);
		ASSERT_THAT(IsTrue(Asset->Source.Contains(TEXT("fresh"))));
	}

	/** The files an incremental cook watches: the source and the layer graphs it names, also when they do not compile. */
	TEST_METHOD(TheReadFilesIncludeLayers)
	{
		const FString Layer = AniMantisRuntimeTest::WriteGraph(TEXT("cook_layer"), TinyGraph(TEXT("layer")));
		const FString Resources = FString::Printf(TEXT("  <resources>\n    <layer_graph id=\"L\" path=\"%s\"/>\n  </resources>\n"), *Layer);
		const FString Host = AniMantisRuntimeTest::WriteGraph(TEXT("cook_host"), TinyGraph(TEXT("host"), Resources).Replace(
			TEXT("<slot id=\"Out\" source=\"Zero\"/>"), TEXT("<slot id=\"Out\" source=\"Link\"/>\n    <layer id=\"Link\" source=\"Zero\" graph=\"L\"/>")));
		UAniMantisGraphAsset* Asset = MakeAsset(Host);
		FString Why;
		ASSERT_THAT(IsTrue(Asset->RefreshFromSource(Why), *Why));
		ASSERT_THAT(AreEqual(2, Asset->GetReadSourceFiles().Num()));
		ASSERT_THAT(IsTrue(Asset->GetReadSourceFiles()[0].EndsWith(Host) && Asset->GetReadSourceFiles()[1].EndsWith(Layer)));
		AniMantisRuntimeTest::WriteGraph(TEXT("cook_host"), TEXT("<animantis"));
		ASSERT_THAT(IsFalse(Asset->RefreshFromSource(Why)));
		ASSERT_THAT(AreEqual(1, Asset->GetReadSourceFiles().Num()));
	}
};
#endif
