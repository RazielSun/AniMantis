// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS && WITH_EDITOR

#include "AIController.h"
#include "AniMantisGraphComponent.h"
#include "AniMantisRuntimeSnapshot.h"
#include "Components/CapsuleComponent.h"
#include "Components/MapTestSpawner.h"
#include "Components/SkeletalMeshComponent.h"
#include "CQTest.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameMapsSettings.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Navigation/PathFollowingComponent.h"
#include "NavigationPath.h"
#include "NavigationSystem.h"

/*
 * M3 on a host map with a navigation mesh, in PIE: an AI-controlled mannequin on a motion_matching graph with
 * trajectory="path" walks a real navigation path (AAIController::MoveToLocation, UPathFollowingComponent). The predicted
 * trajectory must lie on the navigation path, bend before the path's first corner and stop on the goal.
 * Opt in: -AniMantisHostMap=<map with a nav mesh> (in the Third Person template: /Game/Variant_Combat/Lvl_Combat),
 * -AniMantisHostPathDatabase=<pose search database> (default /Game/AniMantis/MotionMatching/PSD_Unarmed.PSD_Unarmed),
 * -AniMantisHostPathMesh=<skeletal mesh of the database's skeleton> (default the template SKM_Manny_Simple).
 * Without a navigation mesh, database or a reachable goal it reports "skipped" and passes.
 */
namespace FAniMantisHostPathTrajectorySpecPrivate
{
	FString HostMap()
	{
		FString Map = UGameMapsSettings::GetGameDefaultMap();
		FParse::Value(FCommandLine::Get(), TEXT("AniMantisHostMap="), Map);
		return FPackageName::ObjectPathToPackageName(Map);
	}

	FString DatabasePath()
	{
		FString Path = TEXT("/Game/AniMantis/MotionMatching/PSD_Unarmed.PSD_Unarmed");
		FParse::Value(FCommandLine::Get(), TEXT("AniMantisHostPathDatabase="), Path);
		return Path;
	}

	FString MeshPath()
	{
		FString Path = TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple");
		FParse::Value(FCommandLine::Get(), TEXT("AniMantisHostPathMesh="), Path);
		return Path;
	}

	FTimespan Timeout() { return FTimespan::FromSeconds(60); }

	/** 2D distance from P to the polyline Points. */
	double DistanceToPolyline(const FVector& P, const TArray<FVector>& Points)
	{
		double Best = TNumericLimits<double>::Max();
		for (int32 Index = 1; Index < Points.Num(); ++Index)
		{
			const FVector A(Points[Index - 1].X, Points[Index - 1].Y, 0.0);
			const FVector B(Points[Index].X, Points[Index].Y, 0.0);
			Best = FMath::Min(Best, FMath::PointDistToSegment(FVector(P.X, P.Y, 0.0), A, B));
		}
		return Best;
	}

	/** Remaining 2D length of the path from P (on segment Segment, which ends at Points[Segment + 1]). */
	double Remaining(const FVector& P, const TArray<FVector>& Points, const int32 NextIndex)
	{
		double Length = 0.0;
		FVector From = P;
		for (int32 Index = FMath::Max(NextIndex, 1); Index < Points.Num(); ++Index)
		{
			Length += FVector::Dist2D(From, Points[Index]);
			From = Points[Index];
		}
		return Length;
	}
}

using namespace FAniMantisHostPathTrajectorySpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisHostPathTrajectorySpec, "AniMantisHost.PathTrajectory",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TUniquePtr<FMapTestSpawner> Spawner;
	TWeakObjectPtr<ACharacter> Npc;
	TWeakObjectPtr<AAIController> Controller;
	TWeakObjectPtr<UAniMantisGraphComponent> Component;
	TArray<FVector> Path;
	FVector Goal = FVector::ZeroVector;
	bool bSkip = false;
	bool bMoved = false;
	int32 Frames = 0;
	double MaxDeviation = 0.0;
	double BendBeforeCorner = -1.0;
	double StopError = -1.0;
	double StopRemaining = 0.0;
	double ReadyStart = FPlatformTime::Seconds();

	BEFORE_EACH()
	{
		const FString Map = HostMap();
		ASSERT_THAT(IsTrue(FPackageName::DoesPackageExist(Map)));
		if (FParse::Param(FCommandLine::Get(), TEXT("AniMantisHostAllowBlueprintErrors")))
		{
			TestRunner->AddExpectedError(TEXT("Blueprint Runtime Error"), EAutomationExpectedErrorFlags::Contains, 0);
			TestRunner->AddExpectedError(TEXT("Accessed None"), EAutomationExpectedErrorFlags::Contains, 0);
		}
		Spawner = MakeUnique<FMapTestSpawner>(FPackageName::GetLongPackagePath(Map), FPackageName::GetShortName(Map));
		Spawner->AddWaitUntilLoadedCommand(TestRunner);
	}

	TEST_METHOD(NpcPredictsAlongItsNavigationPath)
	{
		TestCommandBuilder
			.StartWhen(TEXT("a player pawn"), [this] { ReadyStart = FPlatformTime::Seconds(); return Spawner->FindFirstPlayerPawn() != nullptr; }, Timeout())
			.Until(TEXT("the nav mesh is ready (or 20 s pass)"), [this]
			{
				// PIE may still build (or load) the navigation data after the world starts.
				UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(&Spawner->GetWorld());
				FNavLocation Start;
				const bool bReady = Navigation && Navigation->GetDefaultNavDataInstance() && !Navigation->IsNavigationBuildInProgress()
					&& Navigation->ProjectPointToNavigation(Spawner->FindFirstPlayerPawn()->GetActorLocation(), Start, FVector(500.0, 500.0, 500.0));
				return bReady || FPlatformTime::Seconds() - ReadyStart > 20.0;
			}, Timeout())
			.Then(TEXT("spawn an AI mannequin and send it along a path with a corner"), [this]
			{
				UWorld& World = Spawner->GetWorld();
				UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(&World);
				USkeletalMesh* Manny = LoadObject<USkeletalMesh>(nullptr, *MeshPath());
				UObject* Database = LoadObject<UObject>(nullptr, *DatabasePath());
				FNavLocation Start;
				const FVector Origin = Spawner->FindFirstPlayerPawn()->GetActorLocation();
				if (!Navigation || !Manny || !Database || !Navigation->ProjectPointToNavigation(Origin, Start, FVector(500.0, 500.0, 500.0)))
				{
					AddInfo(FString::Printf(TEXT("skipped: navigation %d, mannequin %d, database %d, start on the nav mesh %d (a map with a nav mesh: -AniMantisHostMap=)"),
						Navigation != nullptr, Manny != nullptr, Database != nullptr, false));
					bSkip = true;
					return;
				}
				// A goal 800-3000 cm away along the nav mesh, preferring a path with a corner (3+ points).
				TArray<FVector> Best;
				for (int32 Try = 0; Try < 64; ++Try)
				{
					FNavLocation Candidate;
					if (!Navigation->GetRandomReachablePointInRadius(Start.Location, 2500.f, Candidate))
					{
						continue;
					}
					const UNavigationPath* Found = UNavigationSystemV1::FindPathToLocationSynchronously(&World, Start.Location, Candidate.Location);
					if (!Found || !Found->IsValid() || Found->IsPartial())
					{
						continue;
					}
					const double Length = Found->GetPathLength();
					if (Length < 800.0 || Length > 3000.0)
					{
						continue;
					}
					// The first leg must be long enough to see the prediction reach the corner before the character does.
					const bool bCorner = Found->PathPoints.Num() >= 3 && FVector::Dist2D(Found->PathPoints[0], Found->PathPoints[1]) > 400.0;
					const bool bBestCorner = Best.Num() >= 3;
					if (Best.IsEmpty() || (bCorner && !bBestCorner))
					{
						Best = Found->PathPoints;
						Goal = Candidate.Location;
					}
					if (bCorner)
					{
						break;
					}
				}
				if (Best.IsEmpty())
				{
					AddInfo(TEXT("skipped: no reachable goal 800-3000 cm from the player on this nav mesh"));
					bSkip = true;
					return;
				}
				FActorSpawnParameters Parameters;
				Parameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
				ACharacter* Character = World.SpawnActor<ACharacter>(ACharacter::StaticClass(), Start.Location + FVector(0.0, 0.0, 100.0), FRotator::ZeroRotator, Parameters);
				ASSERT_THAT(IsNotNull(Character));
				USkeletalMeshComponent* Mesh = Character->GetMesh();
				Mesh->SetSkeletalMesh(Manny);
				Mesh->SetRelativeLocationAndRotation(FVector(0.0, 0.0, -Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight()), FRotator(0.0, -90.0, 0.0));
				Character->bUseControllerRotationYaw = false;
				Character->GetCharacterMovement()->bOrientRotationToMovement = true;
				Character->GetCharacterMovement()->MaxWalkSpeed = 400.f;
				Character->AIControllerClass = AAIController::StaticClass();
				Character->SpawnDefaultController();
				Npc = Character;
				Controller = Cast<AAIController>(Character->GetController());
				ASSERT_THAT(IsTrue(Controller.IsValid(), TEXT("an AI controller")));

				UAniMantisGraphComponent* Graph = NewObject<UAniMantisGraphComponent>(Character);
				Graph->bActivateOnBeginPlay = false;
				Graph->bPublishSnapshot = true;
				Character->AddInstanceComponent(Graph);
				Graph->RegisterComponent();
				const FString Xml = FString::Printf(TEXT("<animantis version=\"2\">\n  <resources>\n    <pose_database id=\"Loco\" path=\"%s\"/>\n  </resources>\n")
					TEXT("  <graph output=\"MM\">\n    <motion_matching id=\"MM\" database=\"Loco\" trajectory=\"path\"/>\n  </graph>\n</animantis>\n"), *Database->GetPathName());
				const FString Relative = TEXT("Saved/AniMantisTests/host_path_trajectory.xml");
				FFileHelper::SaveStringToFile(Xml, *(FPaths::ProjectDir() / Relative), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
				ASSERT_THAT(IsTrue(Graph->UseGraphFile(*Mesh, Relative), TEXT("the path graph activates")));
				Component = Graph;
				Frames = 0;
			})
			.Until(TEXT("landed"), [this] { return bSkip || ++Frames > 20; }, Timeout())
			.Then(TEXT("move"), [this]
			{
				if (bSkip) return;
				const EPathFollowingRequestResult::Type Request = Controller->MoveToLocation(Goal, 5.f, false);
				(void)Request;
			})
			.Then(TEXT("the request's path"), [this]
			{
				if (bSkip) return;
				const UPathFollowingComponent* Following = Controller->GetPathFollowingComponent();
				const FNavPathSharedPtr Current = Following ? Following->GetPath() : FNavPathSharedPtr();
				if (!Current.IsValid() || Following->GetStatus() != EPathFollowingStatus::Moving)
				{
					AddInfo(TEXT("skipped: the AI controller did not start following a path"));
					bSkip = true;
					return;
				}
				Path.Reset();
				for (const FNavPathPoint& Point : Current->GetPathPoints())
				{
					Path.Add(Point.Location);
				}
				Frames = 0;
			})
			.Until(TEXT("the NPC walks its path"), [this]
			{
				if (bSkip || !Npc.IsValid() || !Component.IsValid())
				{
					return true;
				}
				const UPathFollowingComponent* Following = Controller->GetPathFollowingComponent();
				if (Following->GetStatus() != EPathFollowingStatus::Moving)
				{
					return ++Frames > 30;
				}
				bMoved = true;
				const FAniMantisRuntimeSnapshot* Snapshot = Component->GetPublishedSnapshot();
				if (!Snapshot || Snapshot->Matches.IsEmpty() || Snapshot->Matches[0].Trajectory.Num() < 9)
				{
					return false;
				}
				const TArray<FTransformTrajectorySample>& Trajectory = Snapshot->Matches[0].Trajectory;
				const int32 First = Trajectory.Num() - 8;
				const FVector Now = Npc->GetActorLocation();
				for (int32 Index = First; Index < Trajectory.Num(); ++Index)
				{
					MaxDeviation = FMath::Max(MaxDeviation, DistanceToPolyline(Trajectory[Index].Position, Path));
				}
				const int32 Next = static_cast<int32>(Following->GetNextPathIndex());
				if (Path.Num() >= 3 && BendBeforeCorner < 0.0 && Next == 1)
				{
					// Off the first leg's line by more than 10 cm: the prediction has turned the corner.
					const FVector A(Path[0].X, Path[0].Y, 0.0);
					const FVector B(Path[1].X, Path[1].Y, 0.0);
					for (int32 Index = First; Index < Trajectory.Num(); ++Index)
					{
						const FVector P(Trajectory[Index].Position.X, Trajectory[Index].Position.Y, 0.0);
						if (FMath::PointDistToLine(P, (B - A).GetSafeNormal(), A) > 10.0)
						{
							BendBeforeCorner = FVector::Dist2D(Now, Path[1]);
							break;
						}
					}
				}
				const double Left = Remaining(Now, Path, Next);
				if (StopError < 0.0 && Left < 300.0)
				{
					StopError = FVector::Dist2D(Trajectory.Last().Position, Path.Last());
					StopRemaining = Left;
				}
				return false;
			}, FTimespan::FromSeconds(30))
			.Then(TEXT("report"), [this]
			{
				if (bSkip) return;
				AddInfo(FString::Printf(TEXT("nav path %d points, %.0f cm first leg; prediction within %.1f cm of the path; bent %.0f cm before the first corner; %.0f cm before the goal the predicted stop was %.1f cm from it"),
					Path.Num(), Path.Num() >= 2 ? FVector::Dist2D(Path[0], Path[1]) : 0.0, MaxDeviation, BendBeforeCorner, StopRemaining, StopError));
				ASSERT_THAT(IsTrue(bMoved, TEXT("the NPC followed its path")));
				ASSERT_THAT(IsTrue(MaxDeviation < 30.0, TEXT("the predicted samples lie on the navigation path")));
				if (Path.Num() >= 3)
				{
					ASSERT_THAT(IsTrue(BendBeforeCorner > 100.0, TEXT("the prediction turns the corner before the NPC reaches it")));
				}
				ASSERT_THAT(IsTrue(StopError >= 0.0 && StopError < 10.0, TEXT("the predicted stop is on the goal")));
			});
	}
};

#endif
