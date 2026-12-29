// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "AniMantisPoseSearch.h"
#include "AniMantisRuntimeSnapshot.h"
#include "Animation/Skeleton.h"
#include "CQTest.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "PoseSearch/PoseSearchDatabase.h"
#include "Runtime/AniMantisPathTrajectory.h"
#include "Support/AniMantisRuntimeTestUtils.h"
#include "UObject/Package.h"

/*
 * M3: motion_matching trajectory="path" predicts along the path ahead (accelerate, cruise, brake to the goal; facing
 * along the tangent) instead of the stock simulation of the current movement, which cannot see a corner.
 *
 * The spawner world has no navigation mesh, so no UPathFollowingComponent can follow a real path there: the runtime
 * spec feeds the same path through UAniMantisGraphComponent::SetTrajectoryPath, which takes the place of the path
 * following points in the same game-thread copy (FAniMantisGraphInstance::CollectPathMotion) and the same worker
 * prediction. The character is moved kinematically along an L-shaped path (1200 cm along +X, a 90 degree corner, 800 cm
 * along +Y) at 400 cm/s with its movement component's velocity and acceleration set as the movement would.
 */
namespace FAniMantisPathTrajectorySpecPrivate
{
	using namespace AniMantisRuntimeTest;

	/** The last Count samples of a published trajectory: now and the prediction (by count: on UE 5.6 the newest
	 *  history sample has a positive time too). */
	TArray<FTransformTrajectorySample> Prediction(const TArray<FTransformTrajectorySample>& Trajectory, const int32 Count)
	{
		const int32 First = FMath::Max(Trajectory.Num() - Count, 0);
		return TArray<FTransformTrajectorySample>(Trajectory.GetData() + First, Trajectory.Num() - First);
	}

	/** Yaw of a sample's facing in the actor's frame (the mannequin's mesh is rotated -90 relative to the actor). */
	float ActorYaw(const FQuat& Facing)
	{
		return static_cast<float>(FRotator::NormalizeAxis((Facing * FRotator(0.0, 90.0, 0.0).Quaternion()).Rotator().Yaw));
	}

	struct FRun
	{
		/** Distance before the corner (cm) at which the prediction first bends toward the next leg by more than 10 cm
		 *  (TurnStart) and its last facing first turns by more than 10 degrees (FacingStart); negative: only after
		 *  passing the corner. */
		float TurnStart = 0.f;
		float FacingStart = 0.f;
		bool bTurned = false;
		bool bFacing = false;
		/** 300 cm before the goal: distance from the last predicted sample to the goal, and how far past the goal
		 *  along the final leg it is (positive: beyond). */
		float EndError = 0.f;
		float EndOvershoot = 0.f;
		float EndYaw = 0.f;
	};
}

using namespace FAniMantisPathTrajectorySpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisPathTrajectorySpec, "AniMantis.Runtime.PathTrajectory",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;

	TEST_METHOD(PredictionStopsAtTheGoalAndTurnsWithThePath)
	{
		FAniMantisPathMotion Motion;
		Motion.Velocity = FVector(400.0, 0.0, 0.0);
		Motion.MaxSpeed = 400.f;
		Motion.MaxAcceleration = 2000.f;
		Motion.BrakingDeceleration = 2000.f;
		Motion.Points = {FVector(500.0, 0.0, 0.0), FVector(500.0, 500.0, 0.0)};
		TArray<FTransformTrajectorySample> Samples;
		Samples.SetNum(9);
		for (int32 Index = 0; Index < Samples.Num(); ++Index)
		{
			Samples[Index].TimeInSeconds = 1.f / 30.f + 0.4f * Index;
		}
		ASSERT_THAT(IsTrue(AniMantisPathTrajectory::Predict(Motion, Samples)));
		AddInfo(FString::Printf(TEXT("samples: %s"), *FString::JoinBy(Samples, TEXT(" "), [](const FTransformTrajectorySample& S)
			{ return FString::Printf(TEXT("(%.0f,%.0f)"), S.Position.X, S.Position.Y); })));
		ASSERT_THAT(IsTrue(Samples[0].Position.IsNearlyZero(), TEXT("the first sample is now")));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Samples[1].Position.X, 160.0, 1.0), TEXT("cruising at 400 cm/s: 160 cm in 0.4 s")));
		ASSERT_THAT(IsTrue(Samples.Last().Position.Equals(FVector(500.0, 500.0, 0.0), 1.0), TEXT("stops on the goal")));
		ASSERT_THAT(IsTrue(Samples[3].Position.Y < 1.0 && Samples[4].Position.Y > 1.0, TEXT("follows the corner at 500 cm (480 cm at 1.2 s, 640 at 1.6 s)")));
		for (int32 Index = 1; Index < Samples.Num(); ++Index)
		{
			ASSERT_THAT(IsTrue(Samples[Index].Position.X + Samples[Index].Position.Y + 0.01 >= Samples[Index - 1].Position.X + Samples[Index - 1].Position.Y,
				TEXT("never goes back along the path")));
		}
		const float LastYaw = static_cast<float>(Samples.Last().Facing.Rotator().Yaw);
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(LastYaw, 90.f, 1.f), FString::Printf(TEXT("faces the last leg (+Y), yaw %.1f"), LastYaw)));
		// Strafing: the facing stays on the focus.
		Motion.bHasFocus = true;
		Motion.Focus = FVector(250.0, -1000.0, 0.0);
		ASSERT_THAT(IsTrue(AniMantisPathTrajectory::Predict(Motion, Samples)));
		const FVector ToFocus = (Motion.Focus - Samples[4].Position).GetSafeNormal2D();
		ASSERT_THAT(IsTrue(Samples[4].Facing.GetForwardVector().Dot(ToFocus) > 0.99, TEXT("faces the focus while strafing")));
		Motion.Points.Reset();
		ASSERT_THAT(IsFalse(AniMantisPathTrajectory::Predict(Motion, Samples), TEXT("no path: no prediction")));
	}

	TEST_METHOD(PathTrajectoryTurnsBeforeTheCornerAndMovementDoesNot)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
#if WITH_EDITOR
		FString Why;
		UPoseSearchDatabase* Database = MakeJogDatabase(TEXT("Path"), Why);
		ASSERT_THAT(IsNotNull(Database, Why));

		// The first leg is longer than the prediction horizon (8 x 0.4 s at 400 cm/s = 1280 cm).
		const FVector Corner(2000.0, 0.0, 0.0);
		const FVector Goal(2000.0, 800.0, 0.0);
		constexpr float Speed = 400.f;
		constexpr float DeltaTime = 1.f / 30.f;
		FRun Runs[2];
		for (int32 Mode = 0; Mode < 2; ++Mode)
		{
			const TCHAR* Trajectory = Mode == 0 ? TEXT("movement") : TEXT("path");
			ACharacter& Character = SpawnManny(Spawner);
			UAniMantisGraphComponent& Component = AddComponent(Character);
			Component.bPublishSnapshot = true;
			const FString Xml = FString::Printf(TEXT(R"(<animantis version="2">
  <resources>
    <pose_database id="Loco" path="%s"/>
  </resources>
  <graph output="MM">
    <motion_matching id="MM" database="Loco" trajectory="%s"/>
  </graph>
</animantis>
)"), *Database->GetPathName(), Trajectory);
			{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(FString::Printf(TEXT("path_trajectory_%s"), Trajectory), Xml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }

			UCharacterMovementComponent* Movement = Character.GetCharacterMovement();
			Movement->MaxWalkSpeed = Speed;
			Movement->bOrientRotationToMovement = true;
			Movement->SetMovementMode(MOVE_Walking);
			// The movement's own per-tick state, set as a moving character has it (the component does not tick here).
			FProperty* AccelerationProperty = UCharacterMovementComponent::StaticClass()->FindPropertyByName(TEXT("Acceleration"));
			FProperty* AnalogProperty = UCharacterMovementComponent::StaticClass()->FindPropertyByName(TEXT("AnalogInputModifier"));
			ASSERT_THAT(IsTrue(AccelerationProperty && AnalogProperty));
			*AnalogProperty->ContainerPtrToValuePtr<float>(Movement) = 1.f;
			const double GroundZ = Character.GetNavAgentLocation().Z - Character.GetActorLocation().Z;

			FRun& Run = Runs[Mode];
			const float Total = static_cast<float>(Corner.Size() + FVector::Dist(Corner, Goal));
			bool bEndMeasured = false;
			for (float Travelled = 0.f; Travelled < Total - 300.f + Speed * DeltaTime; Travelled += Speed * DeltaTime)
			{
				const bool bFirstLeg = Travelled < Corner.X;
				const FVector Direction = bFirstLeg ? FVector::ForwardVector : FVector::RightVector;
				const FVector Location = bFirstLeg ? FVector(Travelled, 0.0, 0.0) : Corner + Direction * (Travelled - Corner.X);
				Character.SetActorLocationAndRotation(Location, Direction.Rotation());
				Movement->Velocity = Direction * Speed;
				*AccelerationProperty->ContainerPtrToValuePtr<FVector>(Movement) = Direction * Movement->GetMaxAcceleration();
				TArray<FVector> Ahead;
				if (bFirstLeg)
				{
					Ahead.Add(Corner + FVector(0.0, 0.0, GroundZ));
				}
				Ahead.Add(Goal + FVector(0.0, 0.0, GroundZ));
				Component.SetTrajectoryPath(Ahead);
				Step(Character, 1, DeltaTime);

				const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
				ASSERT_THAT(IsTrue(Snapshot && Snapshot->Matches.Num() == 1));
				const TArray<FTransformTrajectorySample> Predicted = Prediction(Snapshot->Matches[0].Trajectory, 9);
				ASSERT_THAT(IsTrue(Predicted.Num() == 9, FString::Printf(TEXT("now + 8 prediction samples (%d)"), Predicted.Num())));
				const FVector Now = Character.GetMesh()->GetComponentLocation();
				// Bending toward the second leg: the largest +Y offset of a predicted sample from the first leg, and the
				// last sample's facing against the first leg's direction (+X, yaw 0).
				double Lateral = 0.0;
				for (const FTransformTrajectorySample& Sample : Predicted)
				{
					Lateral = FMath::Max(Lateral, Sample.Position.Y);
				}
				const float Turn = FMath::Abs(ActorYaw(Predicted.Last().Facing));
				const float BeforeCorner = static_cast<float>(Corner.X) - Travelled;
				if (!Run.bTurned && Lateral > 10.0)
				{
					Run.bTurned = true;
					Run.TurnStart = BeforeCorner;
				}
				if (!Run.bFacing && Turn > 10.f)
				{
					Run.bFacing = true;
					Run.FacingStart = BeforeCorner;
				}
				if (!bEndMeasured && Total - Travelled <= 300.f)
				{
					bEndMeasured = true;
					const FVector End = Predicted.Last().Position;
					Run.EndError = static_cast<float>(FVector::Dist2D(End, Goal));
					Run.EndOvershoot = static_cast<float>(End.Y - Goal.Y);
					Run.EndYaw = ActorYaw(Predicted.Last().Facing);
				}
			}
			AddInfo(FString::Printf(TEXT("trajectory=%s: the prediction bends toward the next leg %.0f cm %s the corner, its last facing turns %.0f cm %s it; 300 cm before the goal the last predicted sample is %.1f cm from the goal (%.1f cm %s it along the leg), facing yaw %.1f"),
				Trajectory, FMath::Abs(Run.TurnStart), Run.TurnStart > 0.f ? TEXT("before") : TEXT("after"),
				FMath::Abs(Run.FacingStart), Run.FacingStart > 0.f ? TEXT("before") : TEXT("after"), Run.EndError,
				FMath::Abs(Run.EndOvershoot), Run.EndOvershoot > 0.f ? TEXT("past") : TEXT("short of"), Run.EndYaw));
			Component.DeactivateGraph();
		}
		ASSERT_THAT(IsTrue(Runs[1].bTurned && Runs[1].TurnStart > 1000.f && Runs[1].bFacing && Runs[1].FacingStart > 500.f,
			TEXT("trajectory=path bends (and turns its facing) toward the next leg well before the corner")));
		ASSERT_THAT(IsTrue(Runs[0].TurnStart <= 0.f && Runs[0].FacingStart <= 0.f, TEXT("trajectory=movement does not bend before the corner")));
		ASSERT_THAT(IsTrue(Runs[1].EndError < 10.f, TEXT("trajectory=path: the predicted stop is within 10 cm of the goal")));
		ASSERT_THAT(IsTrue(Runs[0].EndOvershoot > 100.f, TEXT("trajectory=movement predicts past the goal")));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Runs[1].EndYaw, 90.f, 5.f), TEXT("trajectory=path faces along the last leg")));
#else
		AddInfo(TEXT("skipped: pose search databases are built in the editor"));
#endif
	}
};
#endif
