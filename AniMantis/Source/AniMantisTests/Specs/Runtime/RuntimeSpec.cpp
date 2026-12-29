// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#include "HAL/IConsoleManager.h"
#if WITH_AUTOMATION_TESTS
#include "AniMantisAdoptionSubsystem.h"
#include "AniMantisAnimInstance.h"
#include "AniMantisPoseSearch.h"
#include "Runtime/AniMantisFoldedData.h"
#include "AniMantisGraphAsset.h"
#include "AniMantisMirrorTable.h"
#include "Runtime/Launch/Resources/Version.h"
#include "Animation/MirrorDataTable.h"
#include "Animation/BlendProfile.h"
#include "Animation/Skeleton.h"
#include "PoseSearch/PoseSearchDatabase.h"
#include "UObject/Package.h"
#include "AniMantisSettings.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Engine/SkeletalMesh.h"
#include "CQTest.h"
#include "Compiler/AniMantisCompiler.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Support/AniMantisRuntimeTestUtils.h"

namespace FAniMantisRuntimeSpecPrivate
{
	using namespace AniMantisRuntimeTest;

	FString MachineGraph(const FString& Inputs, const FString& Machine, const FString& Poses, const FString& Output = TEXT("M"))
	{
		return FString::Printf(TEXT("<animantis version=\"2\">\n  <inputs>\n%s\n  </inputs>\n%s  <graph output=\"%s\">\n%s\n%s\n  </graph>\n</animantis>\n"),
			*Inputs, *UnarmedResources(), *Output, *Machine, *Poses);
	}
}

using namespace FAniMantisRuntimeSpecPrivate;

#define ANIMANTIS_NEEDS_MANNEQUIN() \
	if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }

TEST_CLASS_WITH_FLAGS(FAniMantisRuntimeSpec, "AniMantis.Runtime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;

	TEST_METHOD(ActivatesOnAMeshWithoutAnimBlueprintAndRestoresIt)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		USkeletalMeshComponent* Mesh = Character.GetMesh();
		ASSERT_THAT(IsNull(Mesh->GetAnimClass()));
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Path = WriteGraph(TEXT("activate"), MachineGraph(TEXT(""), TEXT(""), TEXT("    <sequence id=\"M\" asset=\"Idle\"/>")));
		{ const bool bActivated = Component.UseGraphFile(*Mesh, Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		ASSERT_THAT(IsTrue(Mesh->GetAnimInstance()->IsA<UAniMantisAnimInstance>()));
		const FVector Before = BoneLocation(Character, TEXT("hand_r"));
		Step(Character, 10);
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		ASSERT_THAT(IsNotNull(Snapshot));
		ASSERT_THAT(IsTrue(Snapshot->UpdateSerial >= 10));
		ASSERT_THAT(IsFalse(Snapshot->bFull));
		ASSERT_THAT(IsTrue(FVector::Dist(Before, BoneLocation(Character, TEXT("hand_r"))) > 1.0, TEXT("the idle pose moves the hand off the reference pose")));
		ASSERT_THAT(IsTrue(Component.DeactivateGraph()));
		ASSERT_THAT(IsNull(Mesh->GetAnimClass()));
		ASSERT_THAT(IsFalse(Component.IsGraphActive()));
	}

	TEST_METHOD(StateMachineFollowsAHostBoolAndCrossfades)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Path = WriteGraph(TEXT("machine_host"), MachineGraph(
			TEXT("    <bool id=\"Go\" source=\"host\"/>"),
			TEXT("    <state_machine id=\"M\">\n      <state id=\"Idle\" pose=\"IdleP\"/>\n      <state id=\"Move\" pose=\"MoveP\"/>\n      <transition from=\"Idle\" to=\"Move\" when=\"Go\" blend=\"0.5\"/>\n      <transition from=\"Move\" to=\"Idle\" when=\"not Go\" blend=\"0\"/>\n    </state_machine>"),
			TEXT("    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <blendspace id=\"MoveP\" asset=\"WalkRun\" x=\"300\" y=\"0\"/>")));
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 3);
		ASSERT_THAT(AreEqual(FName(TEXT("Idle")), Component.GetCurrentState(TEXT("M"))));
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Go"), true)));
		Step(Character, 6, 0.05f);
		const FAniMantisRuntimeMachine& Mid = Component.GetPublishedSnapshot()->Machines[0];
		ASSERT_THAT(AreEqual(FName(TEXT("Move")), Mid.State));
		ASSERT_THAT(IsTrue(Mid.StateWeight > 0.4f && Mid.StateWeight < 0.9f, FString::Printf(TEXT("half way through a 0.5 s blend, weight %f"), Mid.StateWeight)));
		Step(Character, 10, 0.05f);
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Component.GetPublishedSnapshot()->Machines[0].StateWeight, 1.f)));
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Go"), false)));
		Step(Character, 1);
		ASSERT_THAT(AreEqual(FName(TEXT("Idle")), Component.GetCurrentState(TEXT("M"))));
		ASSERT_THAT(AreEqual(2, Component.GetPublishedSnapshot()->Machines[0].TransitionCount));
	}

	TEST_METHOD(ReloadKeepsMachineStatesAndPlayerTimes)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.bPublishSnapshot = true;
		const FString Path = WriteGraph(TEXT("reload_keep"), MachineGraph(TEXT("    <bool id=\"Go\" source=\"host\"/>"),
			TEXT("    <state_machine id=\"M\">\n      <state id=\"Idle\" pose=\"IdleP\"/>\n      <state id=\"Fall\" pose=\"FallP\"/>\n      <transition from=\"Idle\" to=\"Fall\" when=\"Go\" blend=\"0\"/>\n    </state_machine>"),
			TEXT("    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <sequence id=\"FallP\" asset=\"Fall\"/>")));
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Go"), true)));
		Step(Character, 12);
		ASSERT_THAT(AreEqual(FName(TEXT("Fall")), Component.GetCurrentState(TEXT("M"))));
		const FAniMantisRuntimeNode* Before = Component.GetPublishedSnapshot()->Nodes.FindByPredicate([](const FAniMantisRuntimeNode& Node) { return Node.Id == TEXT("FallP"); });
		const float TimeBefore = Before ? Before->Time : 0.f;
		ASSERT_THAT(IsTrue(TimeBefore > 0.2f));
		ASSERT_THAT(IsTrue(Component.Reload(), *DiagnosticsOf(Component)));
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Go"), false), TEXT("host values survive too, and the machine has no way back")));
		Step(Character, 1);
		ASSERT_THAT(AreEqual(FName(TEXT("Fall")), Component.GetCurrentState(TEXT("M")), TEXT("the machine resumed in its state")));
		const FAniMantisRuntimeNode* After = Component.GetPublishedSnapshot()->Nodes.FindByPredicate([](const FAniMantisRuntimeNode& Node) { return Node.Id == TEXT("FallP"); });
		ASSERT_THAT(IsTrue(After && After->Time >= TimeBefore, FString::Printf(TEXT("player time %f after reload, %f before"), After ? After->Time : -1.f, TimeBefore)));
		ASSERT_THAT(AreEqual(2, Component.GetRevision()));
		// The carry-over is the reload's alone: a later re-initialization (mesh swap, mode change) starts fresh.
		Character.GetMesh()->InitializeAnimScriptInstance(true);
		Step(Character, 1);
		ASSERT_THAT(AreEqual(FName(TEXT("Idle")), Component.GetCurrentState(TEXT("M")), TEXT("a re-initialization does not replay the reload's states")));
	}

	TEST_METHOD(TimeRemainingEndsAOneShotState)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Path = WriteGraph(TEXT("machine_remaining"), MachineGraph(TEXT(""),
			TEXT("    <state_machine id=\"M\" entry=\"Jump\">\n      <state id=\"Jump\" pose=\"JumpP\"/>\n      <state id=\"Fall\" pose=\"FallP\"/>\n      <transition from=\"Jump\" to=\"Fall\" when=\"time_remaining lt 0.1\" blend=\"0.1\"/>\n    </state_machine>"),
			TEXT("    <sequence id=\"JumpP\" asset=\"Jump\" loop=\"false\"/>\n    <sequence id=\"FallP\" asset=\"Fall\"/>")));
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 2);
		ASSERT_THAT(AreEqual(FName(TEXT("Jump")), Component.GetCurrentState(TEXT("M"))));
		Step(Character, 90);
		ASSERT_THAT(AreEqual(FName(TEXT("Fall")), Component.GetCurrentState(TEXT("M"))));
	}

	TEST_METHOD(AnyStateTransitionReadsPawnFalling)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Path = WriteGraph(TEXT("machine_any"), MachineGraph(TEXT("    <bool id=\"Falling\" source=\"pawn.is_falling\"/>"),
			TEXT("    <state_machine id=\"M\">\n      <state id=\"Idle\" pose=\"IdleP\"/>\n      <state id=\"Fall\" pose=\"FallP\"/>\n      <transition from=\"*\" to=\"Fall\" when=\"Falling\"/>\n      <transition from=\"Fall\" to=\"Idle\" when=\"not Falling and state_time gt 0.2\"/>\n    </state_machine>"),
			TEXT("    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <sequence id=\"FallP\" asset=\"Fall\"/>")));
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 2);
		ASSERT_THAT(AreEqual(FName(TEXT("Idle")), Component.GetCurrentState(TEXT("M"))));
		Character.GetCharacterMovement()->SetMovementMode(MOVE_Falling);
		Step(Character, 2);
		ASSERT_THAT(AreEqual(FName(TEXT("Fall")), Component.GetCurrentState(TEXT("M"))));
		Character.GetCharacterMovement()->SetMovementMode(MOVE_Walking);
		Step(Character, 2);
		ASSERT_THAT(AreEqual(FName(TEXT("Fall")), Component.GetCurrentState(TEXT("M")), TEXT("state_time gt 0.2 holds the state")));
		Step(Character, 10);
		ASSERT_THAT(AreEqual(FName(TEXT("Idle")), Component.GetCurrentState(TEXT("M"))));
	}

	TEST_METHOD(SlotShowsAMontage)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		UAnimMontage* Montage = LoadObject<UAnimMontage>(nullptr, TEXT("/Game/Characters/Mannequins/Anims/Pistol/MM_Pistol_Fire_Montage.MM_Pistol_Fire_Montage"));
		ASSERT_THAT(IsNotNull(Montage));
		ASSERT_THAT(IsTrue(Montage->SlotAnimTracks.Num() > 0));
		const FName SlotName = Montage->SlotAnimTracks[0].SlotName;
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Path = WriteGraph(TEXT("slot"), MachineGraph(TEXT(""), FString::Printf(TEXT("    <slot id=\"S\" name=\"%s\" source=\"IdleP\"/>"), *SlotName.ToString()),
			TEXT("    <sequence id=\"IdleP\" asset=\"Idle\"/>"), TEXT("S")));
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 2);
		UAnimInstance* Instance = Character.GetMesh()->GetAnimInstance();
		ASSERT_THAT(IsTrue(Instance->Montage_Play(Montage) > 0.f));
		Step(Character, 3);
		ASSERT_THAT(IsTrue(Instance->Montage_IsPlaying(Montage)));
		ASSERT_THAT(IsTrue(Instance->GetSlotMontageGlobalWeight(SlotName) > 0.f, *FString::Printf(TEXT("slot %s weight"), *SlotName.ToString())));
	}

	TEST_METHOD(FullUnarmedPortRunsWithFootIkAndSwitchesToFall)
	{
		ANIMANTIS_NEEDS_TEMPLATE_PORT();
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.bPublishSnapshot = true;
		const FString Path = WriteGraph(TEXT("unarmed"), UnarmedGraph());
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 5);
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		ASSERT_THAT(IsTrue(Snapshot->bFull));
		ASSERT_THAT(AreEqual(2, Snapshot->Machines.Num()));
		ASSERT_THAT(AreEqual(FName(TEXT("Locomotion")), Component.GetCurrentState(TEXT("Main"))));
		ASSERT_THAT(AreEqual(FName(TEXT("Idle")), Component.GetCurrentState(TEXT("Loco"))));
		const FAniMantisRuntimeNode* Idle = Snapshot->Nodes.FindByPredicate([](const FAniMantisRuntimeNode& Node) { return Node.Id == TEXT("IdleP"); });
		ASSERT_THAT(IsTrue(Idle && FMath::IsNearlyEqual(Idle->Weight, 1.f)));
		// The Control Rig instance the stock node creates is only referenced through the anim instance's GC hook.
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		Step(Character, 3);
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		Character.GetCharacterMovement()->SetMovementMode(MOVE_Falling);
		Step(Character, 15);
		ASSERT_THAT(AreEqual(FName(TEXT("FallLoop")), Component.GetCurrentState(TEXT("Main"))));
		Character.GetCharacterMovement()->SetMovementMode(MOVE_Walking);
		Step(Character, 2);
		ASSERT_THAT(AreEqual(FName(TEXT("Land")), Component.GetCurrentState(TEXT("Main"))));
		Step(Character, 60);
		ASSERT_THAT(AreEqual(FName(TEXT("Locomotion")), Component.GetCurrentState(TEXT("Main"))));
		ASSERT_THAT(IsFalse(BoneLocation(Character, TEXT("foot_l")).ContainsNaN()));
	}

	TEST_METHOD(RejectedHostInputLogsOnce)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		// A host writing every frame to a component with no active graph (or an input the graph lacks): the diagnostic
		// each time, the warning once (2026-12-02: 1561 lines per packaged run from the talk pose bridge).
		TestRunner->AddExpectedMessagePlain(TEXT("AniMantis host input rejected"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
		for (int32 Frame = 0; Frame < 3; ++Frame)
		{
			ASSERT_THAT(IsFalse(Component.SetFloatInput(TEXT("Missing"), 1.f)));
			ASSERT_THAT(IsFalse(Component.SetVectorInput(TEXT("MissingVector"), FVector::OneVector)));
			ASSERT_THAT(AreEqual(static_cast<int32>(EAniMantisDiagnosticCode::HostInputRejected),
				static_cast<int32>(Component.GetLastDiagnostics().Items.Last().Code)));
		}
	}

	TEST_METHOD(AimOffsetBendsTheSpineWithPitch)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Xml = FString::Printf(TEXT(R"(<animantis version="2">
  <inputs>
    <float id="Pitch" source="host"/>
  </inputs>
  <resources>
    <sequence id="Ads" path="%s/Rifle/MF_Rifle_Idle_ADS.MF_Rifle_Idle_ADS"/>
    <blendspace id="Aim" path="%s/Rifle/AIM/AO_Rifle.AO_Rifle"/>
    <sequence id="Idle" path="%s/Unarmed/MM_Idle.MM_Idle"/>
  </resources>
  <graph output="Upper">
    <layered id="Upper" base="IdleP" layer="Aimed" bone="spine_01" depth="0"/>
    <aim_offset id="Aimed" asset="Aim" base="AdsP" x="0" y="Pitch"/>
    <sequence id="AdsP" asset="Ads"/>
    <sequence id="IdleP" asset="Idle"/>
  </graph>
</animantis>
)"), Anims, Anims, Anims);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("aim"), Xml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 3);
		const FVector Level = BoneLocation(Character, TEXT("head"));
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Pitch"), 60.f)));
		Step(Character, 3);
		const FVector Up = BoneLocation(Character, TEXT("head"));
		ASSERT_THAT(IsTrue(FVector::Dist(Level, Up) > 2.0, FString::Printf(TEXT("head moved %f cm"), FVector::Dist(Level, Up))));
	}

	TEST_METHOD(LookAtTurnsTheHeadAndACacheFeedsTwoParents)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Xml = FString::Printf(TEXT(R"(<animantis version="2">
  <inputs>
    <float id="Yaw" source="host"/>
  </inputs>
  <resources>
    <sequence id="Idle" path="%s/Unarmed/MM_Idle.MM_Idle"/>
    <sequence id="Fall" path="%s/Unarmed/Jump/MM_Fall_Loop.MM_Fall_Loop"/>
  </resources>
  <graph output="Look">
    <look_at id="Look" source="Upper" bone="spine_03 neck_01 head" yaw="Yaw" limit="80"/>
    <layered id="Upper" base="Shared" layer="Mix" bone="spine_01"/>
    <blend2 id="Mix" a="Shared" b="FallP" alpha="0.5"/>
    <cache id="Shared" source="IdleP"/>
    <sequence id="IdleP" asset="Idle"/>
    <sequence id="FallP" asset="Fall"/>
  </graph>
</animantis>
)"), Anims, Anims);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("look_cache"), Xml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 3);
		const int32 Head = Character.GetMesh()->GetBoneIndex(TEXT("head"));
		const FQuat Before = Character.GetMesh()->GetBoneTransform(Head, FTransform::Identity).GetRotation();
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Yaw"), 60.f)));
		Step(Character, 1);
		const FQuat After = Character.GetMesh()->GetBoneTransform(Head, FTransform::Identity).GetRotation();
		const float Degrees = FMath::RadiansToDegrees(Before.AngularDistance(After));
		ASSERT_THAT(IsTrue(Degrees > 45.f && Degrees < 75.f, FString::Printf(TEXT("the head turned %.1f degrees for a 60 degree yaw"), Degrees)));
	}

	/** Motion matching on a transient database of the template's idle and jog loops: idle when still, jog when moving. */
	// Vector inputs: a host vector drives two_bone_ik to a world point, look_at follows a world point, and owner / pawn
	// vectors read the movement component's velocity.
	// modify_bone: a host vector turns a bone in its own space (additive), the way the weapon grip turns the left hand.
	TEST_METHOD(ModifyBoneTurnsABoneByAVectorInput)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Xml = TEXT("<animantis version=\"2\">\n  <inputs>\n    <vector id=\"Turn\" source=\"host\"/>\n  </inputs>\n")
			+ UnarmedResources() + TEXT(R"(  <graph output="M">
    <modify_bone id="M" source="IdleP" bone="hand_l" rotation="Turn"/>
    <sequence id="IdleP" asset="Idle"/>
  </graph>
</animantis>
)");
		const FString Path = WriteGraph(TEXT("modify_bone"), Xml);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		USkeletalMeshComponent* Mesh = Character.GetMesh();
		Step(Character, 3);
		const FQuat Before = Mesh->GetBoneQuaternion(TEXT("hand_l"));
		const FVector HandBefore = Mesh->GetBoneLocation(TEXT("hand_l"));
		ASSERT_THAT(IsTrue(Component.SetVectorInput(TEXT("Turn"), FVector(0.0, 0.0, 40.0))));
		Step(Character, 3);
		const FQuat After = Mesh->GetBoneQuaternion(TEXT("hand_l"));
		const float Degrees = FMath::RadiansToDegrees(static_cast<float>(Before.AngularDistance(After)));
		const double Moved = FVector::Dist(HandBefore, Mesh->GetBoneLocation(TEXT("hand_l")));
		AddInfo(FString::Printf(TEXT("hand_l turned %.1f degrees and moved %.2f cm for a 40 degree roll"), Degrees, Moved));
		// The idle keeps playing between the two reads, so both bounds leave room for its own motion.
		ASSERT_THAT(IsTrue(Degrees > 30.f && Degrees < 50.f, TEXT("modify_bone turns the bone by the input")));
		ASSERT_THAT(IsTrue(Moved < 2.0, TEXT("a rotation-only modify_bone leaves the bone where it is")));
	}

	TEST_METHOD(ModifyBoneAtZeroAlphaLeavesTheBone)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Xml = TEXT("<animantis version=\"2\">\n  <inputs>\n    <vector id=\"Turn\" source=\"host\"/>\n")
			TEXT("    <float id=\"Weight\" source=\"host\"/>\n  </inputs>\n")
			+ UnarmedResources() + TEXT(R"(  <graph output="M">
    <modify_bone id="M" source="IdleP" bone="hand_l" rotation="Turn" alpha="Weight"/>
    <sequence id="IdleP" asset="Idle"/>
  </graph>
</animantis>
)");
		const FString Path = WriteGraph(TEXT("modify_bone_alpha"), Xml);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		USkeletalMeshComponent* Mesh = Character.GetMesh();
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Weight"), 0.f)));
		Step(Character, 3);
		const FQuat Before = Mesh->GetBoneQuaternion(TEXT("hand_l"));
		ASSERT_THAT(IsTrue(Component.SetVectorInput(TEXT("Turn"), FVector(30.0, -20.0, 140.0))));
		Step(Character, 3);
		const FQuat Off = Mesh->GetBoneQuaternion(TEXT("hand_l"));
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Weight"), 1.f)));
		Step(Character, 3);
		const FQuat On = Mesh->GetBoneQuaternion(TEXT("hand_l"));
		const float OffDegrees = FMath::RadiansToDegrees(static_cast<float>(Before.AngularDistance(Off)));
		const float OnDegrees = FMath::RadiansToDegrees(static_cast<float>(Before.AngularDistance(On)));
		AddInfo(FString::Printf(TEXT("hand_l turned %.1f degrees at alpha 0 and %.1f at alpha 1"), OffDegrees, OnDegrees));
		ASSERT_THAT(IsTrue(OffDegrees < 5.f, TEXT("modify_bone at alpha 0 leaves the bone alone")));
		ASSERT_THAT(IsTrue(OnDegrees > 60.f, TEXT("modify_bone at alpha 1 turns the bone")));
	}

	TEST_METHOD(CopyBonePutsTheTargetOnTheSource)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Xml = TEXT("<animantis version=\"2\">\n  <inputs>\n    <float id=\"Weight\" source=\"host\"/>\n  </inputs>\n")
			+ UnarmedResources() + TEXT(R"(  <graph output="C">
    <copy_bone id="C" source="IdleP" from="hand_r" bone="ik_hand_l" alpha="Weight"/>
    <sequence id="IdleP" asset="Idle"/>
  </graph>
</animantis>
)");
		const FString Path = WriteGraph(TEXT("copy_bone"), Xml);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		USkeletalMeshComponent* Mesh = Character.GetMesh();
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Weight"), 0.f)));
		Step(Character, 3);
		const double Off = FVector::Dist(Mesh->GetBoneLocation(TEXT("ik_hand_l")), Mesh->GetBoneLocation(TEXT("hand_r")));
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Weight"), 1.f)));
		Step(Character, 3);
		const double On = FVector::Dist(Mesh->GetBoneLocation(TEXT("ik_hand_l")), Mesh->GetBoneLocation(TEXT("hand_r")));
		const float Turn = FMath::RadiansToDegrees(static_cast<float>(Mesh->GetBoneQuaternion(TEXT("ik_hand_l"))
			.AngularDistance(Mesh->GetBoneQuaternion(TEXT("hand_r")))));
		AddInfo(FString::Printf(TEXT("ik_hand_l to hand_r: %.2f cm at alpha 0, %.2f cm and %.2f deg at alpha 1"), Off, On, Turn));
		ASSERT_THAT(IsTrue(Off > 5.0, TEXT("at alpha 0 ik_hand_l keeps its own pose")));
		ASSERT_THAT(IsTrue(On < 0.1 && Turn < 0.5f, TEXT("at alpha 1 ik_hand_l takes hand_r's transform")));
	}

	/**
	 * aim_weapon: a "weapon" on hand_r with its bore along the hand's X, 20 cm out. A target ahead and to the side; at
	 * alpha 1 the bore points at it (within half a degree), at alpha 0 the hand keeps the clip's turn. With a chain the
	 * spine takes part of the turn, so the hand turns less against its own parent.
	 */
	TEST_METHOD(AimWeaponPointsTheBoreAtTheTarget)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Xml = TEXT("<animantis version=\"2\">\n  <inputs>\n    <vector id=\"Target\" source=\"host\"/>\n")
			TEXT("    <float id=\"Weight\" source=\"host\"/>\n    <float id=\"Share\" source=\"host\"/>\n  </inputs>\n")
			+ UnarmedResources() + TEXT(R"(  <graph output="A">
    <aim_weapon id="A" source="IdleP" bone="hand_r" muzzle="20 0 0" axis="1 0 0" target="Target" limit="90" alpha="Weight"
                chain="spine_03 spine_04 spine_05" chain_share="Share"/>
    <sequence id="IdleP" asset="Idle"/>
  </graph>
</animantis>
)");
		const FString Path = WriteGraph(TEXT("aim_weapon"), Xml);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		USkeletalMeshComponent* Mesh = Character.GetMesh();
		auto BoreError = [Mesh](const FVector& Target)
		{
			const FTransform Hand = Mesh->GetBoneTransform(Mesh->GetBoneIndex(TEXT("hand_r")));
			const FVector Muzzle = Hand.TransformPosition(FVector(20.0, 0.0, 0.0));
			const FVector Bore = Hand.TransformVectorNoScale(FVector::ForwardVector).GetSafeNormal();
			return FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(Bore, (Target - Muzzle).GetSafeNormal()), -1.0, 1.0)));
		};
		const FVector Target = Mesh->GetBoneLocation(TEXT("upperarm_r")) + Character.GetActorForwardVector() * 800.0
			+ Character.GetActorRightVector() * 150.0 + FVector(0.0, 0.0, 60.0);
		ASSERT_THAT(IsTrue(Component.SetVectorInput(TEXT("Target"), Target)));
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Share"), 0.f)));
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Weight"), 0.f)));
		Step(Character, 3);
		const double Off = BoreError(Target);
		const FQuat SpineOff = Mesh->GetBoneQuaternion(TEXT("spine_05"));
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Weight"), 1.f)));
		Step(Character, 3);
		const double On = BoreError(Target);
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Share"), 0.5f)));
		Step(Character, 3);
		const double Chained = BoreError(Target);
		const float SpineTurn = FMath::RadiansToDegrees(static_cast<float>(SpineOff.AngularDistance(Mesh->GetBoneQuaternion(TEXT("spine_05")))));
		AddInfo(FString::Printf(TEXT("bore off the target: %.2f deg at alpha 0, %.3f at alpha 1, %.3f with half on the spine (spine_05 turned %.1f deg)"),
			Off, On, Chained, SpineTurn));
		ASSERT_THAT(IsTrue(Off > 5.0, TEXT("the idle hand does not point at the target by itself")));
		ASSERT_THAT(IsTrue(On < 0.5, TEXT("aim_weapon puts the bore on the target")));
		ASSERT_THAT(IsTrue(Chained < 0.5, TEXT("with a chain the bore still ends on the target")));
		ASSERT_THAT(IsTrue(SpineTurn > 1.f, TEXT("the chain takes part of the turn")));
	}

	/**
	 * steady_bone on the pelvis: at alpha 0 the idle's pelvis is untouched; with amount 1 and height_alpha 1 the pelvis
	 * sits at the given height (component space) whatever the clip does, and its children come with it.
	 */
	TEST_METHOD(SteadyBoneLevelsThePelvis)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Xml = TEXT("<animantis version=\"2\">\n  <inputs>\n    <float id=\"Weight\" source=\"host\"/>\n")
			TEXT("    <float id=\"Height\" source=\"host\"/>\n  </inputs>\n")
			+ UnarmedResources() + TEXT(R"(  <graph output="A">
    <steady_bone id="A" source="IdleP" bone="pelvis" amount="1" side_amount="1" height="Height" height_alpha="1" alpha="Weight"/>
    <sequence id="IdleP" asset="Idle"/>
  </graph>
</animantis>
)");
		const FString Path = WriteGraph(TEXT("steady_bone"), Xml);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		USkeletalMeshComponent* Mesh = Character.GetMesh();
		const int32 Pelvis = Mesh->GetBoneIndex(TEXT("pelvis"));
		const int32 Head = Mesh->GetBoneIndex(TEXT("head"));
		auto ComponentZ = [Mesh](const int32 Bone) { return Mesh->GetBoneTransform(Bone, FTransform::Identity).GetLocation().Z; };
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Weight"), 0.f)));
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Height"), 0.f)));
		Step(Character, 3);
		const double PelvisOff = ComponentZ(Pelvis);
		const double HeadOff = ComponentZ(Head);
		const double Wanted = PelvisOff - 15.0;
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Height"), static_cast<float>(Wanted))));
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Weight"), 1.f)));
		Step(Character, 3);
		const double PelvisOn = ComponentZ(Pelvis);
		const double HeadOn = ComponentZ(Head);
		AddInfo(FString::Printf(TEXT("pelvis z %.2f at alpha 0, %.2f at alpha 1 (wanted %.2f); head moved %.2f cm"),
			PelvisOff, PelvisOn, Wanted, HeadOn - HeadOff));
		ASSERT_THAT(IsTrue(FMath::Abs(PelvisOn - Wanted) < 0.5, TEXT("the pelvis sits at the level height")));
		ASSERT_THAT(IsTrue(FMath::Abs((HeadOn - HeadOff) - (PelvisOn - PelvisOff)) < 1.0, TEXT("the children follow the pelvis")));
	}

	TEST_METHOD(VectorInputsDriveTwoBoneIKAndLookAt)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.bPublishSnapshot = true;
		const FString Xml = TEXT("<animantis version=\"2\">\n  <inputs>\n")
			TEXT("    <vector id=\"Target\" source=\"host\"/>\n    <vector id=\"Look\" source=\"host\"/>\n    <float id=\"Reach\" source=\"host\"/>\n")
			TEXT("    <vector id=\"Vel\" source=\"owner.CharacterMovement.Velocity\"/>\n    <vector id=\"PawnVel\" source=\"pawn.velocity\"/>\n")
			TEXT("  </inputs>\n") + UnarmedResources() + TEXT(R"(  <graph output="IK">
    <two_bone_ik id="IK" source="L" bone="hand_r" effector="Target" alpha="Reach"/>
    <look_at id="L" source="IdleP" bone="neck_01 head" target="Look" limit="80"/>
    <sequence id="IdleP" asset="Idle"/>
  </graph>
</animantis>
)");
		const FString Path = WriteGraph(TEXT("vectors"), Xml);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		USkeletalMeshComponent* Mesh = Character.GetMesh();
		const FVector Head = Mesh->GetBoneLocation(TEXT("head"));
		Component.SetVectorInput(TEXT("Look"), Head + Character.GetActorForwardVector() * 300.0);
		Step(Character, 3);

		// IK off (alpha 0) first: the shoulder, then a reachable point 35 cm ahead of it.
		const FVector Shoulder = Mesh->GetBoneLocation(TEXT("upperarm_r"));
		const FVector Target = Shoulder + Character.GetActorForwardVector() * 35.0 - FVector(0.0, 0.0, 15.0);
		ASSERT_THAT(IsTrue(Component.SetVectorInput(TEXT("Target"), Target)));
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Reach"), 1.f)));
		Step(Character, 3);
		const double Miss = FVector::Dist(Mesh->GetBoneLocation(TEXT("hand_r")), Target);
		AddInfo(FString::Printf(TEXT("hand_r misses the target by %.2f cm"), Miss));
		ASSERT_THAT(IsTrue(Miss < 2.0, TEXT("two_bone_ik puts the hand on the vector target")));

		// The head turns towards a point on the left, then on the right.
		const FVector Side = FVector::CrossProduct(FVector::UpVector, Character.GetActorForwardVector());
		Component.SetVectorInput(TEXT("Look"), Head - Side * 300.0);
		Step(Character, 2);
		const FQuat Left = Mesh->GetBoneQuaternion(TEXT("head"));
		Component.SetVectorInput(TEXT("Look"), Head + Side * 300.0);
		Step(Character, 2);
		const FQuat Right = Mesh->GetBoneQuaternion(TEXT("head"));
		const float Turn = FMath::RadiansToDegrees(static_cast<float>(Left.AngularDistance(Right)));
		AddInfo(FString::Printf(TEXT("head turns %.1f degrees between a left and a right target"), Turn));
		ASSERT_THAT(IsTrue(Turn > 60.f, TEXT("look_at follows the target point")));

		Character.GetCharacterMovement()->Velocity = FVector(120.0, -40.0, 0.0);
		Step(Character, 1);
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		ASSERT_THAT(IsTrue(Snapshot && Snapshot->bFull));
		auto InputValue = [Snapshot](const TCHAR* Id)
		{
			const FAniMantisRuntimeInput* Input = Snapshot->Inputs.FindByPredicate([Id](const FAniMantisRuntimeInput& Item) { return Item.Id == FName(Id); });
			return Input ? Input->Value : -1.f;
		};
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(InputValue(TEXT("Vel.x")), 120.f) && FMath::IsNearlyEqual(InputValue(TEXT("Vel.y")), -40.f), TEXT("owner vector path")));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(InputValue(TEXT("PawnVel.x")), 120.f) && FMath::IsNearlyEqual(InputValue(TEXT("PawnVel.y")), -40.f), TEXT("pawn.velocity")));
	}

	// Turn in place: standing, pawn.root_yaw_offset takes the opposite of the actor's turn and rotate_root keeps the
	// pelvis facing where it faced; moving blends the offset out.
	TEST_METHOD(RootYawOffsetKeepsTheBodyWhileTheActorTurns)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.bPublishSnapshot = true;
		const FString Xml = TEXT("<animantis version=\"2\">\n  <inputs>\n    <float id=\"Offset\" source=\"pawn.root_yaw_offset\"/>\n  </inputs>\n")
			+ UnarmedResources() + TEXT(R"(  <graph output="R">
    <rotate_root id="R" source="IdleP" yaw="Offset"/>
    <sequence id="IdleP" asset="Idle"/>
  </graph>
</animantis>
)");
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("turn_in_place"), Xml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		USkeletalMeshComponent* Mesh = Character.GetMesh();
		Step(Character, 3);
		const FVector Before = Mesh->GetBoneQuaternion(TEXT("pelvis")).GetAxisX();
		Character.SetActorRotation(FRotator(0.0, 40.0, 0.0));
		Step(Character, 2);
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		ASSERT_THAT(IsTrue(Snapshot && Snapshot->bFull && Snapshot->Inputs.Num() == 1));
		const float Offset = Snapshot->Inputs[0].Value;
		const FVector After = Mesh->GetBoneQuaternion(TEXT("pelvis")).GetAxisX();
		const float Drift = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(static_cast<float>(FVector::DotProduct(Before, After)), -1.f, 1.f)));
		AddInfo(FString::Printf(TEXT("actor turned 40: offset %.1f, pelvis drift %.1f degrees"), Offset, Drift));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Offset, -40.f, 0.5f), TEXT("the offset takes the opposite of the turn")));
		ASSERT_THAT(IsTrue(Drift < 5.f, TEXT("rotate_root keeps the body's world facing")));

		Character.GetCharacterMovement()->Velocity = FVector(300.0, 0.0, 0.0);
		Step(Character, 30);
		ASSERT_THAT(IsTrue(FMath::Abs(Component.GetPublishedSnapshot()->Inputs[0].Value) < 2.f, TEXT("moving blends the offset out")));
	}

	// Physics layer: rigid_body runs the mesh's physics asset in the graph. With every body simulated and alpha blended
	// in by a host input, gravity takes the pose; at alpha 0 the animation stays as it was.
	TEST_METHOD(RigidBodyBlendsPhysicsOverTheAnimation)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
#if ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION < 7
		AddInfo(TEXT("skipped: simulate_all (bUseDefaultAsSimulated) needs UE 5.7+"));
#else
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Xml = TEXT("<animantis version=\"2\">\n  <inputs>\n    <float id=\"Physics\" source=\"host\"/>\n  </inputs>\n")
			+ UnarmedResources() + TEXT(R"(  <graph output="Body">
    <rigid_body id="Body" source="IdleP" alpha="Physics" simulate_all="true"/>
    <sequence id="IdleP" asset="Idle"/>
  </graph>
</animantis>
)");
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("rigid_body"), Xml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 10);
		const double Animated = BoneLocation(Character, TEXT("head")).Z;
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Physics"), 1.f)));
		Step(Character, 45);
		const double Simulated = BoneLocation(Character, TEXT("head")).Z;
		AddInfo(FString::Printf(TEXT("head height: %.1f cm animated, %.1f cm after 1.5 s of simulation"), Animated, Simulated));
		ASSERT_THAT(IsTrue(Animated - Simulated > 20.0, TEXT("the simulated bodies fall under gravity")));
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Physics"), 0.f)));
		Step(Character, 3);
		ASSERT_THAT(IsTrue(FMath::Abs(BoneLocation(Character, TEXT("head")).Z - Animated) < 3.0, TEXT("alpha 0 gives the animation back")));
#endif
	}

	// mirror: a table built from the skeleton's left / right names; switched on by an input, the left hand takes the
	// right hand's place reflected across X.
	TEST_METHOD(MirrorSwapsAndReflectsTheSides)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
#if WITH_EDITOR
		USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SK_Mannequin.SK_Mannequin"));
		ASSERT_THAT(IsNotNull(Skeleton));
		FString Why;
		UMirrorDataTable* Table = AniMantisMirrorTable::Make(CreatePackage(TEXT("/Game/AniMantisTests/MDT_Test")), TEXT("MDT_Test"), *Skeleton, RF_Public | RF_Transient, Why);
		ASSERT_THAT(IsNotNull(Table, Why));
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Xml = FString::Printf(TEXT("<animantis version=\"2\">\n  <inputs>\n    <bool id=\"Flip\" source=\"host\"/>\n  </inputs>\n  <resources>\n")
			TEXT("    <sequence id=\"Idle\" path=\"%s/Unarmed/MM_Idle.MM_Idle\"/>\n    <mirror_table id=\"Sides\" path=\"%s\"/>\n  </resources>\n")
			TEXT("  <graph output=\"M\">\n    <mirror id=\"M\" source=\"IdleP\" table=\"Sides\" mirror=\"Flip\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>\n  </graph>\n</animantis>\n"),
			Anims, *Table->GetPathName());
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("mirror"), Xml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 2);
		const FVector Right = BoneLocation(Character, TEXT("hand_r"));
		const FVector LeftBefore = BoneLocation(Character, TEXT("hand_l"));
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Flip"), true)));
		Step(Character, 2);
		const FVector Left = BoneLocation(Character, TEXT("hand_l"));
		const FVector Want(-Right.X, Right.Y, Right.Z);
		AddInfo(FString::Printf(TEXT("%d mirrored rows; hands %s / %s, mirrored left hand %s"), Table->GetRowMap().Num(), *LeftBefore.ToCompactString(), *Right.ToCompactString(), *Left.ToCompactString()));
		ASSERT_THAT(IsTrue(FVector::Dist(Left, Want) < 2.0, TEXT("the left hand takes the right hand's reflected place")));
#else
		AddInfo(TEXT("skipped: mirror tables are built in the editor"));
#endif
	}

	// Distance matching: a sequence with distance= plays where its Distance curve equals the input; pawn.stop_distance
	// predicts where braking ends.
	TEST_METHOD(DistanceMatchingFollowsTheCurve)
	{
#if WITH_EDITOR
		// A clip with a real distance curve; the template clips carry no varying curves.
		const UAnimSequence* Land = DistanceClip(TEXT("Stop"));
		USkeletalMesh* DistanceSkeletalMesh = DistanceMesh();
		const FName CurveName(TEXT("Distance"));
		if (!Land || !DistanceSkeletalMesh || !Land->HasCurveData(CurveName, false))
		{
			AddInfo(TEXT("skipped: needs a clip with a distance curve (-AniMantisDistanceStop= / Mesh=)"));
			return;
		}
		const FString LandPath = Land->GetPathName();
		const float Want = Land->GetPlayLength() * 0.4f;
		const float Distance = Land->EvaluateCurveData(CurveName, FAnimExtractContext(static_cast<double>(Want)));
		ACharacter& Character = Spawner.SpawnActor<ACharacter>();
		Character.GetMesh()->SetSkeletalMesh(DistanceSkeletalMesh);
		Character.GetMesh()->bEnableUpdateRateOptimizations = false;
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.bPublishSnapshot = true;
		const FString Xml = FString::Printf(TEXT("<animantis version=\"2\">\n  <inputs>\n    <float id=\"Dist\" source=\"host\"/>\n    <float id=\"Stop\" source=\"pawn.stop_distance\"/>\n  </inputs>\n")
			TEXT("  <resources>\n    <sequence id=\"Land\" path=\"%s\"/>\n  </resources>\n  <graph output=\"P\">\n    <sequence id=\"P\" asset=\"Land\" distance=\"Dist\" curve=\"%s\"/>\n  </graph>\n</animantis>\n"), *LandPath, *CurveName.ToString());
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("distance"), Xml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Dist"), Distance)));
		Character.GetCharacterMovement()->SetMovementMode(MOVE_Walking);
		Character.GetCharacterMovement()->Velocity = FVector(300.0, 0.0, 0.0);
		Step(Character, 3);
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		ASSERT_THAT(IsTrue(Snapshot && Snapshot->bFull && Snapshot->Nodes.Num() == 1 && Snapshot->Inputs.Num() == 2));
		const float Time = Snapshot->Nodes[0].Time;
		const float Reached = Land->EvaluateCurveData(CurveName, FAnimExtractContext(static_cast<double>(Time)));
		AddInfo(FString::Printf(TEXT("%s curve %s: %.2f -> time %.3f s (curve %.2f there; sampled at %.3f s); braking from 300 cm/s stops in %.1f cm"),
			*Land->GetName(), *CurveName.ToString(), Distance, Time, Reached, Want, Snapshot->Inputs[1].Value));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Reached, Distance, 0.05f * FMath::Max(1.f, FMath::Abs(Distance))), TEXT("the clip time sits where the curve equals the distance")));
		ASSERT_THAT(IsTrue(Snapshot->Inputs[1].Value > 1.f, TEXT("a braking pawn predicts a stop distance (stock friction: a few cm from 300 cm/s)")));
#else
		AddInfo(TEXT("skipped: raw curves are read in the editor"));
#endif
	}

	// Blend profiles: an inertialized transition with a profile blends each bone over its own time. Two characters take
	// the same transition, one with a profile that speeds up hand_r 10x: the right hands differ mid-blend, the left match.
	TEST_METHOD(BlendProfileScalesEachBonesBlendTime)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SK_Mannequin.SK_Mannequin"));
		ASSERT_THAT(IsNotNull(Skeleton));
		const FName ProfileName(TEXT("AniMantisTestProfile"));
		UBlendProfile* Profile = Skeleton->GetBlendProfile(ProfileName);
		if (!Profile)
		{
			Profile = Skeleton->CreateNewBlendProfile(ProfileName);
		}
		ASSERT_THAT(IsNotNull(Profile));
		// Time factors, as inertialization reads them (a new profile is a weight-factor profile).
		Profile->Mode = EBlendProfileMode::TimeFactor;
		Profile->SetBoneBlendScale(FName(TEXT("hand_r")), 0.1f, false, true);
		AddInfo(FString::Printf(TEXT("profile: %d entries, hand_r scale %.2f, mode %d"), Profile->GetNumBlendEntries(), Profile->GetBoneBlendScale(FName(TEXT("hand_r"))), static_cast<int32>(Profile->GetMode())));
		auto Graph = [](const TCHAR* ProfileAttribute)
		{
			return TEXT("<animantis version=\"2\">\n  <inputs>\n    <bool id=\"Go\" source=\"host\"/>\n  </inputs>\n") + UnarmedResources()
				+ FString::Printf(TEXT("  <graph output=\"I\">\n    <inertialize id=\"I\" source=\"M\"/>\n    <state_machine id=\"M\">\n      <state id=\"A\" pose=\"IdleP\"/>\n      <state id=\"B\" pose=\"FallP\"/>\n")
					TEXT("      <transition from=\"A\" to=\"B\" when=\"Go\" blend=\"0.5\" mode=\"inertialize\"%s/>\n    </state_machine>\n")
					TEXT("    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <sequence id=\"FallP\" asset=\"Fall\"/>\n  </graph>\n</animantis>\n"), ProfileAttribute);
		};
		ACharacter& Plain = SpawnManny(Spawner);
		ACharacter& Profiled = SpawnManny(Spawner);
		UAniMantisGraphComponent& PlainGraph = AddComponent(Plain);
		UAniMantisGraphComponent& ProfiledGraph = AddComponent(Profiled);
		{ const bool bActivated = PlainGraph.UseGraphFile(*Plain.GetMesh(), WriteGraph(TEXT("profile_plain"), Graph(TEXT("")))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(PlainGraph))); }
		{ const bool bActivated = ProfiledGraph.UseGraphFile(*Profiled.GetMesh(), WriteGraph(TEXT("profile_on"), Graph(TEXT(" profile=\"AniMantisTestProfile\"")))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(ProfiledGraph))); }
		Step(Plain, 10);
		Step(Profiled, 10);
		PlainGraph.SetBoolInput(TEXT("Go"), true);
		ProfiledGraph.SetBoolInput(TEXT("Go"), true);
		Step(Plain, 4);
		Step(Profiled, 4);
		// The profile speeds up hand_r's own (local) transform: its rotation; its position follows the arm.
		auto Turn = [](const ACharacter& A, const ACharacter& B, const TCHAR* Bone)
		{
			return FMath::RadiansToDegrees(A.GetMesh()->GetBoneQuaternion(Bone).AngularDistance(B.GetMesh()->GetBoneQuaternion(Bone)));
		};
		const double Right = Turn(Plain, Profiled, TEXT("hand_r"));
		const double Left = Turn(Plain, Profiled, TEXT("hand_l"));
		AddInfo(FString::Printf(TEXT("0.13 s into a 0.5 s blend: right hands %.2f degrees apart (hand_r blends 10x faster with the profile), left hands %.2f degrees"), Right, Left));
		Skeleton->BlendProfiles.Remove(Profile);
		ASSERT_THAT(IsTrue(Right > 2.0 && Left < 0.1, TEXT("the profile changes only its bones' blend")));
		FAniMantisDiagnosticList Out;
		// A crossfade takes a profile too (Runtime.MachineFolding).
		ASSERT_THAT(IsTrue(AniMantisCompiler::CompileString(TEXT("x.xml"), Graph(TEXT(" profile=\"P\"")).Replace(TEXT(" mode=\"inertialize\""), TEXT("")), Out).IsValid(),
			TEXT("a crossfade may name a profile")));
	}

	// A copy_pose inside a linked layer graph makes the driven mesh tick after its source, as one in the top graph does.
	TEST_METHOD(ALayersCopyPoseTicksAfterItsSource)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		USkeletalMeshComponent* Body = NewObject<USkeletalMeshComponent>(&Character, TEXT("Body"));
		Body->SetSkeletalMesh(Character.GetMesh()->GetSkeletalMeshAsset());
		// A sibling, not a child: the engine already orders a mesh after its attach parent.
		Body->SetupAttachment(Character.GetRootComponent());
		Body->RegisterComponent();
		const FString Layer = WriteGraph(TEXT("layer_copy_pose"), FString::Printf(TEXT("<animantis version=\"2\">\n  <graph output=\"C\">\n    <copy_pose id=\"C\" component=\"%s\"/>\n  </graph>\n</animantis>\n"), *Character.GetMesh()->GetName()));
		const FString Host = WriteGraph(TEXT("layer_copy_pose_host"), TEXT("<animantis version=\"2\">\n") + UnarmedResources() + TEXT(R"(  <graph output="L">
    <layer id="L" source="Base"/>
    <sequence id="Base" asset="Idle"/>
  </graph>
</animantis>
)"));
		UAniMantisGraphComponent& Component = AddComponent(Character);
		{ const bool bActivated = Component.UseGraphFile(*Body, Host); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		auto WaitsForTheParent = [&Character, Body]()
		{
			return Body->PrimaryComponentTick.GetPrerequisites().ContainsByPredicate([&Character](const FTickPrerequisite& P)
				{ return P.PrerequisiteTickFunction == &Character.GetMesh()->PrimaryComponentTick; });
		};
		ASSERT_THAT(IsFalse(WaitsForTheParent(), TEXT("the host graph alone reads no other mesh")));
		ASSERT_THAT(IsTrue(Component.LinkLayer(TEXT("L"), Layer), *DiagnosticsOf(Component)));
		ASSERT_THAT(IsTrue(WaitsForTheParent(), TEXT("the layer's copy_pose left the body ticking before its source")));
	}

	// An override meets its node's checks as the graph's own asset does (here an aim offset's additive blend space).
	TEST_METHOD(ALayersResourceOverrideMeetsItsNodesChecks)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		const FString Layer = WriteGraph(TEXT("layer_aim_override"), FString::Printf(TEXT(R"(<animantis version="2">
  <resources>
    <sequence id="Ads" path="%s/Rifle/MF_Rifle_Idle_ADS.MF_Rifle_Idle_ADS"/>
    <blendspace id="Aim" path="%s/Rifle/AIM/AO_Rifle.AO_Rifle"/>
  </resources>
  <graph output="A">
    <aim_offset id="A" asset="Aim" base="AdsP" x="0" y="0"/>
    <sequence id="AdsP" asset="Ads"/>
  </graph>
</animantis>
)"), Anims, Anims));
		const FString Host = WriteGraph(TEXT("layer_aim_override_host"), TEXT("<animantis version=\"2\">\n") + UnarmedResources() + TEXT(R"(  <graph output="L">
    <layer id="L" source="Base"/>
    <sequence id="Base" asset="Fall" play_rate="0"/>
  </graph>
</animantis>
)"));
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Host); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		UObject* WalkRun = LoadObject<UObject>(nullptr, *FString::Printf(TEXT("%s/Unarmed/BS_Idle_Walk_Run.BS_Idle_Walk_Run"), Anims));
		UObject* Aim = LoadObject<UObject>(nullptr, *FString::Printf(TEXT("%s/Rifle/AIM/AO_Rifle.AO_Rifle"), Anims));
		ASSERT_THAT(IsNotNull(WalkRun));
		ASSERT_THAT(IsNotNull(Aim));
		ASSERT_THAT(IsTrue(Component.LinkLayerWithResources(TEXT("L"), Layer, {{TEXT("Aim"), Aim}}), *DiagnosticsOf(Component)));
		// A blend space, so the kind matches; but not additive: the aim offset would add a full pose.
		ASSERT_THAT(IsFalse(Component.LinkLayerWithResources(TEXT("L"), Layer, {{TEXT("Aim"), WalkRun}}), TEXT("a non-additive aim offset override was linked")));
		const bool bNotAdditive = Component.GetLastDiagnostics().Items.ContainsByPredicate([](const FAniMantisDiagnostic& D)
			{ return D.Code == EAniMantisDiagnosticCode::NotAdditive; });
		ASSERT_THAT(IsTrue(bNotAdditive, *DiagnosticsOf(Component)));
	}

	// Linked layers: a layer runs another graph, reads the host's inputs by id, and swaps at runtime (LinkAnimClassLayers).
	TEST_METHOD(LayerResourcesReplaceTheGraphsOwn)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		// One layer graph for a kind of item; the item's own clip comes in at link time.
		const FString Layer = WriteGraph(TEXT("layer_resources"), TEXT("<animantis version=\"2\">\n") + UnarmedResources()
			+ TEXT("  <graph output=\"P\">\n    <sequence id=\"P\" asset=\"Idle\" play_rate=\"0\"/>\n  </graph>\n</animantis>\n"));
		const FString Host = WriteGraph(TEXT("layer_resources_host"), TEXT("<animantis version=\"2\">\n") + UnarmedResources() + TEXT(R"(  <graph output="L">
    <layer id="L" source="Base"/>
    <sequence id="Base" asset="Fall" play_rate="0"/>
  </graph>
</animantis>
)"));
		const FString LandOnly = WriteGraph(TEXT("layer_resources_land"), TEXT("<animantis version=\"2\">\n") + UnarmedResources()
			+ TEXT("  <graph output=\"P\">\n    <sequence id=\"P\" asset=\"Land\" play_rate=\"0\"/>\n  </graph>\n</animantis>\n"));
		ACharacter& Character = SpawnManny(Spawner);
		ACharacter& Reference = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		UAniMantisGraphComponent& ReferenceGraph = AddComponent(Reference);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Host); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		{ const bool bActivated = ReferenceGraph.UseGraphFile(*Reference.GetMesh(), LandOnly); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(ReferenceGraph))); }
		auto Hand = [](ACharacter& Who) { return Who.GetMesh()->GetSocketTransform(TEXT("hand_r"), RTS_Component).GetLocation(); };

		ASSERT_THAT(IsTrue(Component.LinkLayer(TEXT("L"), Layer), *DiagnosticsOf(Component)));
		Step(Character, 10);
		Step(Reference, 10);
		const double OwnClip = FVector::Dist(Hand(Character), Hand(Reference));

		UAnimSequence* Land = LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s/Unarmed/Jump/MM_Land.MM_Land"), AniMantisRuntimeTest::Anims));
		ASSERT_THAT(IsNotNull(Land));
		ASSERT_THAT(IsTrue(Component.LinkLayerWithResources(TEXT("L"), Layer, {{TEXT("Idle"), Land}}), *DiagnosticsOf(Component)));
		Step(Character, 10);
		const double Overridden = FVector::Dist(Hand(Character), Hand(Reference));
		AddInfo(FString::Printf(TEXT("hand_r against the Land reference: %.2f cm with the graph's clip, %.2f cm with Land linked in"), OwnClip, Overridden));
		ASSERT_THAT(IsTrue(OwnClip > 5.0, TEXT("the graph's own clip is not the reference pose")));
		ASSERT_THAT(IsTrue(Overridden < 0.5, TEXT("the linked-in clip replaces the graph's own")));

		// A resource the graph lacks, or the wrong kind of asset, fails the link and keeps the current one.
		UObject* WalkRun = LoadObject<UObject>(nullptr, *FString::Printf(TEXT("%s/Unarmed/BS_Idle_Walk_Run.BS_Idle_Walk_Run"), AniMantisRuntimeTest::Anims));
		ASSERT_THAT(IsFalse(Component.LinkLayerWithResources(TEXT("L"), Layer, {{TEXT("Nope"), Land}})));
		ASSERT_THAT(IsFalse(Component.LinkLayerWithResources(TEXT("L"), Layer, {{TEXT("Idle"), WalkRun}})));
		Step(Character, 3);
		ASSERT_THAT(IsTrue(FVector::Dist(Hand(Character), Hand(Reference)) < 0.5, TEXT("a failed link keeps the previous one")));

		// A reload keeps the linked-in clip; LinkLayer without resources goes back to the graph's own.
		ASSERT_THAT(IsTrue(Component.Reload(true)));
		Step(Character, 10);
		ASSERT_THAT(IsTrue(FVector::Dist(Hand(Character), Hand(Reference)) < 0.5, TEXT("a reload keeps the layer's resources")));
		ASSERT_THAT(IsTrue(Component.LinkLayer(TEXT("L"), Layer)));
		Step(Character, 10);
		ASSERT_THAT(IsTrue(FVector::Dist(Hand(Character), Hand(Reference)) > 5.0, TEXT("LinkLayer drops the resources")));
	}

	TEST_METHOD(LinkedLayersRunSwapAndKeepTheirChoice)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		const FString Inputs = TEXT("  <inputs>\n    <bool id=\"Go\" source=\"host\"/>\n    <float id=\"Grounded\" source=\"host\" default=\"1\"/>\n  </inputs>\n");
		// Layer A: a machine of its own on the host's Go input. Layer B: the input pose (the host's frozen Land pose).
		const FString LayerA = WriteGraph(TEXT("layer_a"), TEXT("<animantis version=\"2\">\n") + Inputs + UnarmedResources() + TEXT(R"(  <graph output="M">
    <state_machine id="M">
      <state id="Idle" pose="IdleP"/>
      <state id="Fall" pose="FallP"/>
      <transition from="Idle" to="Fall" when="Go"/>
    </state_machine>
    <sequence id="IdleP" asset="Idle"/>
    <sequence id="FallP" asset="Fall"/>
  </graph>
</animantis>
)"));
		const FString LayerB = WriteGraph(TEXT("layer_b"), TEXT("<animantis version=\"2\">\n  <graph output=\"In\">\n    <input_pose id=\"In\"/>\n  </graph>\n</animantis>\n"));
		// Layer C: a layer of its own around the input pose, with the foot IK rig (its UControlRig must survive GC).
		const FString LayerC = WriteGraph(TEXT("layer_c"), TEXT("<animantis version=\"2\">\n") + Inputs + UnarmedResources() + TEXT(R"(  <graph output="IK">
    <control_rig id="IK" asset="FootIK" source="Inner" vars="ShouldDoIKTrace=Grounded"/>
    <layer id="Inner" source="In"/>
    <input_pose id="In"/>
  </graph>
</animantis>
)"));
		const FString LayerMissing = WriteGraph(TEXT("layer_missing"), TEXT("<animantis version=\"2\">\n  <inputs>\n    <float id=\"Nope\" source=\"host\"/>\n  </inputs>\n  <graph output=\"In\">\n    <input_pose id=\"In\"/>\n  </graph>\n</animantis>\n"));
		const FString Host = WriteGraph(TEXT("layer_host"), TEXT("<animantis version=\"2\">\n") + Inputs + UnarmedResources().Replace(TEXT("  </resources>"),
			*FString::Printf(TEXT("    <layer_graph id=\"A\" path=\"%s\"/>\n  </resources>"), *LayerA)) + TEXT(R"(  <graph output="Out">
    <inertialize id="Out" source="L"/>
    <layer id="L" graph="A" source="Base" blend="0.2"/>
    <sequence id="Base" asset="Land" play_rate="0"/>
  </graph>
</animantis>
)"));
		ACharacter& Character = SpawnManny(Spawner);
		ACharacter& Reference = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		UAniMantisGraphComponent& ReferenceGraph = AddComponent(Reference);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Host); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		{ const bool bActivated = ReferenceGraph.UseGraphFile(*Reference.GetMesh(), WriteGraph(TEXT("layer_reference"), TEXT("<animantis version=\"2\">\n") + UnarmedResources()
			+ TEXT("  <graph output=\"Base\">\n    <sequence id=\"Base\" asset=\"Land\" play_rate=\"0\"/>\n  </graph>\n</animantis>\n"))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(ReferenceGraph))); }

		// The default graph runs, on the host's input.
		Step(Character, 3);
		ASSERT_THAT(AreEqual(LayerA, Component.GetLinkedLayer(TEXT("L"))));
		ASSERT_THAT(AreEqual(FName(TEXT("Idle")), Component.GetCurrentState(TEXT("L.M"))));
		Component.SetBoolInput(TEXT("Go"), true);
		Step(Character, 2);
		ASSERT_THAT(AreEqual(FName(TEXT("Fall")), Component.GetCurrentState(TEXT("L.M")), TEXT("the layer reads the host's Go")));

		// Swap at runtime: after the blend the pose is the host's input pose.
		ASSERT_THAT(IsTrue(Component.LinkLayer(TEXT("L"), LayerB), *DiagnosticsOf(Component)));
		Step(Character, 2);
		const double MidBlend = FVector::Dist(BoneLocation(Character, TEXT("hand_r")), BoneLocation(Reference, TEXT("hand_r")));
		Step(Character, 10);
		Step(Reference, 12);
		const double After = FVector::Dist(BoneLocation(Character, TEXT("hand_r")), BoneLocation(Reference, TEXT("hand_r")));
		AddInfo(FString::Printf(TEXT("hand_r from the input pose: %.2f cm mid-blend, %.3f cm after"), MidBlend, After));
		ASSERT_THAT(IsTrue(MidBlend > 1.0 && After < 0.01, TEXT("the swap blends into the input pose")));
		ASSERT_THAT(AreEqual(NAME_None, Component.GetCurrentState(TEXT("L.M")), TEXT("layer A's machine is gone")));

		// The choice survives a reload; ResetLayer brings the default back; an empty path links nothing.
		ASSERT_THAT(IsTrue(Component.Reload(), *DiagnosticsOf(Component)));
		Step(Character, 2);
		ASSERT_THAT(AreEqual(LayerB, Component.GetLinkedLayer(TEXT("L"))));
		ASSERT_THAT(IsTrue(Component.ResetLayer(TEXT("L"))));
		Step(Character, 2);
		ASSERT_THAT(AreEqual(LayerA, Component.GetLinkedLayer(TEXT("L"))));
		ASSERT_THAT(IsTrue(Component.LinkLayer(TEXT("L"), FString())));
		Step(Character, 2);
		ASSERT_THAT(IsTrue(Component.GetLinkedLayer(TEXT("L")).IsEmpty()));

		// Nested: a layer of a linked graph, and a Control Rig inside a layer kept through garbage collection.
		ASSERT_THAT(IsTrue(Component.LinkLayer(TEXT("L"), LayerC), *DiagnosticsOf(Component)));
		Step(Character, 2);
		ASSERT_THAT(IsTrue(Component.LinkLayer(TEXT("L.Inner"), LayerB), *DiagnosticsOf(Component)));
		Step(Character, 2);
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		Step(Character, 3);
		ASSERT_THAT(AreEqual(LayerB, Component.GetLinkedLayer(TEXT("L.Inner"))));
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		ASSERT_THAT(IsTrue(Snapshot && Snapshot->Layers.Num() == 2 && Snapshot->Layers[1].LayerId == TEXT("L.Inner")));

		// Errors: an input the host lacks, a layer that is not there, a graph that links itself.
		ASSERT_THAT(IsFalse(Component.LinkLayer(TEXT("L"), LayerMissing)));
		ASSERT_THAT(AreEqual(static_cast<int32>(EAniMantisDiagnosticCode::LayerInputNotInHost), static_cast<int32>(Component.GetLastDiagnostics().Items[0].Code)));
		ASSERT_THAT(IsFalse(Component.LinkLayer(TEXT("Nope"), LayerB)));
		ASSERT_THAT(AreEqual(static_cast<int32>(EAniMantisDiagnosticCode::LayerNotFound), static_cast<int32>(Component.GetLastDiagnostics().Items[0].Code)));
		ASSERT_THAT(IsFalse(Component.LinkLayer(TEXT("L"), Host)));
		ASSERT_THAT(AreEqual(static_cast<int32>(EAniMantisDiagnosticCode::LayerDepth), static_cast<int32>(Component.GetLastDiagnostics().Items.Last().Code)));
		ASSERT_THAT(AreEqual(LayerC, Component.GetLinkedLayer(TEXT("L")), TEXT("a failed link keeps the current graph")));

		// Relinking an outer layer forgets the choices made inside it; another graph starts from its own defaults.
		ASSERT_THAT(IsTrue(Component.LinkLayer(TEXT("L"), LayerC)));
		ASSERT_THAT(IsTrue(Component.GetLinkedLayer(TEXT("L.Inner")).IsEmpty(), TEXT("L.Inner's choice went with the old graph")));
		FString HostXml;
		FFileHelper::LoadFileToString(HostXml, *(FPaths::ProjectDir() / Host));
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("layer_host2"), HostXml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 2);
		ASSERT_THAT(AreEqual(LayerA, Component.GetLinkedLayer(TEXT("L")), TEXT("another graph links its default")));
	}

	// A graph asset without a source file compiles from its text: the path a cooked build takes.
	TEST_METHOD(TextOnlyGraphAssetsPickTheirReaderByHeader)
	{
		const FString Asset = TEXT("/Game/A/GA_X.GA_X");
		ASSERT_THAT(AreEqual(Asset + TEXT(".ng"), UAniMantisGraphAsset::TextSourcePath(Asset, TEXT("#! nodelang 0.5 animantis\nanimantis(version: 2)"))));
		ASSERT_THAT(AreEqual(Asset + TEXT(".ng"), UAniMantisGraphAsset::TextSourcePath(Asset, TEXT("\xFEFF  \n#! nodelang 0.5 animantis"))));
		ASSERT_THAT(AreEqual(Asset, UAniMantisGraphAsset::TextSourcePath(Asset, TEXT("<animantis version=\"2\">"))));
		ASSERT_THAT(AreEqual(Asset, UAniMantisGraphAsset::TextSourcePath(Asset, TEXT(""))));
	}

	TEST_METHOD(GraphAssetRunsFromItsTextAsInACookedBuild)
	{
		ANIMANTIS_NEEDS_TEMPLATE_PORT();
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		UPackage* Package = CreatePackage(TEXT("/Game/AniMantisTests/GA_TextOnly"));
		UAniMantisGraphAsset* Asset = NewObject<UAniMantisGraphAsset>(Package, TEXT("GA_TextOnly"), RF_Public | RF_Transient);
		Asset->Source = UnarmedGraph();
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Asset->GetPathName()); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 2);
		ASSERT_THAT(IsTrue(Component.IsDrivingMesh(), TEXT("the asset's graph drives the mesh")));
		ASSERT_THAT(IsFalse(Component.UseGraphFile(*Character.GetMesh(), TEXT("/Game/AniMantisTests/GA_Missing.GA_Missing"))));
		ASSERT_THAT(AreEqual(static_cast<int32>(EAniMantisDiagnosticCode::GraphAssetNotFound), static_cast<int32>(Component.GetLastDiagnostics().Items[0].Code)));
	}

	// The matcher's folded data (UAniMantisFoldedData) must use the engine's property indices: GET_ANIM_NODE_DATA caches
	// them per call site for the whole process, shared with real AnimBlueprints. Non-editor builds use a compiled-in
	// table; this checks it against the engine's own computation (prints the rows to paste on a mismatch).
	TEST_METHOD(FoldedLayoutMatchesTheEditor)
	{
#if WITH_EDITORONLY_DATA
		const UScriptStruct* Struct = FindObject<UScriptStruct>(nullptr, TEXT("/Script/PoseSearch.AnimNode_MotionMatching"));
		ASSERT_THAT(IsTrue(Struct != nullptr, TEXT("the matcher struct")));
		const TArray<FName> Names = {TEXT("BlendParameters"), TEXT("BlendParametersDeltaThreshold"), TEXT("GroupName"), TEXT("GroupRole"),
			TEXT("bOverridePositionWhenJoiningSyncGroupAsLeader"), TEXT("BlendspaceUpdateMode"), TEXT("Method"), TEXT("bIgnoreForRelevancyTest"),
			TEXT("OnMotionMatchingStateUpdated")};
		TArray<int32> Editor;
		int32 EditorCount = 0;
		ASSERT_THAT(IsTrue(UAniMantisFoldedData::EngineLayout(*Struct, Names, Editor, EditorCount), TEXT("the editor layout")));
		FString Rows;
		for (int32 Index = 0; Index < Names.Num(); ++Index)
		{
			Rows += FString::Printf(TEXT("{TEXT(\"%s\"), %d}, "), *Names[Index].ToString(), Editor[Index]);
		}
		AddInfo(FString::Printf(TEXT("editor layout of AnimNode_MotionMatching, count %d: %s"), EditorCount, *Rows));
		TArray<int32> Table;
		int32 TableCount = 0;
		const bool bTable = UAniMantisFoldedData::TableLayout(*Struct, Names, Table, TableCount);
		ASSERT_THAT(IsTrue(bTable && Table == Editor && TableCount == EditorCount,
			*FString::Printf(TEXT("compiled-in table must equal the editor layout: count %d, %s"), EditorCount, *Rows)));
		// What a game build checks before it uses the table: the struct's non-editor fields as recorded with the rows.
		const uint32 Fingerprint = UAniMantisFoldedData::NonEditorFingerprint(*Struct);
		uint32 Recorded = 0;
		int32 Patch = INDEX_NONE;
		ASSERT_THAT(IsTrue(UAniMantisFoldedData::RecordedFingerprint(*Struct, Recorded, Patch)));
		AddInfo(FString::Printf(TEXT("non-editor fingerprint of AnimNode_MotionMatching on %d.%d.%d: 0x%08xu (recorded 0x%08xu on patch %d)"),
			ENGINE_MAJOR_VERSION, ENGINE_MINOR_VERSION, ENGINE_PATCH_VERSION, Fingerprint, Recorded, Patch));
		ASSERT_THAT(IsTrue(Recorded != 0u && Recorded == Fingerprint, TEXT("the recorded fingerprint matches this engine's struct (record the one printed above)")));
		ASSERT_THAT(AreEqual(ENGINE_PATCH_VERSION, Patch, TEXT("the table was checked on this engine patch")));
		// AniMantis supplies every FoldProperty of the struct (the table's rows are the whole set).
		TArray<FName> Folded = UAniMantisFoldedData::FoldPropertyNames(*Struct);
		AddInfo(FString::Printf(TEXT("FoldProperty of AnimNode_MotionMatching: %s"), *FString::JoinBy(Folded, TEXT(", "), [](const FName N) { return N.ToString(); })));
		for (const FName Name : Folded)
		{
			ASSERT_THAT(IsTrue(Names.Contains(Name), *FString::Printf(TEXT("AniMantis supplies FoldProperty %s"), *Name.ToString())));
		}
		ASSERT_THAT(AreEqual(Names.Num(), Folded.Num(), TEXT("no supplied name is outside the FoldProperty set")));
		// The cook captures the same layout the editor computes.
		FAniMantisFoldedLayoutRecord Record;
		ASSERT_THAT(IsTrue(UAniMantisFoldedData::CaptureLayout(*Struct, Record)));
		ASSERT_THAT(AreEqual(EditorCount, Record.Count));
		for (int32 Index = 0; Index < Names.Num(); ++Index)
		{
			const int32 At = Record.Names.IndexOfByKey(Names[Index]);
			ASSERT_THAT(IsTrue(At != INDEX_NONE && Record.Indices[At] == Editor[Index], *Names[Index].ToString()));
		}
#else
		AddInfo(TEXT("skipped: the editor layout is computed from editor-only properties"));
#endif
	}

	TEST_METHOD(MotionMatchingPicksIdleOrJogFromTheTrajectory)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
#if WITH_EDITOR
		USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SK_Mannequin.SK_Mannequin"));
		FString Why;
		const TArray<UAnimationAsset*> Clips = AniMantisPoseSearch::ResolveClips({FString::Printf(TEXT("%s/Unarmed/MM_Idle.MM_Idle"), Anims),
			FString::Printf(TEXT("%s/Unarmed/Jog/MF_Unarmed_Jog_*"), Anims)}, Why);
		ASSERT_THAT(IsTrue(Skeleton && Clips.Num() >= 5, Why));
		// Unsaved packages, not the transient one: the pose search DDC key skips transient objects (ensure).
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits);
		UPackage* SchemaPackage = CreatePackage(*FString::Printf(TEXT("/Game/AniMantisTests/PSS_Test_%s"), *Suffix));
		UPackage* DatabasePackage = CreatePackage(*FString::Printf(TEXT("/Game/AniMantisTests/PSD_Test_%s"), *Suffix));
		UPoseSearchDatabase* Database = AniMantisPoseSearch::MakeDatabase(SchemaPackage, TEXT("PSS_Test"), DatabasePackage, TEXT("PSD_Test"),
			*Skeleton, Clips, RF_Public, Why);
		ASSERT_THAT(IsNotNull(Database, Why));
		ASSERT_THAT(IsTrue(AniMantisPoseSearch::BuildIndexNow(*Database), TEXT("the pose search index builds")));

		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Xml = FString::Printf(TEXT(R"(<animantis version="2">
  <resources>
    <pose_database id="Loco" path="%s"/>
  </resources>
  <graph output="MM">
    <motion_matching id="MM" database="Loco" blend="0.15"/>
  </graph>
</animantis>
)"), *Database->GetPathName());
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("motion_matching"), Xml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		FString Trace;
		auto FootTravel = [&Character, &Component, &Trace]()
		{
			double Travel = 0.0;
			FVector Last = BoneLocation(Character, TEXT("ball_l"));
			for (int32 Frame = 0; Frame < 15; ++Frame)
			{
				Step(Character, 1);
				Trace += Component.GetMatchedAsset(TEXT("MM")).ToString() + TEXT(" ");
				const FVector Now = BoneLocation(Character, TEXT("ball_l"));
				Travel += FVector::Dist(Last, Now);
				Last = Now;
			}
			return Travel;
		};
		Step(Character, 20);
		const double Still = FootTravel();
		const FName StillAsset = Component.GetMatchedAsset(TEXT("MM"));
		UCharacterMovementComponent* Movement = Character.GetCharacterMovement();
		Movement->SetMovementMode(MOVE_Walking);
		Movement->Velocity = FVector(400.0, 0.0, 0.0);
		Step(Character, 20);
		const double Moving = FootTravel();
		const FName MovingAsset = Component.GetMatchedAsset(TEXT("MM"));
		AddInfo(FString::Printf(TEXT("left foot travel over 15 frames: %.1f cm standing (%s), %.1f cm moving at 400 cm/s (%s); %d clips"),
			Still, *StillAsset.ToString(), Moving, *MovingAsset.ToString(), Clips.Num()));
		AddInfo(TEXT("matched per frame: ") + Trace);
		ASSERT_THAT(IsTrue(StillAsset.ToString().Contains(TEXT("Idle")) && MovingAsset.ToString().Contains(TEXT("Jog")), TEXT("idle when still, a jog when moving")));
		ASSERT_THAT(IsTrue(Moving > Still * 3.0 && Moving > 20.0, TEXT("a moving trajectory selects a locomotion clip")));
		// The search itself is published for AniMantis.State: the database and a finite cost.
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		ASSERT_THAT(IsTrue(Snapshot && Snapshot->Matches.Num() == 1));
		const FAniMantisRuntimeMatch& Match = Snapshot->Matches[0];
		AddInfo(FString::Printf(TEXT("last search: %s, cost %.3f, %s, play rate %.2f"), *Match.DatabaseName.ToString(), Match.Cost,
			Match.bContinuing ? TEXT("continuing") : TEXT("new pose"), Match.PlayRate));
		ASSERT_THAT(IsTrue(Match.DatabaseName == Database->GetFName() && Match.Cost >= 0.f && FMath::IsFinite(Match.Cost), TEXT("the search cost is published")));
#else
		AddInfo(TEXT("skipped: pose search databases are built in the editor"));
#endif
	}

	/** Stride warping shortens the jog's steps at a lower speed; orientation warping turns the hips towards the angle. */
	TEST_METHOD(StrideAndOrientationWarpingAdjustAJog)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Xml = FString::Printf(TEXT(R"(<animantis version="2">
  <inputs>
    <float id="Scale" source="host" default="1"/>
    <float id="Angle" source="host"/>
  </inputs>
  <resources>
    <sequence id="Jog" path="%s/Unarmed/Jog/MF_Unarmed_Jog_Fwd.MF_Unarmed_Jog_Fwd"/>
  </resources>
  <graph output="Legs">
    <leg_ik id="Legs" source="Orient"/>
    <orientation_warp id="Orient" source="Stride" angle="Angle"/>
    <stride_warp id="Stride" source="JogP" scale="Scale"/>
    <sequence id="JogP" asset="Jog"/>
  </graph>
</animantis>
)"), Anims);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("warping"), Xml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		auto Spread = [&Character]()
		{
			// Largest forward distance between the feet over a cycle: the stride length.
			double Widest = 0.0;
			for (int32 Frame = 0; Frame < 30; ++Frame)
			{
				Step(Character, 1);
				Widest = FMath::Max(Widest, FMath::Abs(BoneLocation(Character, TEXT("foot_l")).Y - BoneLocation(Character, TEXT("foot_r")).Y));
			}
			return Widest;
		};
		Step(Character, 10);
		const double Full = Spread();
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Scale"), 0.5f)));
		const double Short = Spread();
		AddInfo(FString::Printf(TEXT("stride: feet %.1f cm apart at scale 1, %.1f cm at scale 0.5"), Full, Short));
		ASSERT_THAT(IsTrue(Short < Full * 0.85, TEXT("a smaller stride scale shortens the stride")));
		// The hips and legs turn towards the locomotion angle while the spine counter-rotates the upper body back.
		const int32 Spine = Character.GetMesh()->GetBoneIndex(TEXT("pelvis"));
		const FQuat Straight = Character.GetMesh()->GetBoneTransform(Spine, FTransform::Identity).GetRotation();
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Angle"), 45.f)));
		Step(Character, 30);
		const float Turned = FMath::RadiansToDegrees(Straight.AngularDistance(Character.GetMesh()->GetBoneTransform(Spine, FTransform::Identity).GetRotation()));
		AddInfo(FString::Printf(TEXT("orientation: pelvis turned %.1f degrees for a 45 degree angle"), Turned));
		ASSERT_THAT(IsTrue(Turned > 15.f, TEXT("orientation warping turns the hips")));
	}

	TEST_METHOD(InertializingTransitionSwitchesAtOnce)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		for (const TCHAR* Kind : {TEXT("dead"), TEXT("freeze")})
		{
			const FString Path = WriteGraph(FString::Printf(TEXT("inertial_%s"), Kind), MachineGraph(TEXT("    <bool id=\"Go\" source=\"host\"/>"),
				FString::Printf(TEXT("    <inertialize id=\"I\" source=\"M\" kind=\"%s\"/>\n    <state_machine id=\"M\">\n      <state id=\"Idle\" pose=\"IdleP\"/>\n      <state id=\"Fall\" pose=\"FallP\"/>\n      <transition from=\"Idle\" to=\"Fall\" when=\"Go\" blend=\"0.3\" mode=\"inertialize\"/>\n    </state_machine>"), Kind),
				TEXT("    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <sequence id=\"FallP\" asset=\"Fall\"/>"), TEXT("I")));
			{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
			Step(Character, 2);
			ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Go"), true)));
			Step(Character, 1);
			const FAniMantisRuntimeMachine& Machine = Component.GetPublishedSnapshot()->Machines[0];
			ASSERT_THAT(AreEqual(FName(TEXT("Fall")), Machine.State));
			ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Machine.StateWeight, 1.f), TEXT("the inertializer hides the pop; the machine switches at once")));
			ASSERT_THAT(IsTrue(Component.DeactivateGraph()));
		}
	}

	// A machine under a cache asks the inertialize above in the root's cache pass, after the node's Update; the
	// request was dropped (the pose popped to Fall). Same pose a frame after the switch as without the cache.
	TEST_METHOD(InertializingTransitionUnderACacheBlends)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		auto Hand = [](ACharacter& Who) { return Who.GetMesh()->GetSocketTransform(TEXT("hand_r"), RTS_Component).GetLocation(); };
		for (const TCHAR* Kind : {TEXT("dead"), TEXT("freeze")})
		{
			const FString Machine = TEXT("    <state_machine id=\"M\">\n      <state id=\"Idle\" pose=\"IdleP\"/>\n      <state id=\"Fall\" pose=\"FallP\"/>\n      <transition from=\"Idle\" to=\"Fall\" when=\"Go\" blend=\"0.3\" mode=\"inertialize\"/>\n    </state_machine>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <sequence id=\"FallP\" asset=\"Fall\"/>");
			ACharacter& Plain = SpawnManny(Spawner);
			ACharacter& Cached = SpawnManny(Spawner);
			UAniMantisGraphComponent& PlainGraph = AddComponent(Plain);
			UAniMantisGraphComponent& CachedGraph = AddComponent(Cached);
			const FString PlainPath = WriteGraph(FString::Printf(TEXT("inertial_plain_%s"), Kind), MachineGraph(TEXT("    <bool id=\"Go\" source=\"host\"/>"),
				FString::Printf(TEXT("    <inertialize id=\"I\" source=\"M\" kind=\"%s\"/>\n"), Kind) + Machine, TEXT(""), TEXT("I")));
			const FString CachedPath = WriteGraph(FString::Printf(TEXT("inertial_cached_%s"), Kind), MachineGraph(TEXT("    <bool id=\"Go\" source=\"host\"/>"),
				FString::Printf(TEXT("    <inertialize id=\"I\" source=\"C\" kind=\"%s\"/>\n    <cache id=\"C\" source=\"M\"/>\n"), Kind) + Machine, TEXT(""), TEXT("I")));
			{ const bool bOk = PlainGraph.UseGraphFile(*Plain.GetMesh(), PlainPath); ASSERT_THAT(IsTrue(bOk, *DiagnosticsOf(PlainGraph))); }
			{ const bool bOk = CachedGraph.UseGraphFile(*Cached.GetMesh(), CachedPath); ASSERT_THAT(IsTrue(bOk, *DiagnosticsOf(CachedGraph))); }
			Step(Plain, 5);
			Step(Cached, 5);
			const FVector Before = Hand(Plain);
			ASSERT_THAT(IsTrue(PlainGraph.SetBoolInput(TEXT("Go"), true) && CachedGraph.SetBoolInput(TEXT("Go"), true)));
			Step(Plain, 2);
			Step(Cached, 2);
			const double Apart = FVector::Dist(Hand(Plain), Hand(Cached));
			AddInfo(FString::Printf(TEXT("%s: hand_r moved %.2f cm without the cache; with it %.2f cm apart from that"), Kind, FVector::Dist(Before, Hand(Plain)), Apart));
			ASSERT_THAT(IsTrue(Apart < 0.5, FString::Printf(TEXT("%s: under a cache the transition popped (%.2f cm off the blended pose)"), Kind, Apart)));
		}
	}

	// A machine back after an update without it starts from its entry state, as the stock machine
	// (bReinitializeOnBecomingRelevant); under a cache the outer state's entry did not reach it, and it kept its state.
	// What else sits under a cache keeps going, as under an AnimBlueprint's cached pose.
	TEST_METHOD(AMachineUnderACacheStartsOverWhenItsStateIsEnteredAgain)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Path = WriteGraph(TEXT("machine_cache_reentry"), MachineGraph(TEXT("    <bool id=\"Go\" source=\"host\"/>\n    <bool id=\"Deep\" source=\"host\"/>"),
			TEXT("    <state_machine id=\"M\">\n      <state id=\"A\" pose=\"C\"/>\n      <state id=\"B\" pose=\"IdleP\"/>\n      <transition from=\"A\" to=\"B\" when=\"Go\" blend=\"0\"/>\n      <transition from=\"B\" to=\"A\" when=\"not Go\" blend=\"0\"/>\n    </state_machine>\n")
			TEXT("    <cache id=\"C\" source=\"Inner\"/>\n")
			TEXT("    <state_machine id=\"Inner\">\n      <state id=\"X\" pose=\"FallP\"/>\n      <state id=\"Y\" pose=\"LandP\"/>\n      <transition from=\"X\" to=\"Y\" when=\"Deep\" blend=\"0\"/>\n    </state_machine>"),
			TEXT("    <sequence id=\"FallP\" asset=\"Fall\"/>\n    <sequence id=\"LandP\" asset=\"Land\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")));
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 3);
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Deep"), true)));
		Step(Character, 3);
		ASSERT_THAT(AreEqual(FName(TEXT("Y")), Component.GetCurrentState(TEXT("Inner"))));
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Deep"), false) && Component.SetBoolInput(TEXT("Go"), true)));
		Step(Character, 3);
		ASSERT_THAT(AreEqual(FName(TEXT("B")), Component.GetCurrentState(TEXT("M"))));
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Go"), false)));
		Step(Character, 2);
		ASSERT_THAT(AreEqual(FName(TEXT("A")), Component.GetCurrentState(TEXT("M"))));
		const FName Back = Component.GetCurrentState(TEXT("Inner"));
		AddInfo(FString::Printf(TEXT("the inner machine under the cache is in %s when A is entered again"), *Back.ToString()));
		ASSERT_THAT(AreEqual(FName(TEXT("X")), Back, TEXT("the machine under the cache kept its old state")));
	}

	// Skeletal controls in a row share component space (AniMantis.FuseControls); the pose is the one the wrapped
	// chain makes (modify_bone, copy_bone, two_bone_ik: every bone of the mesh compared).
	TEST_METHOD(ChainedControlsInComponentSpaceMakeTheSamePose)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		const FString Path = WriteGraph(TEXT("fused_controls"), MachineGraph(TEXT(""),
			TEXT("    <modify_bone id=\"A\" source=\"B\" bone=\"spine_03\" rotation=\"0 10 5\"/>\n")
			TEXT("    <copy_bone id=\"B\" source=\"C\" from=\"hand_r\" bone=\"ik_hand_gun\"/>\n")
			TEXT("    <two_bone_ik id=\"C\" source=\"D\" bone=\"hand_l\" effector=\"20 30 120\" effector_space=\"component\"/>\n")
			TEXT("    <modify_bone id=\"D\" source=\"IdleP\" bone=\"upperarm_r\" rotation=\"20 0 0\" space=\"world\"/>"),
			TEXT("    <sequence id=\"IdleP\" asset=\"Idle\"/>"), TEXT("A")));
		IConsoleVariable* Fuse = IConsoleManager::Get().FindConsoleVariable(TEXT("AniMantis.FuseControls"));
		ASSERT_THAT(IsTrue(Fuse != nullptr));
		const int32 Was = Fuse->GetInt();
		ON_SCOPE_EXIT { Fuse->Set(Was, ECVF_SetByCode); };
		ACharacter& Apart = SpawnManny(Spawner);
		ACharacter& Fused = SpawnManny(Spawner);
		Fuse->Set(0, ECVF_SetByCode);
		{ const bool bOk = AddComponent(Apart).UseGraphFile(*Apart.GetMesh(), Path); ASSERT_THAT(IsTrue(bOk)); }
		Fuse->Set(1, ECVF_SetByCode);
		{ const bool bOk = AddComponent(Fused).UseGraphFile(*Fused.GetMesh(), Path); ASSERT_THAT(IsTrue(bOk)); }
		Step(Apart, 5);
		Step(Fused, 5);
		double Worst = 0.0;
		FName WorstBone;
		const int32 Count = Apart.GetMesh()->GetNumBones();
		for (int32 Bone = 0; Bone < Count; ++Bone)
		{
			const double Off = FVector::Dist(Apart.GetMesh()->GetBoneTransform(Bone, FTransform::Identity).GetLocation(), Fused.GetMesh()->GetBoneTransform(Bone, FTransform::Identity).GetLocation());
			if (Off > Worst)
			{
				Worst = Off;
				WorstBone = Apart.GetMesh()->GetBoneName(Bone);
			}
		}
		const double Moved = FVector::Dist(Apart.GetMesh()->GetBoneTransform(Apart.GetMesh()->GetBoneIndex(TEXT("hand_l")), FTransform::Identity).GetLocation(), FVector::ZeroVector);
		AddInfo(FString::Printf(TEXT("%d bones, worst %.4f cm (%s) between wrapped and chained controls; hand_l %.1f cm from the origin"), Count, Worst, *WorstBone.ToString(), Moved));
		ASSERT_THAT(IsTrue(Worst < 0.01, FString::Printf(TEXT("%s is %.4f cm off"), *WorstBone.ToString(), Worst)));
	}

	TEST_METHOD(ResolverRejectsBadSlotsBonesAndAimOffsets)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		struct FCase { const TCHAR* Name; FString Nodes; EAniMantisDiagnosticCode Code; };
		const FCase Cases[] = {
			{TEXT("bad_slot"), TEXT("    <slot id=\"M\" name=\"NoSuchSlot\" source=\"IdleP\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>"), EAniMantisDiagnosticCode::SlotNotInSkeleton},
			{TEXT("bad_bone"), TEXT("    <layered id=\"M\" base=\"IdleP\" layer=\"FallP\" bone=\"no_such_bone\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <sequence id=\"FallP\" asset=\"Fall\"/>"), EAniMantisDiagnosticCode::BoneNotFound},
			{TEXT("bad_aim"), TEXT("    <aim_offset id=\"M\" asset=\"WalkRun\" base=\"IdleP\" x=\"0\" y=\"0\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>"), EAniMantisDiagnosticCode::NotAdditive},
			{TEXT("bad_copy"), TEXT("    <copy_pose id=\"M\" component=\"NoSuchMesh\"/>"), EAniMantisDiagnosticCode::ComponentNotFound},
			// The clip graph's warp bones are checked like orientation_warp's.
			{TEXT("bad_clip_warp"), TEXT("    <blend_stack id=\"M\" clip_warp=\"Enable_Warping\" clip_warp_feet=\"ik_foot_l no_such_foot\"/>"), EAniMantisDiagnosticCode::BoneNotFound},
		};
		for (const FCase& Case : Cases)
		{
			ASSERT_THAT(IsFalse(Component.UseGraphFile(*Character.GetMesh(), WriteGraph(Case.Name, MachineGraph(TEXT(""), Case.Nodes, TEXT(""))))));
			ASSERT_THAT(IsTrue(Component.GetLastDiagnostics().Items.ContainsByPredicate([&Case](const FAniMantisDiagnostic& Item) { return Item.Code == Case.Code; }),
				*FString::Printf(TEXT("%s: %s"), Case.Name, *DiagnosticsOf(Component))));
			ASSERT_THAT(IsFalse(Component.IsGraphActive()));
		}
		// retarget: a <retargeter> that is a sequence is the wrong class. The source-component checks need a real
		// retargeter; the host project's two-mesh spec covers them.
		const FString Graph = FString::Printf(TEXT("<animantis version=\"2\">\n  <inputs/>\n  <resources>\n    <retargeter id=\"Rtg\" path=\"%s\"/>\n  </resources>\n  <graph output=\"M\">\n    <retarget id=\"M\" retargeter=\"Rtg\"/>\n  </graph>\n</animantis>\n"),
			TEXT("/Game/Characters/Mannequins/Anims/Unarmed/MM_Idle.MM_Idle"));
		ASSERT_THAT(IsFalse(Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("bad_retargeter"), Graph))));
		ASSERT_THAT(IsTrue(Component.GetLastDiagnostics().Items.ContainsByPredicate([](const FAniMantisDiagnostic& Item) { return Item.Code == EAniMantisDiagnosticCode::ResourceWrongClass; }),
			*DiagnosticsOf(Component)));
		ASSERT_THAT(IsFalse(Component.IsGraphActive()));
	}

	TEST_METHOD(OwnerMembersBindPropertiesAndFunctions)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Bad = WriteGraph(TEXT("owner_bad"), MachineGraph(TEXT("    <float id=\"X\" source=\"owner.NoSuchMember\"/>"), TEXT(""),
			TEXT("    <blend2 id=\"M\" a=\"IdleP\" b=\"FallP\" alpha=\"X\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <sequence id=\"FallP\" asset=\"Fall\"/>")));
		ASSERT_THAT(IsFalse(Component.UseGraphFile(*Character.GetMesh(), Bad)));
		ASSERT_THAT(AreEqual(static_cast<int32>(EAniMantisDiagnosticCode::OwnerMemberNotFound), static_cast<int32>(Component.GetLastDiagnostics().Items[0].Code)));
		Character.JumpMaxCount = 3;
		Component.bPublishSnapshot = true;
		const FString Good = WriteGraph(TEXT("owner_good"), MachineGraph(
			TEXT("    <float id=\"Jumps\" source=\"owner.JumpMaxCount\"/>\n    <bool id=\"CanJump\" source=\"owner.CanJump\"/>\n    <float id=\"Walk\" source=\"owner.CharacterMovement.MaxWalkSpeed\"/>"), TEXT(""),
			TEXT("    <blend2 id=\"M\" a=\"IdleP\" b=\"FallP\" alpha=\"CanJump\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\" play_rate=\"Jumps\"/>\n    <sequence id=\"FallP\" asset=\"Fall\"/>")));
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Good); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 2);
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		ASSERT_THAT(IsTrue(Snapshot && Snapshot->bFull && Snapshot->Inputs.Num() == 3));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Snapshot->Inputs[2].Value, Character.GetCharacterMovement()->MaxWalkSpeed), TEXT("a property path through the movement component")));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Snapshot->Inputs[0].Value, 3.f)));
		ASSERT_THAT(IsTrue(Snapshot->Inputs[1].Value == 0.f || Snapshot->Inputs[1].Value == 1.f));
	}

	TEST_METHOD(HandlesSetHostInputsWithoutLookup)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.bPublishSnapshot = true;
		const FString Path = WriteGraph(TEXT("handles"), MachineGraph(TEXT("    <float id=\"Speed\" source=\"pawn.ground_speed\"/>\n    <float id=\"A\" source=\"host\" default=\"0.25\"/>"), TEXT(""),
			TEXT("    <blend2 id=\"M\" a=\"IdleP\" b=\"FallP\" alpha=\"A\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <sequence id=\"FallP\" asset=\"Fall\"/>")));
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		const int32 Handle = Component.FindHostInput(TEXT("A"));
		ASSERT_THAT(AreEqual(0, Handle));
		ASSERT_THAT(AreEqual(INDEX_NONE, Component.FindHostInput(TEXT("Speed"))));
		ASSERT_THAT(IsTrue(Component.SetInputByHandle(Handle, 0.75f)));
		ASSERT_THAT(IsFalse(Component.SetInputByHandle(7, 1.f)));
		Step(Character, 1);
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Component.GetPublishedSnapshot()->Inputs[1].Value, 0.75f)));
	}

	TEST_METHOD(CompiledDefinitionsAreSharedUntilTheFileChanges)
	{
		const FString Xml = TEXT("<animantis version=\"1\">\n  <resources>\n    <sequence id=\"I\" path=\"/Game/X.X\"/>\n  </resources>\n  <graph output=\"P\">\n    <sequence id=\"P\" asset=\"I\"/>\n  </graph>\n</animantis>\n");
		const FString Path = WriteGraph(TEXT("cache"), Xml);
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr A = AniMantisCompiler::CompileFileCached(Path, Out);
		const FAniMantisDefinitionPtr B = AniMantisCompiler::CompileFileCached(Path, Out);
		ASSERT_THAT(IsTrue(A.IsValid() && A == B));
		const FAniMantisDefinitionPtr Forced = AniMantisCompiler::CompileFileCached(Path, Out, true);
		ASSERT_THAT(IsTrue(Forced.IsValid() && Forced != A));
		WriteGraph(TEXT("cache"), Xml + TEXT("<!-- changed -->\n"));
		const FAniMantisDefinitionPtr C = AniMantisCompiler::CompileFileCached(Path, Out);
		ASSERT_THAT(IsTrue(C.IsValid() && C != Forced, TEXT("a changed size invalidates the entry")));
	}

	/** The port and the template AnimBlueprint, standing still for one second, give the same pose. */
	TEST_METHOD(UnarmedPortMatchesTheAnimBlueprintAtIdle)
	{
		ANIMANTIS_NEEDS_TEMPLATE_PORT();
		ANIMANTIS_NEEDS_MANNEQUIN();
		UClass* Unarmed = LoadClass<UAnimInstance>(nullptr, UnarmedBlueprint);
		if (!Unarmed)
		{
			AddInfo(TEXT("skipped: no ABP_Unarmed"));
			return;
		}
		ACharacter& Blueprint = SpawnManny(Spawner, Unarmed);
		ACharacter& Port = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Port);
		{ const bool bActivated = Component.UseGraphFile(*Port.GetMesh(), WriteGraph(TEXT("parity"), UnarmedGraph())); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Blueprint, 30);
		Step(Port, 30);
		double Worst = 0.0;
		FString WorstBone;
		for (const TCHAR* Bone : {TEXT("pelvis"), TEXT("spine_03"), TEXT("head"), TEXT("hand_l"), TEXT("hand_r"), TEXT("foot_l"), TEXT("foot_r"), TEXT("ball_r")})
		{
			const double Distance = FVector::Dist(BoneLocation(Blueprint, Bone), BoneLocation(Port, Bone));
			if (Distance > Worst)
			{
				Worst = Distance;
				WorstBone = Bone;
			}
		}
		ACharacter& Reference = SpawnManny(Spawner);
		Reference.GetMesh()->RefreshBoneTransforms();
		const double OffReference = FVector::Dist(BoneLocation(Reference, TEXT("hand_r")), BoneLocation(Port, TEXT("hand_r")));
		AddInfo(FString::Printf(TEXT("idle parity: worst bone '%s' off by %.4f cm; the hand is %.2f cm off the reference pose"), *WorstBone, Worst, OffReference));
		ASSERT_THAT(IsTrue(OffReference > 1.0, TEXT("both poses are animated, not the reference pose")));
		ASSERT_THAT(IsTrue(Worst < 1.0, FString::Printf(TEXT("%s off by %.3f cm"), *WorstBone, Worst)));
	}

	TEST_METHOD(AdoptionMovesMatchingMeshesAndReleasesThem)
	{
		ANIMANTIS_NEEDS_TEMPLATE_PORT();
		ANIMANTIS_NEEDS_MANNEQUIN();
		UClass* Unarmed = LoadClass<UAnimInstance>(nullptr, UnarmedBlueprint);
		if (!Unarmed)
		{
			AddInfo(TEXT("skipped: no ABP_Unarmed"));
			return;
		}
		UAniMantisSettings* Settings = GetMutableDefault<UAniMantisSettings>();
		const TArray<FAniMantisAdoptionRule> Saved = Settings->Adoptions;
		FAniMantisAdoptionRule Rule;
		Rule.AnimClass = Unarmed;
		Rule.Graph = WriteGraph(TEXT("adopt"), UnarmedGraph());
		Settings->Adoptions = {Rule};
		ACharacter& Character = SpawnManny(Spawner, Unarmed);
		UAniMantisAdoptionSubsystem* Subsystem = Spawner.GetWorld().GetSubsystem<UAniMantisAdoptionSubsystem>();
		const int32 Adopted = Subsystem ? Subsystem->AdoptActor(Character) : 0;
		const bool bLive = Character.GetMesh()->GetAnimInstance() && Character.GetMesh()->GetAnimInstance()->IsA<UAniMantisAnimInstance>();
		const int32 Released = Subsystem ? Subsystem->ReleaseAll() : 0;
		Settings->Adoptions = Saved;
		ASSERT_THAT(IsNotNull(Subsystem));
		ASSERT_THAT(AreEqual(1, Adopted));
		ASSERT_THAT(IsTrue(bLive));
		ASSERT_THAT(AreEqual(1, Released));
		ASSERT_THAT(IsTrue(Character.GetMesh()->GetAnimClass() == Unarmed));
	}

	/** An actor a Level Sequence spawned (tag SequencerActor) stays on its AnimBlueprint unless the settings opt in. */
	TEST_METHOD(AdoptionLeavesSequencerSpawnablesAlone)
	{
		ANIMANTIS_NEEDS_TEMPLATE_PORT();
		ANIMANTIS_NEEDS_MANNEQUIN();
		UClass* Unarmed = LoadClass<UAnimInstance>(nullptr, UnarmedBlueprint);
		if (!Unarmed)
		{
			AddInfo(TEXT("skipped: no ABP_Unarmed"));
			return;
		}
		UAniMantisSettings* Settings = GetMutableDefault<UAniMantisSettings>();
		const TArray<FAniMantisAdoptionRule> Saved = Settings->Adoptions;
		const bool bSavedSpawnables = Settings->bAdoptSequencerSpawnables;
		FAniMantisAdoptionRule Rule;
		Rule.AnimClass = Unarmed;
		Rule.Graph = WriteGraph(TEXT("adopt_spawnable"), UnarmedGraph());
		Settings->Adoptions = {Rule};
		Settings->bAdoptSequencerSpawnables = false;
		ACharacter& Character = SpawnManny(Spawner, Unarmed);
		Character.Tags.Add(TEXT("SequencerActor"));
		UAniMantisAdoptionSubsystem* Subsystem = Spawner.GetWorld().GetSubsystem<UAniMantisAdoptionSubsystem>();
		const int32 Skipped = Subsystem ? Subsystem->AdoptActor(Character) : -1;
		const bool bStillAbp = Character.GetMesh()->GetAnimClass() == Unarmed;
		Settings->bAdoptSequencerSpawnables = true;
		const int32 OptedIn = Subsystem ? Subsystem->AdoptActor(Character) : -1;
		if (Subsystem)
		{
			Subsystem->ReleaseAll();
		}
		Settings->Adoptions = Saved;
		Settings->bAdoptSequencerSpawnables = bSavedSpawnables;
		ASSERT_THAT(IsNotNull(Subsystem));
		ASSERT_THAT(AreEqual(0, Skipped, TEXT("a sequence spawnable is not adopted")));
		ASSERT_THAT(IsTrue(bStillAbp));
		ASSERT_THAT(AreEqual(1, OptedIn, TEXT("bAdoptSequencerSpawnables adopts it")));
	}

	/** A failed adoption is not retried on every scan, but is after the graph file changes and on AdoptAll. */
	TEST_METHOD(AdoptionRetriesAFailureAfterTheGraphChanges)
	{
		ANIMANTIS_NEEDS_TEMPLATE_PORT();
		ANIMANTIS_NEEDS_MANNEQUIN();
		UClass* Unarmed = LoadClass<UAnimInstance>(nullptr, UnarmedBlueprint);
		if (!Unarmed)
		{
			AddInfo(TEXT("skipped: no ABP_Unarmed"));
			return;
		}
		UAniMantisSettings* Settings = GetMutableDefault<UAniMantisSettings>();
		const TArray<FAniMantisAdoptionRule> Saved = Settings->Adoptions;
		FAniMantisAdoptionRule Rule;
		Rule.AnimClass = Unarmed;
		Rule.Graph = WriteGraph(TEXT("adopt_retry"), TEXT("<animantis version=\"2\"><graph output=\"Missing\"/></animantis>"));
		Settings->Adoptions = {Rule};
		ACharacter& Character = SpawnManny(Spawner, Unarmed);
		UAniMantisAdoptionSubsystem* Subsystem = Spawner.GetWorld().GetSubsystem<UAniMantisAdoptionSubsystem>();
		ASSERT_THAT(IsNotNull(Subsystem));
		TestRunner->AddExpectedMessage(TEXT("AniMantis adoption of"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 0);
		const int32 First = Subsystem->AdoptActor(Character);
		const int32 FailedOnce = Subsystem->GetFailedCount();
		const int32 Remembered = Subsystem->GetRememberedFailures();
		const int32 Again = Subsystem->AdoptActor(Character);
		const int32 FailedAfterRescan = Subsystem->GetFailedCount();
		// The author fixes the file: the next scan tries again (another time stamp).
		// (A time stamp an hour ahead: file times may have a resolution of a second.)
		WriteGraph(TEXT("adopt_retry"), UnarmedGraph());
		IFileManager::Get().SetTimeStamp(*(FPaths::ProjectDir() / Rule.Graph), FDateTime::UtcNow() + FTimespan::FromHours(1));
		const int32 Fixed = Subsystem->AdoptActor(Character);
		Subsystem->ReleaseAll();
		Settings->Adoptions = Saved;
		ASSERT_THAT(AreEqual(0, First));
		ASSERT_THAT(AreEqual(1, FailedOnce));
		ASSERT_THAT(AreEqual(1, Remembered, TEXT("the failure is remembered")));
		ASSERT_THAT(AreEqual(0, Again));
		ASSERT_THAT(AreEqual(FailedOnce, FailedAfterRescan, TEXT("a rescan does not compile the broken graph again")));
		ASSERT_THAT(AreEqual(1, Fixed, TEXT("the fixed graph is adopted")));
	}

	/**
	 * A mesh gameplay moves to an adoptable class is found by the periodic pawn scan (every AdoptionScanSeconds,
	 * a slice per tick), not by a full world pass every 0.25 s.
	 */
	TEST_METHOD(AdoptionScanFindsAClassSwapWithinTheScanInterval)
	{
		ANIMANTIS_NEEDS_TEMPLATE_PORT();
		ANIMANTIS_NEEDS_MANNEQUIN();
		UClass* Unarmed = LoadClass<UAnimInstance>(nullptr, UnarmedBlueprint);
		if (!Unarmed)
		{
			AddInfo(TEXT("skipped: no ABP_Unarmed"));
			return;
		}
		UAniMantisSettings* Settings = GetMutableDefault<UAniMantisSettings>();
		const TArray<FAniMantisAdoptionRule> Saved = Settings->Adoptions;
		const bool bSavedAuto = Settings->bAutoAdopt;
		FAniMantisAdoptionRule Rule;
		Rule.AnimClass = Unarmed;
		Rule.Graph = WriteGraph(TEXT("adopt_scan"), UnarmedGraph());
		Settings->Adoptions = {Rule};
		Settings->bAutoAdopt = true;
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisAdoptionSubsystem* Subsystem = Spawner.GetWorld().GetSubsystem<UAniMantisAdoptionSubsystem>();
		int32 TicksToAdopt = -1;
		if (Subsystem)
		{
			Character.GetMesh()->SetAnimInstanceClass(Unarmed);
			for (int32 Tick = 0; Tick < 40 && TicksToAdopt < 0; ++Tick)
			{
				Subsystem->Tick(0.1f);
				if (Character.GetMesh()->GetAnimInstance() && Character.GetMesh()->GetAnimInstance()->IsA<UAniMantisAnimInstance>())
				{
					TicksToAdopt = Tick + 1;
				}
			}
			Subsystem->ReleaseAll();
		}
		Settings->Adoptions = Saved;
		Settings->bAutoAdopt = bSavedAuto;
		ASSERT_THAT(IsNotNull(Subsystem));
		AddInfo(FString::Printf(TEXT("adopted after %d ticks of 0.1 s (scan every %.2f s)"), TicksToAdopt, Settings->AdoptionScanSeconds));
		ASSERT_THAT(IsTrue(TicksToAdopt > 0, TEXT("the scan adopts the swapped mesh")));
		ASSERT_THAT(IsTrue(TicksToAdopt * 0.1f <= Settings->AdoptionScanSeconds + 0.5f, TEXT("within the scan interval")));
	}
};

#undef ANIMANTIS_NEEDS_MANNEQUIN
#endif
