// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "Runtime/Launch/Resources/Version.h"
#include "AniMantisAnimInstance.h"
#include "AniMantisRuntimeSnapshot.h"
#include "AniMantisSettings.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "CQTest.h"
#include "HAL/IConsoleManager.h"
#include "LevelSequence.h"
#include "LevelSequenceActor.h"
#include "LevelSequencePlayer.h"
#include "MovieScene.h"
#include "MovieSceneObjectBindingID.h"
#include "Sections/MovieSceneSkeletalAnimationSection.h"
#include "Support/AniMantisRuntimeTestUtils.h"
#include "Tracks/MovieSceneSkeletalAnimationTrack.h"

/*
 * M1: Sequencer animation on a character driven by an AniMantis graph, through the real Sequencer runtime (a transient
 * LevelSequence with a skeletal animation section bound to the character, played in a ticking game world).
 *
 * Reference pose: a second mannequin playing the same clip in single-node mode at the montage's position.
 */
namespace FAniMantisSequencerSpecPrivate
{
	using namespace AniMantisRuntimeTest;

	constexpr float Dt = 1.f / 30.f;
	const TCHAR* Bone = TEXT("pelvis");

	/** Idle under a FullBody slot, optionally under an inertialize node. */
	FString FullBodyGraph(const bool bInertialize)
	{
		return FString::Printf(TEXT("<animantis version=\"2\">\n%s  <graph output=\"%s\">\n%s    <slot id=\"Slot\" name=\"FullBody\" source=\"IdleP\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>\n  </graph>\n</animantis>\n"),
			*UnarmedResources(), bInertialize ? TEXT("Inert") : TEXT("Slot"), bInertialize ? TEXT("    <inertialize id=\"Inert\" source=\"Slot\"/>\n") : TEXT(""));
	}

	UAnimSequence* JumpClip() { return LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s/Unarmed/Jump/MM_Jump.MM_Jump"), Anims)); }

	struct FShot
	{
		ULevelSequence* Sequence = nullptr;
		ULevelSequencePlayer* Player = nullptr;
		ALevelSequenceActor* Actor = nullptr;
	};

	/** One skeletal animation section [0, SectionSeconds) on a possessable bound to Character; the sequence runs 1 s longer. */
	FShot PlayClip(UWorld& World, ACharacter& Character, UAnimSequenceBase* Clip, const double SectionSeconds, const bool bForceCustomMode)
	{
		FShot Shot;
		Shot.Sequence = NewObject<ULevelSequence>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), ULevelSequence::StaticClass(), TEXT("AniMantisSpecShot")));
		Shot.Sequence->Initialize();
		UMovieScene* MovieScene = Shot.Sequence->GetMovieScene();
		MovieScene->SetDisplayRate(FFrameRate(30, 1));
		const FFrameRate Tick = MovieScene->GetTickResolution();
		MovieScene->SetPlaybackRange(FFrameNumber(0), Tick.AsFrameNumber(SectionSeconds + 1.0).Value);
		const FGuid Guid = MovieScene->AddPossessable(TEXT("Character"), ACharacter::StaticClass());
		UMovieSceneSkeletalAnimationTrack* Track = MovieScene->AddTrack<UMovieSceneSkeletalAnimationTrack>(Guid);
		UMovieSceneSkeletalAnimationSection* Section = CastChecked<UMovieSceneSkeletalAnimationSection>(Track->CreateNewSection());
		Section->Params.Animation = Clip;
		Section->Params.bForceCustomMode = bForceCustomMode;  // SlotName stays Sequencer's default, DefaultSlot
		Section->SetRange(TRange<FFrameNumber>(FFrameNumber(0), Tick.AsFrameNumber(SectionSeconds)));
		Track->AddSection(*Section);
		FMovieSceneSequencePlaybackSettings Settings;
		Shot.Player = ULevelSequencePlayer::CreateLevelSequencePlayer(&World, Shot.Sequence, Settings, Shot.Actor);
		Shot.Actor->SetBinding(UE::MovieScene::FRelativeObjectBindingID(Guid), { &Character });
		Shot.Player->Play();
		return Shot;
	}

	/** The reference mannequin shows Clip at Position (single-node mode, not advancing by itself). */
	void PoseReference(ACharacter& Reference, UAnimSequenceBase* Clip, const float Position)
	{
		USkeletalMeshComponent* Mesh = Reference.GetMesh();
		if (Mesh->GetSingleNodeInstance() == nullptr || Mesh->GetAnimationMode() != EAnimationMode::AnimationSingleNode)
		{
			Mesh->PlayAnimation(Clip, false);
			Mesh->SetPlayRate(0.f);
		}
		Mesh->SetPosition(Position, false);
		Step(Reference, 1, Dt);
	}

	/** Position of the montage Sequencer drives on Character (none: -1). */
	float MontagePosition(const ACharacter& Character)
	{
		const UAnimInstance* Instance = Character.GetMesh()->GetAnimInstance();
		const FAnimMontageInstance* Montage = Instance ? Instance->GetActiveMontageInstance() : nullptr;
		return Montage ? Montage->GetPosition() : -1.f;
	}

	/**
	 * Keeps Sequencer's animation track on its montage route for one spec. With the MovieSceneAnimMixer plugin loaded
	 * (5.9: enabled by AllToolsets and AnimGenOffline) Sequencer.AnimMixer.OverrideAnimationTrack defaults to true and
	 * every animation section is mixed by a custom instance that replaces the graph's instance (SequencerMixedAnimInstance):
	 * no montage, no slot, no SlotAliases. These specs prove the montage route, so they turn the override off and restore it.
	 */
	struct FMixerOverrideGuard
	{
		IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(TEXT("Sequencer.AnimMixer.OverrideAnimationTrack"));
		bool bSaved = Variable ? Variable->GetBool() : false;
		FMixerOverrideGuard() { if (Variable) Variable->Set(false, ECVF_SetByCode); }
		~FMixerOverrideGuard() { if (Variable) Variable->Set(bSaved, ECVF_SetByCode); }
	};

	/** Restores the project's SlotAliases when a spec ends. */
	struct FAliasGuard
	{
		TMap<FName, FName> Saved = GetDefault<UAniMantisSettings>()->SlotAliases;
		explicit FAliasGuard(const bool bDefaultToFullBody)
		{
			TMap<FName, FName>& Aliases = GetMutableDefault<UAniMantisSettings>()->SlotAliases;
			Aliases.Reset();
			if (bDefaultToFullBody) Aliases.Add(TEXT("DefaultSlot"), TEXT("FullBody"));
		}
		~FAliasGuard() { GetMutableDefault<UAniMantisSettings>()->SlotAliases = Saved; }
	};
}

using namespace FAniMantisSequencerSpecPrivate;

#define ANIMANTIS_NEEDS_MANNEQUIN() \
	if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }

TEST_CLASS_WITH_FLAGS(FAniMantisSequencerSpec, "AniMantis.Runtime.Sequencer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;

	/** Runs the shot: per frame the world (Sequencer) ticks, then the character's animation; Visit sees each frame. */
	template <typename FVisit>
	void Run(ACharacter& Character, const float Seconds, FVisit&& Visit)
	{
		for (float T = 0.f; T < Seconds; T += Dt)
		{
			Spawner.GetWorld().Tick(LEVELTICK_All, Dt);
			Step(Character, 1, Dt);
			Visit(T);
		}
	}

	/** Without an alias a DefaultSlot section does not show on a FullBody-only graph, and AniMantis says why. */
	TEST_METHOD(DefaultSlotOnAFullBodyGraphWarnsAndDoesNotShow)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		FAliasGuard Aliases(false);
		FMixerOverrideGuard Mixer;
		TestRunner->AddExpectedMessage(TEXT("plays in slot 'DefaultSlot'"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("seq_fullbody_noalias"), FullBodyGraph(false))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 3, Dt);
		const FVector Idle = BoneLocation(Character, Bone);
		ACharacter& Reference = SpawnManny(Spawner);
		PlayClip(Spawner.GetWorld(), Character, JumpClip(), 1.0, false);
		float MaxFromIdle = 0.f;
		Run(Character, 0.8f, [&](float) { MaxFromIdle = FMath::Max(MaxFromIdle, static_cast<float>(FVector::Dist(Idle, BoneLocation(Character, Bone)))); });
		PoseReference(Reference, JumpClip(), MontagePosition(Character));
		AddInfo(FString::Printf(TEXT("pelvis moved %.2f cm from idle; clip pelvis is %.2f cm from idle"), MaxFromIdle, FVector::Dist(Idle, BoneLocation(Reference, Bone))));
		ASSERT_THAT(IsTrue(MontagePosition(Character) >= 0.f, TEXT("Sequencer plays the clip as a montage on the AniMantis instance")));
		ASSERT_THAT(IsTrue(FVector::Dist(Idle, BoneLocation(Reference, Bone)) > 3.0, TEXT("the clip's pose differs from idle (else the spec proves nothing)")));
		ASSERT_THAT(IsTrue(MaxFromIdle < 1.0f, TEXT("no DefaultSlot in the graph: the pose stays idle")));
	}

	/** SlotAliases DefaultSlot -> FullBody: the section shows; leaving it is inertialized by the graph's inertialize node. */
	TEST_METHOD(SlotAliasShowsTheSectionAndExitIsInertialized)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		FAliasGuard Aliases(true);
		FMixerOverrideGuard Mixer;
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("seq_fullbody_alias"), FullBodyGraph(true))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		ACharacter& Raw = SpawnManny(Spawner);
		UAniMantisGraphComponent& RawComponent = AddComponent(Raw);
		{ const bool bActivated = RawComponent.UseGraphFile(*Raw.GetMesh(), WriteGraph(TEXT("seq_fullbody_alias_raw"), FullBodyGraph(false))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(RawComponent))); }
		Step(Character, 3, Dt);
		Step(Raw, 3, Dt);
		ACharacter& Reference = SpawnManny(Spawner);
		PlayClip(Spawner.GetWorld(), Character, JumpClip(), 0.8, false);
		PlayClip(Spawner.GetWorld(), Raw, JumpClip(), 0.8, false);

		// Inside the section (after the entry blend): the pose is the clip's.
		float WorstInside = 0.f;
		int32 Compared = 0;
		TArray<FVector> Path, RawPath;
		auto Visit = [&](const float T)
		{
			Step(Raw, 1, Dt);
			Path.Add(BoneLocation(Character, Bone));
			RawPath.Add(BoneLocation(Raw, Bone));
			const float Position = MontagePosition(Character);
			if (T > 0.35f && T < 0.7f && Position >= 0.f)
			{
				PoseReference(Reference, JumpClip(), Position);
				WorstInside = FMath::Max(WorstInside, static_cast<float>(FVector::Dist(BoneLocation(Reference, Bone), BoneLocation(Character, Bone))));
				++Compared;
			}
		};
		Run(Character, 1.4f, Visit);
		ASSERT_THAT(IsTrue(Compared > 5, TEXT("the section was compared over several frames")));
		AddInfo(FString::Printf(TEXT("inside the section the pelvis is %.2f cm from the clip's"), WorstInside));
		ASSERT_THAT(IsTrue(WorstInside < 1.0f, TEXT("the alias slot shows the Sequencer section")));

		// Exit pop = discontinuity: the largest change of the per-frame pelvis step (second difference) around the end of
		// the section. A blend spreads the pose change over frames (steps stay continuous); a cut makes one big step.
		float Pop = 0.f, RawPop = 0.f, Step = 0.f, RawStep = 0.f;
		FString Steps, RawSteps;
		const int32 ExitFrame = FMath::RoundToInt(0.8f / Dt);
		for (int32 Frame = ExitFrame - 3; Frame < FMath::Min(ExitFrame + 8, Path.Num()); ++Frame)
		{
			const FVector D = Path[Frame] - Path[Frame - 1], PrevD = Path[Frame - 1] - Path[Frame - 2];
			const FVector R = RawPath[Frame] - RawPath[Frame - 1], PrevR = RawPath[Frame - 1] - RawPath[Frame - 2];
			Pop = FMath::Max(Pop, static_cast<float>((D - PrevD).Size()));
			RawPop = FMath::Max(RawPop, static_cast<float>((R - PrevR).Size()));
			Step = FMath::Max(Step, static_cast<float>(D.Size()));
			RawStep = FMath::Max(RawStep, static_cast<float>(R.Size()));
			Steps += FString::Printf(TEXT(" %.1f"), D.Size());
			RawSteps += FString::Printf(TEXT(" %.1f"), R.Size());
		}
		AddInfo(FString::Printf(TEXT("exit: pelvis discontinuity %.2f cm with inertialize (steps%s), %.2f cm without (steps%s)"), Pop, *Steps, RawPop, *RawSteps));
		ASSERT_THAT(IsTrue(RawPop > 5.0f, TEXT("without inertialization the exit pops (else the spec proves nothing)")));
#if ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION == 7
		// 5.7 Sequencer re-initializes the anim instance whenever it restores a mesh after a section
		// (InitializeAnimScriptInstance(true) unconditionally; 5.6 and 5.8 only when the instance or skeleton changed): every
		// graph starts over there, so no blend can survive the exit. Known engine limitation.
		AddInfo(TEXT("5.7: Sequencer re-initializes the anim instance on restore; the exit blend is not checked"));
#else
		ASSERT_THAT(IsTrue(Pop < 2.0f, TEXT("the inertialized exit has no discontinuity above 2 cm")));
		ASSERT_THAT(IsTrue(Step < 0.5f * RawStep, TEXT("and spreads the pose change over several frames")));
#endif
	}

	/** bForceCustomMode swaps in Sequencer's own instance; when the shot ends and the player stops, the graph drives again. */
	TEST_METHOD(ForceCustomModeGivesTheMeshBackToTheGraph)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		FAliasGuard Aliases(false);
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.bPublishSnapshot = true;
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("seq_custom"), FullBodyGraph(false))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 3, Dt);
		const FVector Idle = BoneLocation(Character, Bone);
		const FShot Shot = PlayClip(Spawner.GetWorld(), Character, JumpClip(), 0.8, true);
		bool bSequencerInstance = false;
		float MaxFromIdle = 0.f;
		Run(Character, 0.6f, [&](float)
		{
			bSequencerInstance |= !Cast<UAniMantisAnimInstance>(Character.GetMesh()->GetAnimInstance());
			MaxFromIdle = FMath::Max(MaxFromIdle, static_cast<float>(FVector::Dist(Idle, BoneLocation(Character, Bone))));
		});
		ASSERT_THAT(IsTrue(bSequencerInstance, TEXT("custom mode runs Sequencer's anim instance")));
		ASSERT_THAT(IsTrue(MaxFromIdle > 3.0f, TEXT("the clip shows in custom mode")));
		Run(Character, 0.8f, [](float) {});
		const bool bAfterSection = Cast<UAniMantisAnimInstance>(Character.GetMesh()->GetAnimInstance()) != nullptr;
		Shot.Player->Stop();
		Spawner.GetWorld().Tick(LEVELTICK_All, Dt);
		AddInfo(FString::Printf(TEXT("after the section the AniMantis instance is %s; after Stop it is %s"), bAfterSection ? TEXT("back") : TEXT("not back"),
			Cast<UAniMantisAnimInstance>(Character.GetMesh()->GetAnimInstance()) ? TEXT("back") : TEXT("not back")));
		ASSERT_THAT(IsTrue(Cast<UAniMantisAnimInstance>(Character.GetMesh()->GetAnimInstance()) != nullptr, TEXT("the mesh runs the AniMantis instance again")));
		const FAniMantisRuntimeSnapshot* Before = Component.GetPublishedSnapshot();
		const uint64 Serial = Before ? Before->UpdateSerial : 0;
		Step(Character, 10, Dt);
		const FAniMantisRuntimeSnapshot* After = Component.GetPublishedSnapshot();
		ASSERT_THAT(IsTrue(After && After->UpdateSerial >= Serial + 10, TEXT("the graph updates again")));
		ASSERT_THAT(IsTrue(FVector::Dist(Idle, BoneLocation(Character, Bone)) < 1.0, TEXT("and shows its idle pose")));
	}

	/**
	 * A gameplay montage asset with zero blend-in snaps as authored under an inertialize node: the slot's jump
	 * blend is for Sequencer's dynamic montages only. The hand jumps on the montage's first frame as much as on a graph
	 * without the inertialize node.
	 */
	TEST_METHOD(GameplayMontageWithZeroBlendInIsNotInertialized)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		FAliasGuard Aliases(true);
		UAnimMontage* Dynamic = UAnimMontage::CreateSlotAnimationAsDynamicMontage(JumpClip(), TEXT("FullBody"), 0.f, 0.f, 1.f, 1);
		ASSERT_THAT(IsNotNull(Dynamic));
		// A montage asset (not in the transient package), as a game's attack montage with BlendIn 0.
		UPackage* Package = CreatePackage(TEXT("/Game/AniMantisTests/AMR6_SnapMontage"));
		UAnimMontage* Snap = Dynamic;
		Snap->Rename(nullptr, Package, REN_DontCreateRedirectors | REN_NonTransactional);
		ASSERT_THAT(IsTrue(Snap->GetOutermost() != GetTransientPackage()));
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("seq_snap_inert"), FullBodyGraph(true))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		ACharacter& Raw = SpawnManny(Spawner);
		UAniMantisGraphComponent& RawComponent = AddComponent(Raw);
		{ const bool bActivated = RawComponent.UseGraphFile(*Raw.GetMesh(), WriteGraph(TEXT("seq_snap_raw"), FullBodyGraph(false))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(RawComponent))); }
		Step(Character, 3, Dt);
		Step(Raw, 3, Dt);
		const FVector Before = BoneLocation(Character, TEXT("hand_r"));
		const FVector RawBefore = BoneLocation(Raw, TEXT("hand_r"));
		// From inside the jump (crouched for the take-off), so the first montage frame is far from idle.
		const float Played = Character.GetMesh()->GetAnimInstance()->Montage_Play(Snap, 1.f, EMontagePlayReturnType::MontageLength, 0.4f);
		const float RawPlayed = Raw.GetMesh()->GetAnimInstance()->Montage_Play(Snap, 1.f, EMontagePlayReturnType::MontageLength, 0.4f);
		ASSERT_THAT(IsTrue(Played > 0.f && RawPlayed > 0.f, TEXT("the montage plays")));
		Step(Character, 1, Dt);
		Step(Raw, 1, Dt);
		const float Jump = FVector::Dist(Before, BoneLocation(Character, TEXT("hand_r")));
		const float RawJump = FVector::Dist(RawBefore, BoneLocation(Raw, TEXT("hand_r")));
		AddInfo(FString::Printf(TEXT("first montage frame: hand_r moved %.2f cm with inertialize, %.2f cm without (slot weight %.2f)"), Jump, RawJump,
			Character.GetMesh()->GetAnimInstance()->GetSlotMontageGlobalWeight(TEXT("FullBody"))));
		ASSERT_THAT(IsTrue(RawJump > 3.0f, TEXT("the montage's first frame is far from idle (else the spec proves nothing)")));
		ASSERT_THAT(IsTrue(FMath::Abs(Jump - RawJump) < 0.5f, TEXT("the zero blend-in snaps: no inertial blend was added")));
	}
};
#endif
