// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_EDITOR && WITH_AUTOMATION_TESTS

#include "CQTest.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/OutputDeviceNull.h"
#include "Misc/Paths.h"
#include "Support/AniMantisRuntimeTestUtils.h"

/**
 * AniMantis.ExportAnimBlueprint: the template's ABP_Unarmed as text for porting. The summary
 * names the blueprint and its parent, and the AnimGraph comes out as the nodes the editor would copy (T3D objects with
 * their anim node settings).
 */
TEST_CLASS_WITH_FLAGS(FAniMantisExportAnimBlueprintSpec, "AniMantis.Editor.ExportAnimBlueprint",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TEST_METHOD(TheTemplateUnarmedBlueprintExportsASummaryAndItsAnimGraph)
	{
		using namespace AniMantisRuntimeTest;
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		const FString Out = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Automation/AniMantisExportSpec"));
		IFileManager::Get().DeleteDirectory(*Out, false, true);
		FOutputDeviceNull Null;
		ASSERT_THAT(IsTrue(IConsoleManager::Get().ProcessUserConsoleInput(
			*FString::Printf(TEXT("AniMantis.ExportAnimBlueprint %s/Unarmed/ABP_Unarmed.ABP_Unarmed out=%s"), Anims, *Out), Null, nullptr)));

		FString Summary;
		ASSERT_THAT(IsTrue(FFileHelper::LoadFileToString(Summary, *(Out / TEXT("ABP_Unarmed/_summary.txt")))));
		ASSERT_THAT(IsTrue(Summary.Contains(TEXT("AnimBlueprint /Game/Characters/Mannequins/Anims/Unarmed/ABP_Unarmed.ABP_Unarmed"))));
		ASSERT_THAT(IsTrue(Summary.Contains(TEXT("Parent "))));
		ASSERT_THAT(IsTrue(Summary.Contains(TEXT("AnimGraph ("))));

		FString AnimGraph;
		ASSERT_THAT(IsTrue(FFileHelper::LoadFileToString(AnimGraph, *(Out / TEXT("ABP_Unarmed/AnimGraph.t3d")))));
		ASSERT_THAT(IsTrue(AnimGraph.Contains(TEXT("Begin Object Class=/Script/AnimGraph.AnimGraphNode_Root"))));
		ASSERT_THAT(IsTrue(AnimGraph.Contains(TEXT("AnimGraphNode_StateMachine"))));
		IFileManager::Get().DeleteDirectory(*Out, false, true);
	}
};

#endif
