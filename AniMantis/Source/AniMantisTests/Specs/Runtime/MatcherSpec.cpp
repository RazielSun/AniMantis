// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "AniMantisPoseSearch.h"
#include "Animation/AnimSequence.h"
#include "AniMantisAnimInstance.h"
#include "AniMantisRuntimeSnapshot.h"
#include "Animation/Skeleton.h"
#include "CQTest.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "PoseSearch/PoseSearchDatabase.h"
#include "Runtime/Launch/Resources/Version.h"
#include "Support/AniMantisRuntimeTestUtils.h"
#include "UObject/Package.h"

/*
 * M2: the stock matcher settings reach FAnimNode_MotionMatching outside an AnimBlueprint (search as a bool input,
 * a fixed play rate, inertial blending into an inertialize node), and AniMantis.MakePoseDatabase's cost biases.
 */
namespace FAniMantisMatcherSpecPrivate
{
	using namespace AniMantisRuntimeTest;
}

using namespace FAniMantisMatcherSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisMatcherSpec, "AniMantis.Runtime.Matcher",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;

	TEST_METHOD(SearchInputPlayRateAndInertialBlendReachTheMatcher)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
#if WITH_EDITOR
		USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SK_Mannequin.SK_Mannequin"));
		FString Why;
		const TArray<UAnimationAsset*> Clips = AniMantisPoseSearch::ResolveClips({FString::Printf(TEXT("%s/Unarmed/MM_Idle.MM_Idle"), Anims),
			FString::Printf(TEXT("%s/Unarmed/Jog/MF_Unarmed_Jog_*"), Anims)}, Why);
		ASSERT_THAT(IsTrue(Skeleton && Clips.Num() >= 5, Why));
		// Unsaved packages, not the transient one: the pose search DDC key skips transient objects (ensure).
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits);
		UPackage* SchemaPackage = CreatePackage(*FString::Printf(TEXT("/Game/AniMantisTests/PSS_Matcher_%s"), *Suffix));
		UPackage* DatabasePackage = CreatePackage(*FString::Printf(TEXT("/Game/AniMantisTests/PSD_Matcher_%s"), *Suffix));
		FAniMantisDatabaseBias Bias;
		Bias.Looping = -0.02f;
		UPoseSearchDatabase* Database = AniMantisPoseSearch::MakeDatabase(SchemaPackage, TEXT("PSS_Matcher"), DatabasePackage, TEXT("PSD_Matcher"),
			*Skeleton, Clips, RF_Public, Why, Bias);
		ASSERT_THAT(IsNotNull(Database, Why));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Database->LoopingCostBias, -0.02f), TEXT("the looping bias reaches the database")));
		ASSERT_THAT(IsTrue(AniMantisPoseSearch::BuildIndexNow(*Database), TEXT("the pose search index builds")));

		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Xml = FString::Printf(TEXT(R"(<animantis version="2">
  <inputs>
    <bool id="Go" source="host"/>
  </inputs>
  <resources>
    <pose_database id="Loco" path="%s"/>
  </resources>
  <graph output="Out">
    <inertialize id="Out" source="MM"/>
    <motion_matching id="MM" database="Loco" blend="0.15" inertial="true" search="Go" play_rate="0.7" pose_jump="0..0.3" reselect_history="0.4" throttle="0.05" reset_on_relevant="true"/>
  </graph>
</animantis>
)"), *Database->GetPathName());
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("matcher_settings"), Xml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		// Still, search off: the first update has no continuing pose, so the matcher searches once and holds it.
		Step(Character, 20);
		const FName StillAsset = Component.GetMatchedAsset(TEXT("MM"));
		UCharacterMovementComponent* Movement = Character.GetCharacterMovement();
		Movement->SetMovementMode(MOVE_Walking);
		Movement->Velocity = FVector(400.0, 0.0, 0.0);
		Step(Character, 20);
		const FName HeldAsset = Component.GetMatchedAsset(TEXT("MM"));
		// Search on: the moving trajectory picks a jog.
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Go"), true)));
		Step(Character, 20);
		const FName MovingAsset = Component.GetMatchedAsset(TEXT("MM"));
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		ASSERT_THAT(IsTrue(Snapshot && Snapshot->Matches.Num() == 1));
		const float PlayRate = Snapshot->Matches[0].PlayRate;
		AddInfo(FString::Printf(TEXT("still %s; moving with search off %s; with search on %s; wanted play rate %.2f"),
			*StillAsset.ToString(), *HeldAsset.ToString(), *MovingAsset.ToString(), PlayRate));
		ASSERT_THAT(IsTrue(StillAsset.ToString().Contains(TEXT("Idle")), TEXT("idle when still")));
#if ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION == 7
		// UE 5.7's matcher searches every update whatever bShouldSearch says (the compiler warns UnsupportedOnEngine).
		AddInfo(TEXT("UE 5.7: search off is not honoured by the stock matcher (searches every update)"));
#else
		ASSERT_THAT(IsTrue(HeldAsset == StillAsset, TEXT("search=\"Go\" off: the matcher keeps its continuing pose")));
#endif
		ASSERT_THAT(IsTrue(MovingAsset.ToString().Contains(TEXT("Jog")), TEXT("search on: a jog when moving")));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(PlayRate, 0.7f, 0.01f), TEXT("play_rate=\"0.7\" fixes the wanted play rate")));
		ASSERT_THAT(IsFalse(BoneLocation(Character, TEXT("foot_l")).ContainsNaN(), TEXT("inertial blending into the inertialize node")));
#else
		AddInfo(TEXT("skipped: pose search databases are built in the editor"));
#endif
	}

	TEST_METHOD(DatabaseInputPicksADatabaseSet)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
#if WITH_EDITOR
		USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SK_Mannequin.SK_Mannequin"));
		ASSERT_THAT(IsNotNull(Skeleton));
		FString Why;
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits);
		auto Make = [&](const TCHAR* Name, const TArray<FString>& Patterns) -> UPoseSearchDatabase*
		{
			const TArray<UAnimationAsset*> Clips = AniMantisPoseSearch::ResolveClips(Patterns, Why);
			UPackage* SchemaPackage = CreatePackage(*FString::Printf(TEXT("/Game/AniMantisTests/PSS_Set%s_%s"), Name, *Suffix));
			UPackage* DatabasePackage = CreatePackage(*FString::Printf(TEXT("/Game/AniMantisTests/PSD_Set%s_%s"), Name, *Suffix));
			UPoseSearchDatabase* Database = Clips.IsEmpty() ? nullptr : AniMantisPoseSearch::MakeDatabase(SchemaPackage, *FString::Printf(TEXT("PSS_Set%s"), Name),
				DatabasePackage, *FString::Printf(TEXT("PSD_Set%s"), Name), *Skeleton, Clips, RF_Public, Why, FAniMantisDatabaseBias());
			return Database && AniMantisPoseSearch::BuildIndexNow(*Database) ? Database : nullptr;
		};
		UPoseSearchDatabase* Idle = Make(TEXT("Idle"), {FString::Printf(TEXT("%s/Unarmed/MM_Idle.MM_Idle"), Anims)});
		UPoseSearchDatabase* Jog = Make(TEXT("Jog"), {FString::Printf(TEXT("%s/Unarmed/Jog/MF_Unarmed_Jog_*"), Anims)});
		ASSERT_THAT(IsTrue(Idle && Jog, Why));

		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		// Two sets: {Idle} and {Jog, Idle again}; the character stands still throughout, so only the searched set decides.
		const FString Xml = FString::Printf(TEXT(R"(<animantis version="2">
  <inputs>
    <float id="Set" source="host"/>
  </inputs>
  <resources>
    <pose_database id="IdleDb" path="%s"/>
    <pose_database id="JogDb" path="%s"/>
  </resources>
  <graph output="MM">
    <motion_matching id="MM" database="IdleDb; JogDb" database_input="Set"/>
  </graph>
</animantis>
)"), *Idle->GetPathName(), *Jog->GetPathName());
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("matcher_sets"), Xml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 20);
		const FName First = Component.GetMatchedAsset(TEXT("MM"));
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Set"), 1.f)));
		Step(Character, 20);
		const FName Second = Component.GetMatchedAsset(TEXT("MM"));
		AddInfo(FString::Printf(TEXT("set 0: %s; set 1: %s"), *First.ToString(), *Second.ToString()));
		ASSERT_THAT(IsTrue(First.ToString().Contains(TEXT("Idle")), TEXT("set 0 searches the idle database only")));
		ASSERT_THAT(IsTrue(Second.ToString().Contains(TEXT("Jog")), TEXT("set 1 searches the jog database only, even standing")));
#else
		AddInfo(TEXT("skipped: pose search databases are built in the editor"));
#endif
	}

	TEST_METHOD(DatabaseMaskAndHostTrajectory)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
#if WITH_EDITOR
		USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SK_Mannequin.SK_Mannequin"));
		ASSERT_THAT(IsNotNull(Skeleton));
		FString Why;
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits);
		auto Make = [&](const TCHAR* Name, const TArray<FString>& Patterns) -> UPoseSearchDatabase*
		{
			const TArray<UAnimationAsset*> Clips = AniMantisPoseSearch::ResolveClips(Patterns, Why);
			UPackage* SchemaPackage = CreatePackage(*FString::Printf(TEXT("/Game/AniMantisTests/PSS_Mask%s_%s"), Name, *Suffix));
			UPackage* DatabasePackage = CreatePackage(*FString::Printf(TEXT("/Game/AniMantisTests/PSD_Mask%s_%s"), Name, *Suffix));
			UPoseSearchDatabase* Database = Clips.IsEmpty() ? nullptr : AniMantisPoseSearch::MakeDatabase(SchemaPackage, *FString::Printf(TEXT("PSS_Mask%s"), Name),
				DatabasePackage, *FString::Printf(TEXT("PSD_Mask%s"), Name), *Skeleton, Clips, RF_Public, Why, FAniMantisDatabaseBias());
			return Database && AniMantisPoseSearch::BuildIndexNow(*Database) ? Database : nullptr;
		};
		UPoseSearchDatabase* Idle = Make(TEXT("Idle"), {FString::Printf(TEXT("%s/Unarmed/MM_Idle.MM_Idle"), Anims)});
		UPoseSearchDatabase* Jog = Make(TEXT("Jog"), {FString::Printf(TEXT("%s/Unarmed/Jog/MF_Unarmed_Jog_*"), Anims)});
		ASSERT_THAT(IsTrue(Idle && Jog, Why));

		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		// Database choices as a mask (bit 0 idle, bit 1 jog), the interrupt and the blend as inputs, and the game's
		// own trajectory; the character stands still throughout.
		const FString Xml = FString::Printf(TEXT(R"(<animantis version="2">
  <inputs>
    <float id="Mask" source="host"/>
    <bool id="Interrupt" source="host"/>
    <float id="Blend" source="host"/>
  </inputs>
  <resources>
    <pose_database id="IdleDb" path="%s"/>
    <pose_database id="JogDb" path="%s"/>
  </resources>
  <graph output="MM">
    <motion_matching id="MM" database="IdleDb JogDb" database_mask="Mask" interrupt="Interrupt" blend="Blend" trajectory="host"/>
  </graph>
</animantis>
)"), *Idle->GetPathName(), *Jog->GetPathName());
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("matcher_mask"), Xml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Blend"), 0.1f)));
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Mask"), 1.f)));
		Step(Character, 20);
		const FName IdleOnly = Component.GetMatchedAsset(TEXT("MM"));
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Mask"), 2.f) && Component.SetBoolInput(TEXT("Interrupt"), true)));
		Step(Character, 20);
		const FName JogOnly = Component.GetMatchedAsset(TEXT("MM"));
		// The jog database alone (the two test databases have their own schemas, whose costs do not compare): the game's
		// trajectory picks the direction while the capsule stands.
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Interrupt"), false)));
		const USkeletalMeshComponent& Mesh = *Character.GetMesh();
		const FVector Forward = Character.GetActorForwardVector();
		auto StepWithTrajectory = [&](const double Speed, const int32 Frames)
		{
			for (int32 Frame = 0; Frame < Frames; ++Frame)
			{
				FTransformTrajectory Trajectory;
				for (int32 Index = -10; Index <= 8; ++Index)
				{
					FTransformTrajectorySample& Sample = Trajectory.Samples.AddDefaulted_GetRef();
					Sample.TimeInSeconds = Index * 0.1f;
					Sample.Position = Mesh.GetComponentLocation() + Forward * Speed * Sample.TimeInSeconds;
					Sample.Facing = Mesh.GetComponentQuat();
				}
				Component.SetHostTrajectory(Trajectory);
				Step(Character, 1);
			}
		};
		StepWithTrajectory(400.0, 30);
		const FName Ahead = Component.GetMatchedAsset(TEXT("MM"));
		StepWithTrajectory(-400.0, 30);
		const FName Back = Component.GetMatchedAsset(TEXT("MM"));
		AddInfo(FString::Printf(TEXT("mask 1: %s; mask 2: %s; host trajectory forward: %s; backward: %s"),
			*IdleOnly.ToString(), *JogOnly.ToString(), *Ahead.ToString(), *Back.ToString()));
		ASSERT_THAT(IsTrue(IdleOnly.ToString().Contains(TEXT("Idle")), TEXT("mask 1 searches the idle database only")));
		ASSERT_THAT(IsTrue(JogOnly.ToString().Contains(TEXT("Jog")), TEXT("mask 2 searches the jog database only, even standing")));
		ASSERT_THAT(IsTrue(Ahead.ToString().Contains(TEXT("Fwd")) && Back.ToString().Contains(TEXT("Bwd")),
			TEXT("trajectory=\"host\": the game's trajectory, not the standing capsule's, picks the direction")));
#else
		AddInfo(TEXT("skipped: pose search databases are built in the editor"));
#endif
	}

	TEST_METHOD(BlendStackPlaysTheClipsTheGameHandsIt)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		UAnimSequence* Idle = LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s/Unarmed/MM_Idle.MM_Idle"), Anims));
		UAnimSequence* Jog = LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s/Unarmed/Jog/MF_Unarmed_Jog_Fwd.MF_Unarmed_Jog_Fwd"), Anims));
		ASSERT_THAT(IsTrue(Idle && Jog));
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Xml = TEXT(R"(<animantis version="2">
  <inputs>
    <float id="Rate" source="host" default="1"/>
  </inputs>
  <graph output="BS">
    <blend_stack id="BS" play_rate="Rate" offset_root="true"/>
  </graph>
</animantis>
)");
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("blend_stack"), Xml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		ASSERT_THAT(IsFalse(Component.PlayBlendStack(TEXT("Nope"), Idle, 0.f, true, 0.f, nullptr, false, false), TEXT("no such node")));
		ASSERT_THAT(IsTrue(Component.PlayBlendStack(TEXT("BS"), Idle, 0.f, true, 0.f, nullptr, false, false)));
		Step(Character, 10);
		FAniMantisRuntimeBlendStack First;
		ASSERT_THAT(IsTrue(Component.GetBlendStackState(TEXT("BS"), First) && First.Asset.Get() == Idle && First.bLoop));
		// A new clip blends in from its start time; the same clip again (not forced) leaves the one playing alone.
		ASSERT_THAT(IsTrue(Component.PlayBlendStack(TEXT("BS"), Jog, 0.2f, false, 0.2f, nullptr, false, false)));
		Step(Character, 3);
		FAniMantisRuntimeBlendStack Second;
		ASSERT_THAT(IsTrue(Component.GetBlendStackState(TEXT("BS"), Second) && Second.Asset.Get() == Jog && !Second.bLoop && Second.Time > 0.2f && Second.Length > 0.f));
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("Rate"), 0.f) && Component.PlayBlendStack(TEXT("BS"), Jog, 0.f, false, 0.2f, nullptr, false, false)));
		Step(Character, 3);
		FAniMantisRuntimeBlendStack Third;
		ASSERT_THAT(IsTrue(Component.GetBlendStackState(TEXT("BS"), Third)));
		AddInfo(FString::Printf(TEXT("idle %.2f s; jog %.2f s of %.2f; jog again (not forced) at play rate 0: %.2f s"), First.Time, Second.Time, Second.Length, Third.Time));
		ASSERT_THAT(IsTrue(Third.Time >= Second.Time, TEXT("not restarted")));
		ASSERT_THAT(IsTrue(Third.Time - Second.Time < 0.15f, TEXT("play_rate 0 holds the clip (it ran on at most until the input took effect)")));
		// A mirrored request with no mirror_table plays unmirrored, so it is the clip playing and does not restart it.
		ASSERT_THAT(IsTrue(Component.PlayBlendStack(TEXT("BS"), Jog, 0.f, false, 0.2f, nullptr, true, false)));
		Step(Character, 3);
		FAniMantisRuntimeBlendStack Fourth;
		ASSERT_THAT(IsTrue(Component.GetBlendStackState(TEXT("BS"), Fourth)));
		AddInfo(FString::Printf(TEXT("jog again, mirrored with no table: %.2f s"), Fourth.Time));
		ASSERT_THAT(IsTrue(Fourth.Asset.Get() == Jog && Fourth.Time >= Third.Time - 0.01f, TEXT("not restarted by a mirror it cannot play")));
		// The history collector over the stack, as motion_matching's.
		UAniMantisAnimInstance* Instance = Cast<UAniMantisAnimInstance>(Character.GetMesh()->GetAnimInstance());
		ASSERT_THAT(IsTrue(Instance && Instance->FindMatchHistory(TEXT("BS")) != nullptr));
		ASSERT_THAT(IsFalse(BoneLocation(Character, TEXT("foot_l")).ContainsNaN()));
	}

	// A blend_stack in a graph linked into a layer is reached as "Layer.Node": play, state and pose history.
	TEST_METHOD(BlendStackInALayerIsReachedByItsPath)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		UAnimSequence* Jog = LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s/Unarmed/Jog/MF_Unarmed_Jog_Fwd.MF_Unarmed_Jog_Fwd"), Anims));
		ASSERT_THAT(IsTrue(Jog != nullptr));
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Layer = WriteGraph(TEXT("blend_stack_layer"), TEXT("<animantis version=\"2\">\n  <graph output=\"BS\">\n    <blend_stack id=\"BS\"/>\n  </graph>\n</animantis>\n"));
		const FString Host = WriteGraph(TEXT("blend_stack_layer_host"), FString::Printf(TEXT(R"(<animantis version="2">
  <resources>
    <sequence id="Idle" path="%s/Unarmed/MM_Idle.MM_Idle"/>
  </resources>
  <graph output="L">
    <layer id="L" source="Base"/>
    <sequence id="Base" asset="Idle"/>
  </graph>
</animantis>
)"), Anims));
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Host); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		ASSERT_THAT(IsTrue(Component.LinkLayer(TEXT("L"), Layer), *DiagnosticsOf(Component)));
		Step(Character, 2);
		ASSERT_THAT(IsTrue(Component.PlayBlendStack(TEXT("L.BS"), Jog, 0.f, true, 0.f, nullptr, false, false), TEXT("the layer's blend_stack refused the clip")));
		ASSERT_THAT(IsFalse(Component.PlayBlendStack(TEXT("L.Nope"), Jog, 0.f, true, 0.f, nullptr, false, false)));
		Step(Character, 5);
		FAniMantisRuntimeBlendStack State;
		ASSERT_THAT(IsTrue(Component.GetBlendStackState(TEXT("L.BS"), State) && State.Asset.Get() == Jog && State.Time > 0.f, TEXT("the layer's blend_stack state is not published")));
		UAniMantisAnimInstance* Instance = Cast<UAniMantisAnimInstance>(Character.GetMesh()->GetAnimInstance());
		ASSERT_THAT(IsTrue(Instance && Instance->FindMatchHistory(TEXT("L.BS")) != nullptr, TEXT("no pose history for the layer's blend_stack")));
		ASSERT_THAT(IsTrue(Instance->FindMatchHistory(TEXT("BS")) == nullptr));
	}

	TEST_METHOD(ClipGraphSteersTheClipsRootMotion)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		UAnimSequence* Jog = LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s/Unarmed/Jog/MF_Unarmed_Jog_Fwd.MF_Unarmed_Jog_Fwd"), Anims));
		ASSERT_THAT(IsTrue(Jog != nullptr));
		// The offset root accumulates the clips' turn (no decay): only steering can turn the root of a straight jog.
		auto RootYawAfter = [this, Jog](const TCHAR* ClipAttributes, const TCHAR* Name)
		{
			ACharacter& Character = SpawnManny(Spawner);
			UAniMantisGraphComponent& Component = AddComponent(Character);
			const FString Xml = FString::Printf(TEXT(R"(<animantis version="2">
  <inputs>
    <float id="Yaw" source="host"/>
  </inputs>
  <graph output="BS">
    <blend_stack id="BS" offset_root="true" offset_root_mode="accumulate" offset_root_max="180" %s/>
  </graph>
</animantis>
)"), ClipAttributes);
			if (!Component.UseGraphFile(*Character.GetMesh(), WriteGraph(Name, Xml)))
			{
				AddError(DiagnosticsOf(Component));
				return TOptional<float>();
			}
			const float MeshYaw = static_cast<float>(Character.GetMesh()->GetComponentRotation().Yaw);
			Component.SetFloatInput(TEXT("Yaw"), MeshYaw + 60.f);
			Component.PlayBlendStack(TEXT("BS"), Jog, 0.f, true, 0.f, nullptr, false, false);
			Step(Character, 90);
			const FQuat Root = Character.GetMesh()->GetBoneTransform(0).GetRotation();
			return TOptional<float>(FRotator::NormalizeAxis(static_cast<float>(Root.Rotator().Yaw) - MeshYaw));
		};
		const TOptional<float> Plain = RootYawAfter(TEXT(""), TEXT("clip_plain"));
		const TOptional<float> Steered = RootYawAfter(TEXT("clip_steer=\"Yaw\" clip_steer_time=\"0.2\" clip_warp=\"Enable_Warping\" clip_warp_direction=\"1 0 0\""), TEXT("clip_steered"));
		ASSERT_THAT(IsTrue(Plain.IsSet() && Steered.IsSet()));
		AddInfo(FString::Printf(TEXT("root yaw from the mesh after 3 s of jog toward +60: plain %.1f, steered %.1f"), *Plain, *Steered));
		ASSERT_THAT(IsTrue(FMath::Abs(*Plain) < 10.f, TEXT("a straight jog does not turn the root")));
		ASSERT_THAT(IsTrue(*Steered > 30.f && *Steered < 75.f, TEXT("steering turns the root toward the target")));
	}

	TEST_METHOD(MakePoseDatabaseBiasOptions)
	{
		FAniMantisDatabaseBias Bias;
		FString Why;
		ASSERT_THAT(IsTrue(AniMantisPoseSearch::ParseBiasOption(TEXT("base_bias=0.5"), Bias, Why) && Why.IsEmpty()));
		ASSERT_THAT(IsTrue(AniMantisPoseSearch::ParseBiasOption(TEXT("continuing_bias=-0.05"), Bias, Why) && Why.IsEmpty()));
		ASSERT_THAT(IsTrue(AniMantisPoseSearch::ParseBiasOption(TEXT("looping_bias=-0.01"), Bias, Why) && Why.IsEmpty()));
		ASSERT_THAT(IsFalse(AniMantisPoseSearch::ParseBiasOption(TEXT("/Game/Anims/Jog/MF_Jog_*"), Bias, Why), TEXT("a clip argument is not an option")));
		ASSERT_THAT(IsTrue(AniMantisPoseSearch::ParseBiasOption(TEXT("base_bias=lots"), Bias, Why) && !Why.IsEmpty(), TEXT("a malformed value")));
		Why.Reset();
		ASSERT_THAT(IsTrue(AniMantisPoseSearch::ParseBiasOption(TEXT("speed_bias=1"), Bias, Why) && !Why.IsEmpty(), TEXT("an unknown option")));
		UPoseSearchDatabase* Database = NewObject<UPoseSearchDatabase>(GetTransientPackage());
		const float Looping = Database->LoopingCostBias;
		AniMantisPoseSearch::ApplyBias(*Database, FAniMantisDatabaseBias());
		ASSERT_THAT(IsTrue(Database->LoopingCostBias == Looping, TEXT("unset biases keep the engine defaults")));
		AniMantisPoseSearch::ApplyBias(*Database, Bias);
		ASSERT_THAT(IsTrue(Database->BaseCostBias == 0.5f && Database->ContinuingPoseCostBias == -0.05f && Database->LoopingCostBias == -0.01f));
	}
};
#endif
