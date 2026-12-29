// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS && WITH_EDITOR

#include "AniMantisAdoptionSubsystem.h"
#include "AniMantisAnimInstance.h"
#include "AniMantisGraphComponent.h"
#include "AniMantisPairedAnimation.h"
#include "AIController.h"
#include "Components/MapTestSpawner.h"
#include "Components/SkeletalMeshComponent.h"
#include "CQTest.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "GameFramework/Character.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "AniMantisRuntimeSnapshot.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "AnimNotifyState_MotionWarping.h"
#include "MotionWarpingComponent.h"
#include "RootMotionModifier.h"
#include "GameMapsSettings.h"
#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"

namespace FAniMantisHostAdoptionSpecPrivate
{
	/** -AniMantisHostMap=<map> else the game default map. */
	FString HostMap()
	{
		FString Map = UGameMapsSettings::GetGameDefaultMap();
		FParse::Value(FCommandLine::Get(), TEXT("AniMantisHostMap="), Map);
		return FPackageName::ObjectPathToPackageName(Map);
	}

	FTimespan Timeout()
	{
		int32 Seconds = 60;
		FParse::Value(FCommandLine::Get(), TEXT("AniMantisHostTimeout="), Seconds);
		return FTimespan::FromSeconds(Seconds);
	}

	/** -AniMantisHostCrowd=<n>: also spawn n copies of the player's class and require every one to be adopted. */
	int32 CrowdSize()
	{
		int32 Count = 0;
		FParse::Value(FCommandLine::Get(), TEXT("AniMantisHostCrowd="), Count);
		return FMath::Clamp(Count, 0, 256);
	}

	/** -AniMantisHostGraph=<project-relative xml>: after adoption, every adopted CharacterMesh0 switches to this graph. */
	int32 ApplyGraphOverride(UWorld& World)
	{
		FString Graph;
		if (!FParse::Value(FCommandLine::Get(), TEXT("AniMantisHostGraph="), Graph) || Graph.IsEmpty())
		{
			return -1;
		}
		int32 Switched = 0;
		for (TActorIterator<APawn> It(&World); It; ++It)
		{
			TInlineComponentArray<UAniMantisGraphComponent*> Components(*It);
			for (UAniMantisGraphComponent* Component : Components)
			{
				if (Component && Component->IsDrivingMesh() && Component->GetTargetMesh()->GetFName() == TEXT("CharacterMesh0")
					&& Component->UseGraph(Graph))
				{
					++Switched;
				}
			}
		}
		return Switched;
	}

	TArray<UAniMantisGraphComponent*> Driving(const AActor* Actor)
	{
		TArray<UAniMantisGraphComponent*> Out;
		if (Actor)
		{
			TInlineComponentArray<UAniMantisGraphComponent*> Components(Actor);
			for (UAniMantisGraphComponent* Component : Components)
			{
				if (Component && Component->IsDrivingMesh())
				{
					Out.Add(Component);
				}
			}
		}
		return Out;
	}
}

using namespace FAniMantisHostAdoptionSpecPrivate;

/** Drop-in check on a real host map in PIE with the host's adoption rules; opt in with the AniMantisHost. filter. */
TEST_CLASS_WITH_FLAGS(FAniMantisHostAdoptionSpec, "AniMantisHost.Adoption",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TUniquePtr<FMapTestSpawner> Spawner;
	TWeakObjectPtr<APawn> Pawn;
	TArray<TWeakObjectPtr<UAniMantisGraphComponent>> Components;
	TArray<TWeakObjectPtr<USkeletalMeshComponent>> Meshes;
	uint64 Mark = 0;

	BEFORE_EACH()
	{
		const FString Map = HostMap();
		ASSERT_THAT(IsTrue(FPackageName::DoesPackageExist(Map)));
		if (FParse::Param(FCommandLine::Get(), TEXT("AniMantisHostAllowBlueprintErrors")))
		{
			TestRunner->AddExpectedError(TEXT("Blueprint Runtime Error"), EAutomationExpectedErrorFlags::Contains, 0);
		}
		// A map's own error not caused by AniMantis (e.g. TwinStick NPC state trees in automation PIE): it must occur.
		FString Expected;
		if (FParse::Value(FCommandLine::Get(), TEXT("AniMantisHostExpectedError="), Expected) && !Expected.IsEmpty())
		{
			TestRunner->AddExpectedError(Expected, EAutomationExpectedErrorFlags::Contains, 0);
		}
		Spawner = MakeUnique<FMapTestSpawner>(FPackageName::GetLongPackagePath(Map), FPackageName::GetShortName(Map));
		Spawner->AddWaitUntilLoadedCommand(TestRunner);
	}

	UAniMantisAdoptionSubsystem* Adoption() { return Spawner->GetWorld().GetSubsystem<UAniMantisAdoptionSubsystem>(); }

	uint64 MinSerial() const
	{
		uint64 Min = TNumericLimits<uint64>::Max();
		for (const TWeakObjectPtr<UAniMantisGraphComponent>& Component : Components)
		{
			const FAniMantisRuntimeSnapshot* Snapshot = Component.IsValid() ? Component->GetPublishedSnapshot() : nullptr;
			Min = FMath::Min(Min, Snapshot ? Snapshot->UpdateSerial : 0);
		}
		return Components.IsEmpty() ? 0 : Min;
	}

	/** Frames the crowd measurement still has to run, its start time, and the collected results. */
	int32 FramesLeft = 0;
	double PhaseStart = 0.0;
	FString PerfSummary;
	TWeakObjectPtr<UAniMantisGraphComponent> CrowdProbe;
	float SavedMaxFps = 0.f;
	bool bSavedSmooth = false;

	static int32 PerfCrowd()
	{
		int32 Count = 0;
		FParse::Value(FCommandLine::Get(), TEXT("AniMantisHostPerf="), Count);
		return FMath::Clamp(Count, 0, 512);
	}

	void StartPhase()
	{
		FramesLeft = 120;
		PhaseStart = 0.0;
	}

	/** Polled once per frame: skip 30 warm-up frames, then time 120. */
	bool PhaseDone(const TCHAR* Name)
	{
		if (PhaseStart == 0.0)
		{
			if (--FramesLeft > 90)
			{
				return false;
			}
			FramesLeft = 120;
			PhaseStart = FPlatformTime::Seconds();
			return false;
		}
		if (--FramesLeft > 0)
		{
			return false;
		}
		const double Millis = (FPlatformTime::Seconds() - PhaseStart) * 1000.0 / 120.0;
		const FAniMantisRuntimeSnapshot* Snapshot = CrowdProbe.IsValid() ? CrowdProbe->GetPublishedSnapshot() : nullptr;
		PerfSummary += FString::Printf(TEXT("%s: %.2f ms/frame%s\n"), Name, Millis,
			Snapshot ? (Snapshot->bWorkerUpdate ? TEXT(" (AniMantis on worker threads)") : TEXT(" (AniMantis on the game thread)")) : TEXT(""));
		return true;
	}

	/**
	 * Opt-in (-AniMantisHostPerf=<n>): frame time of the real engine path (mesh ticks dispatching update + evaluation
	 * to the task graph) with n wandering copies of the player's class: AnimBlueprints vs AniMantis, parallel
	 * animation as the process runs it. Writes Saved/AniMantis/perf_pie_<mode>.txt.
	 */
	TEST_METHOD(CrowdFrameTimeParallelAndGameThread)
	{
		const int32 Crowd = PerfCrowd();
		if (Crowd == 0)
		{
			TestCommandBuilder.Do([this] { AddInfo(TEXT("skipped: pass -AniMantisHostPerf=<crowd size>")); });
			return;
		}
		// The parallel mode is the process's (set it at startup with -DPCVars=a.ParallelAnimUpdate=0,a.ParallelAnimEvaluation=0),
		// so each run measures one mode from a clean start.
		const bool bParallel = IConsoleManager::Get().FindConsoleVariable(TEXT("a.ParallelAnimUpdate"))->GetInt() != 0
			&& IConsoleManager::Get().FindConsoleVariable(TEXT("a.ParallelAnimEvaluation"))->GetInt() != 0;
		TestCommandBuilder
			.StartWhen(TEXT("a player pawn"), [this] { Pawn = Spawner->FindFirstPlayerPawn(); return Pawn.IsValid(); }, Timeout())
			.Then(TEXT("AnimBlueprint crowd"), [this, Crowd]
			{
				// The editor caps PIE at its frame rate limit; measure uncapped.
				if (IConsoleVariable* MaxFps = IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS")))
				{
					SavedMaxFps = MaxFps->GetFloat();
					MaxFps->Set(0.f, ECVF_SetByCode);
				}
				bSavedSmooth = GEngine->bSmoothFrameRate;
				GEngine->bSmoothFrameRate = false;
				Adoption()->ReleaseAll();
				Adoption()->SpawnCrowd(Pawn->GetClass(), Pawn->GetActorLocation(), Crowd, false);
				StartPhase();
			})
			.Until(TEXT("ABP"), [this] { return PhaseDone(TEXT("AnimBlueprint")); }, Timeout())
			.Then(TEXT("adopt the crowd"), [this]
			{
				Adoption()->AdoptAll();
				ApplyGraphOverride(Spawner->GetWorld());
				for (TActorIterator<APawn> It(&Spawner->GetWorld()); It; ++It)
				{
					if (*It != Pawn.Get() && !Driving(*It).IsEmpty())
					{
						CrowdProbe = Driving(*It)[0];
						break;
					}
				}
				ASSERT_THAT(IsTrue(CrowdProbe.IsValid(), TEXT("the crowd was adopted")));
				StartPhase();
			})
			.Until(TEXT("AniMantis"), [this] { return PhaseDone(TEXT("AniMantis")); }, Timeout())
			.Then(TEXT("report"), [this, Crowd, bParallel]
			{
				ASSERT_THAT(IsTrue(CrowdProbe.IsValid() && CrowdProbe->GetPublishedSnapshot()->bWorkerUpdate == bParallel,
					TEXT("AniMantis graphs update on worker threads exactly when parallel animation is on")));
				if (IConsoleVariable* MaxFps = IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS")))
				{
					MaxFps->Set(SavedMaxFps, ECVF_SetByCode);
				}
				GEngine->bSmoothFrameRate = bSavedSmooth;
				Adoption()->SpawnCrowd(nullptr, FVector::ZeroVector, 0, false);
				const FString Text = FString::Printf(TEXT("crowd %d + player on %s, parallel animation %s\n%s"), Crowd, *HostMap(),
					bParallel ? TEXT("on") : TEXT("off"), *PerfSummary);
				AddInfo(Text);
				FFileHelper::SaveStringToFile(Text, *(FPaths::ProjectSavedDir() / (bParallel ? TEXT("AniMantis/perf_pie_parallel.txt") : TEXT("AniMantis/perf_pie_gamethread.txt"))));
			});
	}

	float PeakOffset = 0.f;
	float LastOffset = 0.f;
	bool bSawTurn = false;
	int32 TurnFrames = 0;

	/**
	 * Opt-in (-AniMantisHostTurn=<root yaw offset input id>): with the player standing, turning the view 80 degrees turns
	 * a pawn that follows its controller; the offset builds up, a Turn* state plays, and the turn clip's curves consume
	 * the offset again.
	 */
	TEST_METHOD(TurnInPlaceConsumesTheOffset)
	{
		FString TurnInput;
		FParse::Value(FCommandLine::Get(), TEXT("AniMantisHostTurn="), TurnInput);
		if (TurnInput.IsEmpty())
		{
			TestCommandBuilder.Do([this] { AddInfo(TEXT("skipped: pass -AniMantisHostTurn=<root yaw offset input id>")); });
			return;
		}
		TestCommandBuilder
			.StartWhen(TEXT("a player pawn"), [this] { Pawn = Spawner->FindFirstPlayerPawn(); return Pawn.IsValid(); }, Timeout())
			.Then(TEXT("adopt"), [this]
			{
				Adoption()->AdoptAll();
				ApplyGraphOverride(Spawner->GetWorld());
				for (UAniMantisGraphComponent* Component : Driving(Pawn.Get()))
				{
					if (Component->GetTargetMesh()->GetFName() == TEXT("CharacterMesh0"))
					{
						Component->bPublishSnapshot = true;
						Components.Add(Component);
					}
				}
				ASSERT_THAT(AreEqual(1, Components.Num()));
			})
			.Until(TEXT("settled"), [this] { return MinSerial() >= 30; }, Timeout())
			.Then(TEXT("turn the view"), [this]
			{
				APlayerController* Controller = Cast<APlayerController>(Pawn->GetController());
				ASSERT_THAT(IsNotNull(Controller));
				FRotator Rotation = Controller->GetControlRotation();
				Rotation.Yaw += 80.0;
				Controller->SetControlRotation(Rotation);
			})
			.Until(TEXT("a turn plays and consumes the offset"), [this, TurnInput]
			{
				const FAniMantisRuntimeSnapshot* Snapshot = Components[0].IsValid() ? Components[0]->GetPublishedSnapshot() : nullptr;
				if (!Snapshot || !Snapshot->bFull)
				{
					return false;
				}
				for (const FAniMantisRuntimeInput& Input : Snapshot->Inputs)
				{
					if (Input.Id == FName(*TurnInput))
					{
						LastOffset = Input.Value;
						PeakOffset = FMath::Max(PeakOffset, FMath::Abs(Input.Value));
					}
				}
				FString States;
				for (const FAniMantisRuntimeMachine& Machine : Snapshot->Machines)
				{
					bSawTurn |= Machine.State.ToString().StartsWith(TEXT("Turn"));
					States += FString::Printf(TEXT(" %s=%s"), *Machine.NodeId.ToString(), *Machine.State.ToString());
				}
				if (++TurnFrames % 30 == 0)
				{
					const AController* Controller = Pawn.IsValid() ? Pawn->GetController() : nullptr;
					AddInfo(FString::Printf(TEXT("offset %.1f (peak %.1f), actor yaw %.1f, control yaw %.1f,%s"), LastOffset, PeakOffset,
						Pawn.IsValid() ? Pawn->GetActorRotation().Yaw : 0.0, Controller ? Controller->GetControlRotation().Yaw : 0.0, *States));
				}
				return bSawTurn && PeakOffset > 45.f && FMath::Abs(LastOffset) < 25.f;
			}, Timeout())
			.Then(TEXT("report"), [this]
			{
				AddInfo(FString::Printf(TEXT("root yaw offset peaked at %.1f, a turn state played, offset now %.1f"), PeakOffset, LastOffset));
			});
	}

	FVector UnarmedHand = FVector::ZeroVector;
	int32 LayerFrames = 0;

	/**
	 * Opt-in (-AniMantisHostLayers=<locomotion graph>,<aim graph>, with a graph that has Locomotion and Aim layers):
	 * equipping a weapon - its locomotion and aim offset linked into the running
	 * graph's layers (LinkAnimClassLayers) - changes the pose and the layers' machines run.
	 */
	TEST_METHOD(WeaponLayersLinkIntoTheRunningGraph)
	{
		FString Arg;
		FParse::Value(FCommandLine::Get(), TEXT("AniMantisHostLayers="), Arg, false);
		FString LocomotionGraph;
		FString AimGraph;
		if (!Arg.Split(TEXT(","), &LocomotionGraph, &AimGraph))
		{
			TestCommandBuilder.Do([this] { AddInfo(TEXT("skipped: pass -AniMantisHostLayers=<locomotion graph>,<aim graph>")); });
			return;
		}
		auto Hand = [this]
		{
			const USkeletalMeshComponent* Mesh = Components[0].IsValid() ? Components[0]->GetTargetMesh() : nullptr;
			return Mesh ? Mesh->GetBoneLocation(TEXT("hand_r"), EBoneSpaces::ComponentSpace) : FVector::ZeroVector;
		};
		TestCommandBuilder
			.StartWhen(TEXT("a player pawn"), [this] { Pawn = Spawner->FindFirstPlayerPawn(); return Pawn.IsValid(); }, Timeout())
			.Then(TEXT("adopt"), [this]
			{
				Adoption()->AdoptAll();
				ApplyGraphOverride(Spawner->GetWorld());
				for (UAniMantisGraphComponent* Component : Driving(Pawn.Get()))
				{
					if (Component->GetTargetMesh()->GetFName() == TEXT("CharacterMesh0"))
					{
						Component->bPublishSnapshot = true;
						Components.Add(Component);
					}
				}
				ASSERT_THAT(AreEqual(1, Components.Num()));
				ASSERT_THAT(IsFalse(Components[0]->GetLinkedLayer(TEXT("Locomotion")).IsEmpty(), TEXT("the graph has a Locomotion layer with a default graph")));
				// Nothing renders in an automation run: make the mesh evaluate its pose anyway, so the hand can be compared.
				Components[0]->GetTargetMesh()->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
			})
			.Until(TEXT("settled"), [this] { return MinSerial() >= 30; }, Timeout())
			.Then(TEXT("equip"), [this, Hand, LocomotionGraph, AimGraph]
			{
				UnarmedHand = Hand();
				UAniMantisGraphComponent* Component = Components[0].Get();
				auto Why = [Component] { return Component->GetLastDiagnostics().Items.Num() ? Component->GetLastDiagnostics().Items[0].ToString() : FString(); };
				ASSERT_THAT(IsTrue(Component->LinkLayer(TEXT("Locomotion"), LocomotionGraph), Why()));
				ASSERT_THAT(IsTrue(Component->LinkLayer(TEXT("Aim"), AimGraph), Why()));
			})
			.Until(TEXT("the weapon's layers run"), [this] { return ++LayerFrames >= 45; }, Timeout())
			.Then(TEXT("check"), [this, Hand, LocomotionGraph, AimGraph]
			{
				const FAniMantisRuntimeSnapshot* Snapshot = Components[0]->GetPublishedSnapshot();
				ASSERT_THAT(IsNotNull(Snapshot));
				FString Layers;
				for (const FAniMantisRuntimeLayer& Layer : Snapshot->Layers)
				{
					Layers += FString::Printf(TEXT(" %s=%s"), *Layer.LayerId.ToString(), *Layer.Graph);
				}
				FString States;
				for (const FAniMantisRuntimeMachine& Machine : Snapshot->Machines)
				{
					States += FString::Printf(TEXT(" %s=%s"), *Machine.NodeId.ToString(), *Machine.State.ToString());
				}
				const double Moved = FVector::Dist(UnarmedHand, Hand());
				AddInfo(FString::Printf(TEXT("layers:%s; machines:%s; hand_r moved %.1f cm from the unarmed pose"), *Layers, *States, Moved));
				ASSERT_THAT(IsTrue(Components[0]->GetLinkedLayer(TEXT("Locomotion")).EndsWith(FPaths::GetCleanFilename(LocomotionGraph))));
				ASSERT_THAT(IsTrue(Components[0]->GetLinkedLayer(TEXT("Aim")).EndsWith(FPaths::GetCleanFilename(AimGraph))));
				ASSERT_THAT(IsTrue(Components[0]->GetCurrentState(TEXT("Locomotion.Main")) != NAME_None, TEXT("the weapon's machines run")));
				ASSERT_THAT(IsTrue(Moved > 5.0, TEXT("the weapon's idle and aim offset move the hand")));
			});
	}

	TWeakObjectPtr<UAnimMontage> WarpMontage;
	FVector WarpTarget = FVector::ZeroVector;
	FVector WarpStart = FVector::ZeroVector;
	double WarpEnd = 0.0;

	/**
	 * Opt-in (-AniMantisHostWarp=<montage object path with a motion warping window>): the stock MotionWarping component
	 * warps a root motion montage played through an AniMantis graph's slot onto its target, as under an AnimBlueprint.
	 */
	TEST_METHOD(MontageMotionWarpingReachesTheTarget)
	{
		FString MontagePath;
		FParse::Value(FCommandLine::Get(), TEXT("AniMantisHostWarp="), MontagePath);
		if (MontagePath.IsEmpty())
		{
			TestCommandBuilder.Do([this] { AddInfo(TEXT("skipped: pass -AniMantisHostWarp=<montage with a motion warping window>")); });
			return;
		}
		TestCommandBuilder
			.StartWhen(TEXT("a player pawn"), [this] { Pawn = Spawner->FindFirstPlayerPawn(); return Pawn.IsValid(); }, Timeout())
			.Then(TEXT("adopt"), [this]
			{
				Adoption()->AdoptAll();
				ApplyGraphOverride(Spawner->GetWorld());
				for (UAniMantisGraphComponent* Component : Driving(Pawn.Get()))
				{
					if (Component->GetTargetMesh()->GetFName() == TEXT("CharacterMesh0"))
					{
						Components.Add(Component);
					}
				}
				ASSERT_THAT(AreEqual(1, Components.Num()));
			})
			.Until(TEXT("settled"), [this] { return MinSerial() >= 30; }, Timeout())
			.Then(TEXT("play the montage at a warp target"), [this, MontagePath]
			{
				UAnimMontage* Montage = LoadObject<UAnimMontage>(nullptr, *MontagePath);
				ASSERT_THAT(IsNotNull(Montage, MontagePath));
				FName TargetName;
				for (const FAnimNotifyEvent& Notify : Montage->Notifies)
				{
					const UAnimNotifyState_MotionWarping* Warping = Cast<UAnimNotifyState_MotionWarping>(Notify.NotifyStateClass);
					const URootMotionModifier_Warp* Modifier = Warping ? Cast<URootMotionModifier_Warp>(Warping->RootMotionModifier) : nullptr;
					TargetName = Modifier ? Modifier->WarpTargetName : TargetName;
				}
				ASSERT_THAT(IsFalse(TargetName.IsNone(), TEXT("the montage has a motion warping window")));
				UMotionWarpingComponent* Warping = Pawn->FindComponentByClass<UMotionWarpingComponent>();
				if (!Warping)
				{
					Warping = NewObject<UMotionWarpingComponent>(Pawn.Get());
					Pawn->AddInstanceComponent(Warping);
					Warping->RegisterComponent();
				}
				WarpStart = Pawn->GetActorLocation();
				WarpTarget = WarpStart + Pawn->GetActorForwardVector() * 150.0 + Pawn->GetActorRightVector() * 60.0;
				Warping->AddOrUpdateWarpTargetFromLocationAndRotation(TargetName, WarpTarget, Pawn->GetActorRotation());
				UAnimInstance* Instance = Components[0]->GetTargetMesh()->GetAnimInstance();
				ASSERT_THAT(IsTrue(Instance && Instance->Montage_Play(Montage) > 0.f, TEXT("the montage plays on the AniMantis instance")));
				WarpMontage = Montage;
				WarpEnd = FPlatformTime::Seconds() + Montage->GetPlayLength() + 0.5;
				AddInfo(FString::Printf(TEXT("warp target '%s' at %s, %.2f s montage"), *TargetName.ToString(), *WarpTarget.ToCompactString(), Montage->GetPlayLength()));
			})
			.Until(TEXT("the montage ends"), [this] { return FPlatformTime::Seconds() > WarpEnd; }, Timeout())
			.Then(TEXT("the pawn stands at the target"), [this]
			{
				const FVector End = Pawn->GetActorLocation();
				const double Miss = FVector::Dist2D(End, WarpTarget);
				AddInfo(FString::Printf(TEXT("moved %.1f cm, ends %.1f cm from the warp target"), FVector::Dist2D(End, WarpStart), Miss));
				ASSERT_THAT(IsTrue(Miss < 30.0, TEXT("motion warping put the root on its target")));
			});
	}

	TWeakObjectPtr<APawn> PairFollower;
	TWeakObjectPtr<UAnimMontage> PairLeaderMontage;
	TWeakObjectPtr<UAnimMontage> PairFollowerMontage;
	FTransform PairPlace;
	float PairMaxDrift = 0.f;
	int32 PairFrames = 0;

	/**
	 * Opt-in (-AniMantisHostPair=<leader montage>,<follower montage>): UAniMantisPairedAnimation plays a leader and a
	 * follower montage on two AniMantis characters; the follower reaches its place in front of the leader (through its
	 * motion warping window when it has one) and its montage time stays on the leader's.
	 */
	TEST_METHOD(PairedMontagesStayInSyncAndAligned)
	{
		FString Arg;
		FParse::Value(FCommandLine::Get(), TEXT("AniMantisHostPair="), Arg, false);
		FString LeaderPath;
		FString FollowerPath;
		if (!Arg.Split(TEXT(","), &LeaderPath, &FollowerPath))
		{
			TestCommandBuilder.Do([this] { AddInfo(TEXT("skipped: pass -AniMantisHostPair=<leader montage>,<follower montage>")); });
			return;
		}
		TestCommandBuilder
			.StartWhen(TEXT("a player pawn"), [this] { Pawn = Spawner->FindFirstPlayerPawn(); return Pawn.IsValid(); }, Timeout())
			.Then(TEXT("adopt the player and a follower"), [this]
			{
				UWorld& World = Spawner->GetWorld();
				const FTransform Spawn(Pawn->GetActorRotation(), Pawn->GetActorLocation() + Pawn->GetActorRightVector() * 300.0);
				APawn* Follower = World.SpawnActorDeferred<APawn>(Pawn->GetClass(), Spawn, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn);
				ASSERT_THAT(IsNotNull(Follower));
				Follower->AIControllerClass = AAIController::StaticClass();
				Follower->FinishSpawning(Spawn);
				if (!Follower->GetController())
				{
					Follower->SpawnDefaultController();
				}
				PairFollower = Follower;
				Adoption()->AdoptAll();
				ApplyGraphOverride(World);
				for (APawn* Each : {Pawn.Get(), Follower})
				{
					for (UAniMantisGraphComponent* Component : Driving(Each))
					{
						if (Component->GetTargetMesh()->GetFName() == TEXT("CharacterMesh0"))
						{
							Components.Add(Component);
						}
					}
				}
				ASSERT_THAT(AreEqual(2, Components.Num()));
			})
			.Until(TEXT("settled"), [this] { return MinSerial() >= 30; }, Timeout())
			.Then(TEXT("play the pair"), [this, LeaderPath, FollowerPath]
			{
				UAnimMontage* LeaderMontage = LoadObject<UAnimMontage>(nullptr, *LeaderPath);
				UAnimMontage* FollowerMontage = LoadObject<UAnimMontage>(nullptr, *FollowerPath);
				ASSERT_THAT(IsTrue(LeaderMontage && FollowerMontage, TEXT("both montages load")));
				FName FollowerWarpTarget;
				for (const FAnimNotifyEvent& Notify : FollowerMontage->Notifies)
				{
					const UAnimNotifyState_MotionWarping* Warping = Cast<UAnimNotifyState_MotionWarping>(Notify.NotifyStateClass);
					const URootMotionModifier_Warp* Modifier = Warping ? Cast<URootMotionModifier_Warp>(Warping->RootMotionModifier) : nullptr;
					FollowerWarpTarget = Modifier ? Modifier->WarpTargetName : FollowerWarpTarget;
				}
				// The follower faces the leader from 150 cm in front of it.
				const FTransform Offset(FRotator(0.0, 180.0, 0.0), FVector(150.0, 0.0, 0.0));
				PairPlace = Offset * Pawn->GetActorTransform();
				ASSERT_THAT(IsTrue(UAniMantisPairedAnimation::PlayPaired(Cast<ACharacter>(Pawn.Get()), LeaderMontage, Cast<ACharacter>(PairFollower.Get()),
					FollowerMontage, Offset, FollowerWarpTarget), TEXT("the pair plays")));
				PairLeaderMontage = LeaderMontage;
				PairFollowerMontage = FollowerMontage;
				WarpEnd = FPlatformTime::Seconds() + FMath::Min(LeaderMontage->GetPlayLength(), FollowerMontage->GetPlayLength()) + 0.3;
				AddInfo(FString::Printf(TEXT("leader %s, follower %s, warp target '%s'"), *LeaderMontage->GetName(), *FollowerMontage->GetName(), *FollowerWarpTarget.ToString()));
			})
			.Until(TEXT("the pair ends"), [this]
			{
				const UAnimInstance* Leader = Components[0].IsValid() ? Components[0]->GetTargetMesh()->GetAnimInstance() : nullptr;
				const UAnimInstance* Follower = Components[1].IsValid() ? Components[1]->GetTargetMesh()->GetAnimInstance() : nullptr;
				if (Leader && Follower && Leader->Montage_IsPlaying(PairLeaderMontage.Get()) && Follower->Montage_IsPlaying(PairFollowerMontage.Get()) && ++PairFrames > 3)
				{
					PairMaxDrift = FMath::Max(PairMaxDrift, FMath::Abs(Leader->Montage_GetPosition(PairLeaderMontage.Get()) - Follower->Montage_GetPosition(PairFollowerMontage.Get())));
				}
				return FPlatformTime::Seconds() > WarpEnd;
			}, Timeout())
			.Then(TEXT("aligned and in sync"), [this]
			{
				const double Miss = FVector::Dist2D(PairFollower->GetActorLocation(), PairPlace.GetLocation());
				AddInfo(FString::Printf(TEXT("%d paired frames, largest montage time difference %.3f s; follower ends %.1f cm from its place"), PairFrames, PairMaxDrift, Miss));
				ASSERT_THAT(IsTrue(PairFrames > 10 && PairMaxDrift < 0.05f, TEXT("the follower's montage stays on the leader's time")));
				ASSERT_THAT(IsTrue(Miss < 30.0, TEXT("the follower reaches its place")));
			});
	}

	/** PIE ends while AniMantis still drives the player and a crowd (the auto-adopt case): teardown must not hang. */
	TEST_METHOD(EndsPlayWhileAdopted)
	{
		TestCommandBuilder
			.StartWhen(TEXT("a player pawn"), [this] { Pawn = Spawner->FindFirstPlayerPawn(); return Pawn.IsValid(); }, Timeout())
			.Then(TEXT("adopt"), [this]
			{
				Adoption()->AdoptAll();
				Adoption()->SpawnCrowd(Pawn->GetClass(), Pawn->GetActorLocation(), FMath::Max(CrowdSize(), 1), true);
				for (UAniMantisGraphComponent* Component : Driving(Pawn.Get()))
				{
					Components.Add(Component);
				}
				ASSERT_THAT(IsTrue(Components.Num() > 0));
			})
			.Until(TEXT("ten updates"), [this] { return MinSerial() >= 10; }, Timeout())
			.Then(TEXT("leave it adopted"), [this] { AddInfo(TEXT("PIE ends with AniMantis active")); });
	}

	TEST_METHOD(PlayerMeshesRunOnTheirGraphsAndRelease)
	{
		TestCommandBuilder
			.StartWhen(TEXT("a player pawn"), [this] { Pawn = Spawner->FindFirstPlayerPawn(); return Pawn.IsValid(); }, Timeout())
			.Then(TEXT("adopt"), [this]
			{
				Adoption()->AdoptAll();
				// A camera-only player (strategy variants) drives no mesh: check the first adopted pawn instead.
				if (Driving(Pawn.Get()).IsEmpty())
				{
					for (TActorIterator<APawn> It(&Spawner->GetWorld()); It; ++It)
					{
						if (!Driving(*It).IsEmpty())
						{
							AddInfo(FString::Printf(TEXT("the player pawn %s has no adopted mesh; checking %s"), *Pawn->GetClass()->GetName(), *It->GetName()));
							Pawn = *It;
							break;
						}
					}
				}
				if (const int32 Switched = ApplyGraphOverride(Spawner->GetWorld()); Switched >= 0)
				{
					AddInfo(FString::Printf(TEXT("graph override: %d meshes switched"), Switched));
					ASSERT_THAT(IsTrue(Switched > 0, TEXT("the -AniMantisHostGraph graph activated")));
				}
				for (UAniMantisGraphComponent* Component : Driving(Pawn.Get()))
				{
					Components.Add(Component);
					Meshes.Add(Component->GetTargetMesh());
					AddInfo(FString::Printf(TEXT("%s.%s runs %s"), *Pawn->GetClass()->GetName(), *GetNameSafe(Component->GetTargetMesh()), *Component->GetSourcePath()));
				}
				ASSERT_THAT(IsTrue(Components.Num() > 0, TEXT("no adoption rule matched the player pawn's meshes")));
				const int32 Crowd = CrowdSize();
				if (Crowd > 0)
				{
					ASSERT_THAT(AreEqual(Crowd, Adoption()->SpawnCrowd(Pawn->GetClass(), Pawn->GetActorLocation(), Crowd, true)));
					ApplyGraphOverride(Spawner->GetWorld());
				}
			})
			.Until(TEXT("ten updates"), [this] { return MinSerial() >= 10; }, Timeout())
			.Then(TEXT("states and pose"), [this]
			{
				for (const TWeakObjectPtr<UAniMantisGraphComponent>& Component : Components)
				{
					ASSERT_THAT(IsTrue(Component.IsValid() && Component->IsDrivingMesh()));
					const FAniMantisRuntimeSnapshot* Snapshot = Component->GetPublishedSnapshot();
					FString States;
					for (const FAniMantisRuntimeMachine& Machine : Snapshot->Machines)
					{
						ASSERT_THAT(IsFalse(Machine.State.IsNone()));
						States += FString::Printf(TEXT(" %s=%s"), *Machine.NodeId.ToString(), *Machine.State.ToString());
					}
					for (const FAniMantisRuntimeMatch& Match : Snapshot->Matches)
					{
						States += FString::Printf(TEXT(" %s plays %s"), *Match.NodeId.ToString(), *Match.Asset.ToString());
					}
					const USkeletalMeshComponent* Mesh = Component->GetTargetMesh();
					for (int32 Bone = 0; Bone < Mesh->GetNumBones(); ++Bone)
					{
						ASSERT_THAT(IsFalse(Mesh->GetBoneTransform(Bone).ContainsNaN()));
					}
					AddInfo(FString::Printf(TEXT("%s: %llu updates;%s"), *Mesh->GetName(), Snapshot->UpdateSerial, *States));
				}
				if (CrowdSize() > 0)
				{
					AddInfo(FString::Printf(TEXT("crowd %d, %d meshes adopted in the world"), Adoption()->GetCrowdSize(), Adoption()->GetAdoptedCount()));
					ASSERT_THAT(IsTrue(Adoption()->GetAdoptedCount() >= Components.Num() + CrowdSize()));
					Adoption()->SpawnCrowd(nullptr, FVector::ZeroVector, 0, false);
				}
				ASSERT_THAT(AreEqual(0, Adoption()->GetFailedCount()));
				// Release hands back only what adoption created: a graph component the host authored on its own
				// Blueprint (a game that ships on AniMantis) keeps driving its mesh.
				TArray<TWeakObjectPtr<USkeletalMeshComponent>> AdoptedMeshes;
				for (int32 Index = 0; Index < Components.Num(); ++Index)
				{
					if (Adoption()->IsAdoptionComponent(Components[Index].Get()))
					{
						AdoptedMeshes.Add(Meshes[Index]);
					}
				}
				AddInfo(FString::Printf(TEXT("%d of %d driving components came from adoption"), AdoptedMeshes.Num(), Components.Num()));
				Adoption()->ReleaseAll();
				for (const TWeakObjectPtr<USkeletalMeshComponent>& Mesh : AdoptedMeshes)
				{
					ASSERT_THAT(IsTrue(Mesh.IsValid() && Mesh->GetAnimClass() != UAniMantisAnimInstance::StaticClass()));
				}
			});
	}
};

#endif
