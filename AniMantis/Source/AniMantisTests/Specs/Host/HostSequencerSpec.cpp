// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS && WITH_EDITOR

#include "AniMantisAdoptionSubsystem.h"
#include "AniMantisAnimInstance.h"
#include "AniMantisGraphComponent.h"
#include "AniMantisRuntimeSnapshot.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/MapTestSpawner.h"
#include "Components/SkeletalMeshComponent.h"
#include "CQTest.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/Pawn.h"
#include "GameMapsSettings.h"
#include "LevelSequence.h"
#include "LevelSequenceActor.h"
#include "LevelSequencePlayer.h"
#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "MovieScene.h"
#include "MovieSceneObjectBindingID.h"
#include "Sections/MovieSceneSkeletalAnimationSection.h"
#include "Tracks/MovieSceneSkeletalAnimationTrack.h"

/*
 * M1 on a real host map in PIE: a Sequencer animation section (default slot DefaultSlot) on the player's adopted mesh.
 * The graph must play it (a DefaultSlot slot, or SlotAliases) and keep
 * driving the mesh after the shot. Opt in with the AniMantisHost. filter.
 * -AniMantisHostMap=<map> (default: the game default map), -AniMantisHostSequencerClip=<anim sequence path> (default: a
 * clip of the mesh's skeleton, a jump if there is one).
 */
namespace FAniMantisHostSequencerSpecPrivate
{
	FString HostMap()
	{
		FString Map = UGameMapsSettings::GetGameDefaultMap();
		FParse::Value(FCommandLine::Get(), TEXT("AniMantisHostMap="), Map);
		return FPackageName::ObjectPathToPackageName(Map);
	}

	FTimespan Timeout() { return FTimespan::FromSeconds(60); }

	UAnimSequence* PickClip(const USkeleton* Skeleton)
	{
		FString Path;
		if (FParse::Value(FCommandLine::Get(), TEXT("AniMantisHostSequencerClip="), Path) && !Path.IsEmpty())
		{
			return LoadObject<UAnimSequence>(nullptr, *Path);
		}
		if (!Skeleton) return nullptr;
		IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		TArray<FAssetData> Assets;
		Registry.GetAssetsByClass(UAnimSequence::StaticClass()->GetClassPathName(), Assets);
		const FString SkeletonPath = Skeleton->GetPathName();
		TArray<FAssetData> Matching;
		for (const FAssetData& Asset : Assets)
		{
			FString Tag;
			if (Asset.GetTagValue(TEXT("Skeleton"), Tag) && Tag.Contains(SkeletonPath)) Matching.Add(Asset);
		}
		Matching.Sort([](const FAssetData& A, const FAssetData& B) { return A.PackageName.LexicalLess(B.PackageName); });
		const FAssetData* Jump = Matching.FindByPredicate([](const FAssetData& A) { return A.AssetName.ToString().Contains(TEXT("Jump")); });
		const FAssetData* Chosen = Jump ? Jump : (Matching.IsEmpty() ? nullptr : &Matching[0]);
		return Chosen ? Cast<UAnimSequence>(Chosen->GetAsset()) : nullptr;
	}
}

using namespace FAniMantisHostSequencerSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisHostSequencerSpec, "AniMantisHost.Sequencer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TUniquePtr<FMapTestSpawner> Spawner;
	TWeakObjectPtr<APawn> Pawn;
	TWeakObjectPtr<UAniMantisGraphComponent> Component;
	TWeakObjectPtr<USkeletalMeshComponent> Mesh;
	TStrongObjectPtr<ULevelSequence> Sequence;
	TWeakObjectPtr<ULevelSequencePlayer> Player;
	double ShotStart = 0.0;
	float PeakSlotWeight = 0.f;
	uint64 SerialAfter = 0;
	int32 Frames = 0;

	BEFORE_EACH()
	{
		const FString Map = HostMap();
		ASSERT_THAT(IsTrue(FPackageName::DoesPackageExist(Map)));
		// A host's own Blueprint errors not caused by AniMantis, as HostAdoption.
		if (FParse::Param(FCommandLine::Get(), TEXT("AniMantisHostAllowBlueprintErrors")))
		{
			TestRunner->AddExpectedError(TEXT("Blueprint Runtime Error"), EAutomationExpectedErrorFlags::Contains, 0);
			TestRunner->AddExpectedError(TEXT("Accessed None"), EAutomationExpectedErrorFlags::Contains, 0);
		}
		Spawner = MakeUnique<FMapTestSpawner>(FPackageName::GetLongPackagePath(Map), FPackageName::GetShortName(Map));
		Spawner->AddWaitUntilLoadedCommand(TestRunner);
	}

	TEST_METHOD(SectionShowsOnTheAdoptedMeshAndTheGraphKeepsDriving)
	{
		TestCommandBuilder
			.StartWhen(TEXT("a player pawn"), [this] { Pawn = Spawner->FindFirstPlayerPawn(); return Pawn.IsValid(); }, Timeout())
			.Then(TEXT("adopt"), [this]
			{
				Spawner->GetWorld().GetSubsystem<UAniMantisAdoptionSubsystem>()->AdoptAll();
				TInlineComponentArray<UAniMantisGraphComponent*> Components(Pawn.Get());
				for (UAniMantisGraphComponent* Candidate : Components)
				{
					if (Candidate && Candidate->IsDrivingMesh() && Candidate->GetTargetMesh()->GetFName() == TEXT("CharacterMesh0"))
					{
						Component = Candidate;
						Mesh = Candidate->GetTargetMesh();
						Candidate->bPublishSnapshot = true;
					}
				}
				ASSERT_THAT(IsTrue(Component.IsValid(), TEXT("the player's CharacterMesh0 is adopted")));
			})
			.Until(TEXT("settled"), [this] { return ++Frames > 20; }, Timeout())
			.Then(TEXT("play a section in DefaultSlot"), [this]
			{
				const USkeleton* Skeleton = Mesh->GetSkeletalMeshAsset() ? Mesh->GetSkeletalMeshAsset()->GetSkeleton() : nullptr;
				UAnimSequence* Clip = PickClip(Skeleton);
				ASSERT_THAT(IsNotNull(Clip, TEXT("a clip of the mesh's skeleton (or -AniMantisHostSequencerClip=)")));
				AddInfo(FString::Printf(TEXT("clip %s on %s"), *Clip->GetPathName(), *GetNameSafe(Skeleton)));
				Sequence.Reset(NewObject<ULevelSequence>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), ULevelSequence::StaticClass(), TEXT("AniMantisHostShot"))));
				Sequence->Initialize();
				UMovieScene* MovieScene = Sequence->GetMovieScene();
				MovieScene->SetDisplayRate(FFrameRate(30, 1));
				const FFrameRate Tick = MovieScene->GetTickResolution();
				const double Seconds = FMath::Clamp(static_cast<double>(Clip->GetPlayLength()), 0.5, 1.5);
				MovieScene->SetPlaybackRange(FFrameNumber(0), Tick.AsFrameNumber(Seconds + 0.5).Value);
				const FGuid Guid = MovieScene->AddPossessable(TEXT("Player"), Pawn->GetClass());
				UMovieSceneSkeletalAnimationTrack* Track = MovieScene->AddTrack<UMovieSceneSkeletalAnimationTrack>(Guid);
				UMovieSceneSkeletalAnimationSection* Section = CastChecked<UMovieSceneSkeletalAnimationSection>(Track->CreateNewSection());
				Section->Params.Animation = Clip;
				Section->SetRange(TRange<FFrameNumber>(FFrameNumber(0), Tick.AsFrameNumber(Seconds)));
				Track->AddSection(*Section);
				FMovieSceneSequencePlaybackSettings Settings;
				ALevelSequenceActor* Actor = nullptr;
				Player = ULevelSequencePlayer::CreateLevelSequencePlayer(&Spawner->GetWorld(), Sequence.Get(), Settings, Actor);
				ASSERT_THAT(IsTrue(Player.IsValid() && Actor));
				Actor->SetBinding(UE::MovieScene::FRelativeObjectBindingID(Guid), { Pawn.Get() });
				Player->Play();
				ShotStart = FPlatformTime::Seconds();
			})
			.Until(TEXT("the shot plays"), [this]
			{
				if (const UAnimInstance* Instance = Mesh.IsValid() ? Mesh->GetAnimInstance() : nullptr)
				{
					PeakSlotWeight = FMath::Max(PeakSlotWeight, Instance->GetSlotNodeGlobalWeight(TEXT("DefaultSlot")));
				}
				return !Player.IsValid() || !Player->IsPlaying();
			}, Timeout())
			.Then(TEXT("shown"), [this]
			{
				AddInfo(FString::Printf(TEXT("peak DefaultSlot node weight %.2f"), PeakSlotWeight));
				ASSERT_THAT(IsTrue(PeakSlotWeight > 0.9f, TEXT("the graph plays the section (a DefaultSlot slot or a SlotAliases entry)")));
				if (Player.IsValid()) Player->Stop();
				ASSERT_THAT(IsTrue(Cast<UAniMantisAnimInstance>(Mesh->GetAnimInstance()) != nullptr, TEXT("the AniMantis instance still drives the mesh")));
				SerialAfter = Component->GetPublishedSnapshot() ? Component->GetPublishedSnapshot()->UpdateSerial : 0;
				Frames = 0;
			})
			.Until(TEXT("graph keeps updating"), [this] { return ++Frames > 15; }, Timeout())
			.Then(TEXT("updated"), [this]
			{
				const FAniMantisRuntimeSnapshot* Snapshot = Component.IsValid() ? Component->GetPublishedSnapshot() : nullptr;
				ASSERT_THAT(IsTrue(Snapshot && Snapshot->UpdateSerial > SerialAfter + 5, TEXT("the graph updates after the shot")));
			});
	}
};

#endif
