// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "Animation/AnimSequence.h"
#include "CQTest.h"
#include "Compiler/AniMantisCompiler.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Support/AniMantisRuntimeTestUtils.h"

/**
 * clip_player (sequence evaluators / players): the pick is latched when the node
 * becomes relevant (repick: every update); distance matching to a target (stop), advancing by distance (start) and a
 * play rate matched to speed (cycle). The distance and speed cases need clips with
 * distance curves, which the template clips lack: AniMantisRuntimeTest::DistanceClip.
 */
namespace FAniMantisClipPlayerSpecPrivate
{
	using namespace AniMantisRuntimeTest;

	ACharacter& SpawnForDistanceClips(FActorTestSpawner& Spawner)
	{
		ACharacter& Character = Spawner.SpawnActor<ACharacter>();
		Character.GetMesh()->SetSkeletalMesh(DistanceMesh());
		Character.GetMesh()->bEnableUpdateRateOptimizations = false;
		return Character;
	}

	/** The clip time of the graph's only node (the published snapshot). */
	float NodeTime(const UAniMantisGraphComponent& Component)
	{
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		return Snapshot && Snapshot->Nodes.Num() > 0 ? Snapshot->Nodes[0].Time : -1.f;
	}
}

using namespace FAniMantisClipPlayerSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisClipPlayerSpec, "AniMantis.Runtime.ClipPlayer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;

	// A reload carries a clip player's clip and time; its first update picked again and started at `start`.
	TEST_METHOD(AReloadResumesTheClipAndItsTime)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		const FString Graph = TEXT("<animantis version=\"2\">\n  <inputs>\n    <float id=\"Pick\" source=\"host\"/>\n  </inputs>\n") + UnarmedResources()
			+ TEXT("  <graph output=\"P\">\n    <clip_player id=\"P\" clips=\"Idle Fall\" pick=\"Pick\"/>\n  </graph>\n</animantis>\n");
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.bPublishSnapshot = true;
		{ const bool bOk = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("clip_reload"), Graph)); ASSERT_THAT(IsTrue(bOk, *DiagnosticsOf(Component))); }
		// Picked when relevant: Idle (0) at the first update; then the pick turns to Fall, which a latched player ignores.
		Step(Character, 30);
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Pick"), 1.f)));
		Step(Character, 2);
		const float Before = NodeTime(Component);
		ASSERT_THAT(IsTrue(Before > 0.4f, FString::Printf(TEXT("clip time %f before the reload"), Before)));
		ASSERT_THAT(IsTrue(Component.Reload(), *DiagnosticsOf(Component)));
		Step(Character, 1);
		const float After = NodeTime(Component);
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		const int32 Clip = Snapshot && Snapshot->Nodes.Num() > 0 ? FMath::RoundToInt(Snapshot->Nodes[0].PositionX) : -1;
		AddInfo(FString::Printf(TEXT("clip %d at %.3f s after the reload, %.3f s before"), Clip, After, Before));
		ASSERT_THAT(IsTrue(After >= Before, FString::Printf(TEXT("the clip restarted: %f after the reload, %f before"), After, Before)));
		ASSERT_THAT(AreEqual(0, Clip, TEXT("the reload picked again (Fall) instead of resuming Idle")));
	}

	// A clip player not relevant at the reload picks fresh when it is again; it played its pre-reload clip.
	TEST_METHOD(AClipPlayerAwayAtTheReloadPicksFreshLater)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		const FString Graph = TEXT("<animantis version=\"2\">\n  <inputs>\n    <float id=\"Pick\" source=\"host\"/>\n    <bool id=\"Away\" source=\"host\"/>\n  </inputs>\n") + UnarmedResources()
			+ TEXT("  <graph output=\"M\">\n    <state_machine id=\"M\">\n      <state id=\"Clip\" pose=\"P\"/>\n      <state id=\"Other\" pose=\"S\"/>\n")
			+ TEXT("      <transition from=\"Clip\" to=\"Other\" when=\"Away\" blend=\"0\"/>\n      <transition from=\"Other\" to=\"Clip\" when=\"not Away\" blend=\"0\"/>\n    </state_machine>\n")
			+ TEXT("    <clip_player id=\"P\" clips=\"Idle Fall\" pick=\"Pick\"/>\n    <sequence id=\"S\" asset=\"Land\"/>\n  </graph>\n</animantis>\n");
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.bPublishSnapshot = true;
		{ const bool bOk = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("clip_away_reload"), Graph)); ASSERT_THAT(IsTrue(bOk, *DiagnosticsOf(Component))); }
		auto Clip = [&Component]()
		{
			const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
			const FAniMantisRuntimeNode* Node = Snapshot ? Snapshot->Nodes.FindByPredicate([](const FAniMantisRuntimeNode& Each) { return Each.Id == TEXT("P"); }) : nullptr;
			return Node ? FMath::RoundToInt(Node->PositionX) : -1;
		};
		// Clip plays Idle (pick 0); then the machine goes to Other, the graph reloads, and the pick turns to Fall.
		Step(Character, 20);
		ASSERT_THAT(AreEqual(0, Clip(), TEXT("Idle first")));
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Away"), true)));
		Step(Character, 3);
		ASSERT_THAT(AreEqual(FName(TEXT("Other")), Component.GetCurrentState(TEXT("M"))));
		ASSERT_THAT(IsTrue(Component.Reload(), *DiagnosticsOf(Component)));
		Step(Character, 10);
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Pick"), 1.f) && Component.SetBoolInput(TEXT("Away"), false)));
		Step(Character, 2);
		ASSERT_THAT(AreEqual(FName(TEXT("Clip")), Component.GetCurrentState(TEXT("M"))));
		AddInfo(FString::Printf(TEXT("clip %d when Clip is entered after the reload"), Clip()));
		ASSERT_THAT(AreEqual(1, Clip(), TEXT("the player resumed its pre-reload clip (Idle) instead of picking Fall")));
	}

	// The running graph reports every clip its clip_player can pick to GC, not only the one playing (the others
	// were held only by the component's resource list, rebuilt for a new graph before the old one stops).
	TEST_METHOD(TheAnimInstanceReferencesTheClipsNotPlaying)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		const FString Graph = TEXT("<animantis version=\"2\">\n") + UnarmedResources()
			+ TEXT("  <graph output=\"P\">\n    <clip_player id=\"P\" clips=\"Idle Fall\"/>\n  </graph>\n</animantis>\n");
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		{ const bool bOk = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("clip_references"), Graph)); ASSERT_THAT(IsTrue(bOk, *DiagnosticsOf(Component))); }
		Step(Character, 2);
		UAnimInstance* Instance = Character.GetMesh()->GetAnimInstance();
		UAnimSequence* Fall = LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s/Unarmed/Jump/MM_Fall_Loop.MM_Fall_Loop"), Anims));
		ASSERT_THAT(IsTrue(Instance && Fall));
		TArray<UObject*> References;
		FReferenceFinder Finder(References);
		Finder.FindReferences(Instance);
		ASSERT_THAT(IsTrue(References.Contains(Fall), TEXT("the clip not playing (Fall) is not referenced by the anim instance")));
	}

	TEST_METHOD(ThePickIsLatchedWhenRelevantAndRepickFollowsIt)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		auto Graph = [](const TCHAR* Repick, const TCHAR* Clips = TEXT("Idle Land"))
		{
			return TEXT("<animantis version=\"2\">\n  <inputs>\n    <float id=\"Pick\" source=\"host\"/>\n  </inputs>\n") + UnarmedResources()
				+ FString::Printf(TEXT("  <graph output=\"Out\">\n    <inertialize id=\"Out\" source=\"P\"/>\n    <clip_player id=\"P\" clips=\"%s\" pick=\"Pick\" play_rate=\"0\"%s/>\n  </graph>\n</animantis>\n"), Clips, Repick);
		};
		ACharacter& Latched = SpawnManny(Spawner);
		ACharacter& Repicked = SpawnManny(Spawner);
		ACharacter& Land = SpawnManny(Spawner);
		UAniMantisGraphComponent& LatchedGraph = AddComponent(Latched);
		UAniMantisGraphComponent& RepickedGraph = AddComponent(Repicked);
		UAniMantisGraphComponent& LandGraph = AddComponent(Land);
		{ const bool bOk = LatchedGraph.UseGraphFile(*Latched.GetMesh(), WriteGraph(TEXT("clip_latched"), Graph(TEXT("")))); ASSERT_THAT(IsTrue(bOk, *DiagnosticsOf(LatchedGraph))); }
		{ const bool bOk = RepickedGraph.UseGraphFile(*Repicked.GetMesh(), WriteGraph(TEXT("clip_repick"), Graph(TEXT(" repick=\"true\" repick_blend=\"0\"")))); ASSERT_THAT(IsTrue(bOk, *DiagnosticsOf(RepickedGraph))); }
		{ const bool bOk = LandGraph.UseGraphFile(*Land.GetMesh(), WriteGraph(TEXT("clip_land"), Graph(TEXT(""), TEXT("Land Idle")))); ASSERT_THAT(IsTrue(bOk, *DiagnosticsOf(LandGraph))); }
		// The reference plays Land from its first update (activation already updates once, before any input is set).
		auto Hand = [](ACharacter& Who) { return Who.GetMesh()->GetSocketTransform(TEXT("hand_r"), RTS_Component).GetLocation(); };

		// Both start on Idle (pick 0); then the pick turns to Land.
		Step(Latched, 3);
		Step(Repicked, 3);
		Step(Land, 3);
		ASSERT_THAT(IsTrue(LatchedGraph.SetFloatInput(TEXT("Pick"), 1.f)));
		ASSERT_THAT(IsTrue(RepickedGraph.SetFloatInput(TEXT("Pick"), 1.f)));
		Step(Latched, 5);
		Step(Repicked, 5);
		Step(Land, 5);
		const double LatchedToLand = FVector::Dist(Hand(Latched), Hand(Land));
		const double RepickedToLand = FVector::Dist(Hand(Repicked), Hand(Land));
		AddInfo(FString::Printf(TEXT("after the pick turned to Land: latched hand_r %.2f cm from Land, repicked %.2f cm"), LatchedToLand, RepickedToLand));
		ASSERT_THAT(IsTrue(LatchedToLand > 5.0, TEXT("a latched pick keeps the clip it took when it became relevant")));
		ASSERT_THAT(IsTrue(RepickedToLand < 0.5, TEXT("repick follows the pick")));

		FAniMantisDiagnosticList Out;
		AniMantisCompiler::CompileString(TEXT("x.xml"), TEXT("<animantis version=\"2\">\n") + UnarmedResources()
			+ TEXT("  <graph output=\"P\">\n    <clip_player id=\"P\" clips=\"Idle WalkRun\"/>\n  </graph>\n</animantis>\n"), Out);
		ASSERT_THAT(IsTrue(Out.HasErrors(), TEXT("a blend space is no clip")));
	}

	TEST_METHOD(DistanceMatchingToATargetAndByAdvance)
	{
#if WITH_EDITOR
		UAnimSequence* Stop = DistanceClip(TEXT("Stop"));
		UAnimSequence* Start = DistanceClip(TEXT("Start"));
		const FName Curve(TEXT("Distance"));
		if (!Stop || !Start || !Stop->HasCurveData(Curve, false) || !Start->HasCurveData(Curve, false))
		{
			AddInfo(TEXT("skipped: needs clips with distance curves (-AniMantisDistanceStop= / Start= / Loop= / Mesh=)"));
			return;
		}
		const FString Xml = FString::Printf(TEXT("<animantis version=\"2\">\n  <inputs>\n    <float id=\"Target\" source=\"host\"/>\n    <float id=\"Step\" source=\"host\"/>\n  </inputs>\n")
			TEXT("  <resources>\n    <sequence id=\"Stop\" path=\"%s\"/>\n    <sequence id=\"Start\" path=\"%s\"/>\n  </resources>\n")
			TEXT("  <graph output=\"Out\">\n    <state_machine id=\"Out\">\n      <state id=\"S\" pose=\"StopP\"/>\n      <state id=\"A\" pose=\"StartP\"/>\n")
			TEXT("      <transition from=\"S\" to=\"A\" when=\"Step gt 0\" blend=\"0\"/>\n    </state_machine>\n")
			TEXT("    <clip_player id=\"StopP\" clips=\"Stop\" target=\"Target\"/>\n    <clip_player id=\"StartP\" clips=\"Start\" advance=\"Step\" play_rate_clamp=\"0.5 2\"/>\n  </graph>\n</animantis>\n"),
			*Stop->GetPathName(), *Start->GetPathName());
		ACharacter& Character = SpawnForDistanceClips(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.bPublishSnapshot = true;
		{ const bool bOk = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("clip_distance"), Xml)); ASSERT_THAT(IsTrue(bOk, *DiagnosticsOf(Component))); }

		// Target: the stop clip sits where its curve reads minus the distance left.
		const float Want = Stop->GetPlayLength() * 0.4f;
		const float Left = -Stop->EvaluateCurveData(Curve, FAnimExtractContext(static_cast<double>(Want)));
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Target"), Left)));
		Step(Character, 3, 1.f / 30.f);
		const float StopTime = Component.GetPublishedSnapshot()->Nodes.Num() ? NodeTime(Component) : -1.f;
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		float Reached = 0.f;
		for (const FAniMantisRuntimeNode& Node : Snapshot ? Snapshot->Nodes : TArray<FAniMantisRuntimeNode>())
		{
			if (Node.Id == TEXT("StopP"))
			{
				Reached = -Stop->EvaluateCurveData(Curve, FAnimExtractContext(static_cast<double>(Node.Time)));
			}
		}
		AddInfo(FString::Printf(TEXT("stop: %.1f cm left -> the clip reads %.1f cm left"), Left, Reached));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Reached, Left, 0.05f * FMath::Max(1.f, Left))));

		// Advance: the start clip moves on by its curve, the per-update step at the clamped rate.
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Step"), 4.f)));
		Step(Character, 10, 1.f / 30.f);
		float StartTime = -1.f;
		for (const FAniMantisRuntimeNode& Node : Component.GetPublishedSnapshot()->Nodes)
		{
			if (Node.Id == TEXT("StartP"))
			{
				StartTime = Node.Time;
			}
		}
		const float Covered = Start->EvaluateCurveData(Curve, FAnimExtractContext(static_cast<double>(StartTime)))
			- Start->EvaluateCurveData(Curve, FAnimExtractContext(0.0));
		AddInfo(FString::Printf(TEXT("start: 10 updates of 4 cm (the first enters the state) -> clip at %.3f s, %.1f cm of its curve"), StartTime, Covered));
		ASSERT_THAT(IsTrue(StartTime > 0.f && Covered > 20.f && Covered < 48.f, TEXT("about 36-40 cm of the curve, within the rate clamp")));
		(void)StopTime;
#else
		AddInfo(TEXT("skipped: raw curves are read in the editor"));
#endif
	}

	TEST_METHOD(APlayRateMatchedToSpeed)
	{
		UAnimSequence* Jog = DistanceClip(TEXT("Loop"));
		if (!Jog)
		{
			AddInfo(TEXT("skipped: needs clips with distance curves (-AniMantisDistanceStop= / Start= / Loop= / Mesh=)"));
			return;
		}
		const float Length = Jog->GetPlayLength();
		const float RootSpeed = Jog->ExtractRootMotionFromRange(0.f, Length, FAnimExtractContext()).GetTranslation().Size2D() / Length;
		const FString Xml = FString::Printf(TEXT("<animantis version=\"2\">\n  <inputs>\n    <float id=\"Speed\" source=\"host\"/>\n  </inputs>\n")
			TEXT("  <resources>\n    <sequence id=\"Jog\" path=\"%s\"/>\n  </resources>\n")
			TEXT("  <graph output=\"P\">\n    <clip_player id=\"P\" clips=\"Jog\" loop=\"true\" speed=\"Speed\" play_rate_clamp=\"0.2 3\"/>\n  </graph>\n</animantis>\n"), *Jog->GetPathName());
		ACharacter& Character = SpawnForDistanceClips(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.bPublishSnapshot = true;
		{ const bool bOk = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("clip_speed"), Xml)); ASSERT_THAT(IsTrue(bOk, *DiagnosticsOf(Component))); }
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Speed"), RootSpeed * 0.5f)));
		Step(Character, 1, 1.f / 30.f);
		const float T0 = NodeTime(Component);
		Step(Character, 6, 1.f / 30.f);
		const float Rate = (NodeTime(Component) - T0) / (6.f / 30.f);
		AddInfo(FString::Printf(TEXT("jog root speed %.1f cm/s; half that speed plays at %.3f"), RootSpeed, Rate));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Rate, 0.5f, 0.05f)));
	}
};

#endif
