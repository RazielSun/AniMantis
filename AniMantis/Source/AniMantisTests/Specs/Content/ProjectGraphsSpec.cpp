// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "AniMantisGraphAsset.h"
#include "AniMantisSettings.h"
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Misc/FileHelper.h"
#include "Modules/ModuleManager.h"
#include "Animation/AnimationAsset.h"
#include "Animation/AnimInstance.h"
#include "Animation/Skeleton.h"
#include "CQTest.h"
#include "Compiler/AniMantisCompiler.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Runtime/AniMantisResolver.h"

namespace FAniMantisProjectGraphsSpecPrivate
{
	/** The skeleton of the first animation resource: project graphs drive one skeleton each. */
	const USkeleton* SkeletonOf(const FAniMantisDefinition& Definition)
	{
		for (const FAniMantisResourceDesc& Resource : Definition.Resources)
		{
			if (Resource.Kind == EAniMantisResourceKind::ControlRig)
			{
				continue;
			}
			if (const UAnimationAsset* Asset = Cast<UAnimationAsset>(Resource.Path.TryLoad()))
			{
				return Asset->GetSkeleton();
			}
		}
		// Graphs without animations (copy pose, control rig only): the template mannequin skeleton when present.
		return LoadObject<USkeleton>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SK_Mannequin.SK_Mannequin"), nullptr, LOAD_Quiet | LOAD_NoWarn);
	}
}

using namespace FAniMantisProjectGraphsSpecPrivate;

/** Every graph under the project's Content/AniMantis compiles and resolves; every adoption rule names one of them. */
TEST_CLASS_WITH_FLAGS(FAniMantisProjectGraphsSpec, "AniMantis.Content",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TEST_METHOD(ProjectGraphsCompileAndResolve)
	{
		TArray<FString> Files;
		IFileManager::Get().FindFilesRecursive(Files, *(FPaths::ProjectContentDir() / TEXT("AniMantis")), TEXT("*.xml"), true, false);
		if (Files.IsEmpty())
		{
			AddInfo(TEXT("skipped: the project has no Content/AniMantis/*.xml"));
			return;
		}
		for (const FString& File : Files)
		{
			FString Relative = File;
			FPaths::MakePathRelativeTo(Relative, *FPaths::ProjectDir());
			FAniMantisDiagnosticList Out;
			const FAniMantisDefinitionPtr Definition = AniMantisCompiler::CompileFile(Relative, Out);
			FString All;
			for (const FAniMantisDiagnostic& Item : Out.Items)
			{
				All += Item.ToString() + TEXT("; ");
			}
			ASSERT_THAT(IsTrue(Definition.IsValid(), FString::Printf(TEXT("%s: %s"), *Relative, *All)));
			const USkeleton* Skeleton = SkeletonOf(*Definition);
			if (!Skeleton)
			{
				AddInfo(FString::Printf(TEXT("%s compiles (no animation resource to resolve against)"), *Relative));
				continue;
			}
			TArray<UObject*> Resources;
			FAniMantisDiagnosticList Resolve;
			const bool bResolved = AniMantisResolver::Resolve(*Definition, *Skeleton, Resources, Resolve);
			All.Reset();
			for (const FAniMantisDiagnostic& Item : Resolve.Items)
			{
				All += Item.ToString() + TEXT("; ");
			}
			ASSERT_THAT(IsTrue(bResolved, FString::Printf(TEXT("%s: %s"), *Relative, *All)));
			AddInfo(FString::Printf(TEXT("%s: %d nodes, %d machines, %d resources on %s"), *Relative, Definition->Nodes.Num(),
				Definition->Machines.Num(), Definition->Resources.Num(), *Skeleton->GetName()));
		}
	}

	TEST_METHOD(AdoptionRulesNameExistingClassesAndGraphs)
	{
		const UAniMantisSettings* Settings = GetDefault<UAniMantisSettings>();
		if (Settings->Adoptions.IsEmpty())
		{
			AddInfo(TEXT("skipped: no adoption rules"));
			return;
		}
		for (const FAniMantisAdoptionRule& Rule : Settings->Adoptions)
		{
			ASSERT_THAT(IsNotNull(Rule.AnimClass.LoadSynchronous(), FString::Printf(TEXT("anim class %s"), *Rule.AnimClass.ToString())));
			const bool bGraph = UAniMantisGraphAsset::IsAssetPath(Rule.Graph) ? LoadObject<UAniMantisGraphAsset>(nullptr, *Rule.Graph) != nullptr
				: FPaths::FileExists(FPaths::ProjectDir() / Rule.Graph);
			ASSERT_THAT(IsTrue(bGraph, FString::Printf(TEXT("graph %s"), *Rule.Graph)));
		}
		AddInfo(FString::Printf(TEXT("%d adoption rules, auto adopt %s"), Settings->Adoptions.Num(), Settings->bAutoAdopt ? TEXT("on") : TEXT("off")));
	}

	// Graph assets (cooked builds) compile and reference every resource their graph names. An asset with a SourceFile
	// is checked against that file (its text is not saved; the cook refreshes it).
	TEST_METHOD(GraphAssetsCompileAndMatchTheirXml)
	{
		IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		TArray<FAssetData> Assets;
		Registry.GetAssetsByClass(UAniMantisGraphAsset::StaticClass()->GetClassPathName(), Assets, true);
		if (Assets.IsEmpty())
		{
			AddInfo(TEXT("skipped: no graph assets"));
			return;
		}
		for (const FAssetData& Data : Assets)
		{
			const UAniMantisGraphAsset* Asset = Cast<UAniMantisGraphAsset>(Data.GetAsset());
			ASSERT_THAT(IsNotNull(Asset, Data.PackageName.ToString()));
			FAniMantisDiagnosticList Diagnostics;
			// As UAniMantisGraphAsset::CompileCached: the text is read by its SourceFile's format (XML or NodeLang).
			const FString SourcePath = Asset->SourceFile.IsEmpty() ? Data.PackageName.ToString() : Asset->SourceFile;
			FString Text = Asset->Source;
			if (!Asset->SourceFile.IsEmpty())
			{
				ASSERT_THAT(IsTrue(FFileHelper::LoadFileToString(Text, *(FPaths::ProjectDir() / Asset->SourceFile)),
					FString::Printf(TEXT("%s: %s is on disk"), *Data.PackageName.ToString(), *Asset->SourceFile)));
			}
			const FAniMantisDefinitionPtr Definition = AniMantisCompiler::CompileString(SourcePath, Text, Diagnostics);
			ASSERT_THAT(IsTrue(Definition.IsValid() && !Diagnostics.HasErrors(), FString::Printf(TEXT("%s compiles"), *Data.PackageName.ToString())));
			// Every resource the graph names (a layer graph: its asset, or for an XML layer graph the resources it names,
			// which the asset carries too).
			for (const FAniMantisResourceDesc& Resource : Definition->Resources)
			{
				const bool bXmlLayer = Resource.Kind == EAniMantisResourceKind::Graph && !UAniMantisGraphAsset::IsAssetPath(Resource.GraphPath);
				const FSoftObjectPath Path = Resource.Kind == EAniMantisResourceKind::Graph ? FSoftObjectPath(Resource.GraphPath) : Resource.Path;
				ASSERT_THAT(IsTrue(bXmlLayer || Asset->Resources.ContainsByPredicate([&Path](const TObjectPtr<UObject>& Object) { return Object && FSoftObjectPath(Object) == Path; }),
					FString::Printf(TEXT("%s references %s"), *Data.PackageName.ToString(), *Resource.Id.ToString())));
			}
			ASSERT_THAT(IsFalse(Asset->Resources.Contains(nullptr), FString::Printf(TEXT("%s has no empty references"), *Data.PackageName.ToString())));
		}
		AddInfo(FString::Printf(TEXT("%d graph assets"), Assets.Num()));
	}
};
#endif