// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "CoreMinimal.h"
#include "Animation/TrajectoryTypes.h"

/**
 * motion_matching trajectory="path" (M3): what the game thread copies for the prediction along a navigation path. The
 * worker turns it into the predicted samples of the stock pose history's trajectory (AniMantisPathTrajectory::Predict).
 */
struct FAniMantisPathMotion
{
	/** At most this many path points are copied per update (from the current segment on). */
	static constexpr int32 MaxPoints = 16;

	/** World space, as the stock trajectory: the mesh component's location and facing (rotation incl. the mesh's
	 *  relative rotation), the velocity of the movement component. */
	FVector Position = FVector::ZeroVector;
	FQuat Facing = FQuat::Identity;
	/** The mesh's rotation relative to the actor (the template mannequin: -90 yaw); a direction's facing is
	 *  Quat(yaw) * this. */
	FQuat MeshRelativeRotation = FQuat::Identity;
	FVector Velocity = FVector::ZeroVector;
	/** Cruise speed, acceleration and braking (cm/s, cm/s^2) of the speed profile; acceleration or braking <= 0: instant. */
	float MaxSpeed = 0.f;
	float MaxAcceleration = 0.f;
	float BrakingDeceleration = 0.f;
	/** Radians per second the predicted facing turns toward the path tangent (the stock RotateTowardsMovementSpeed). */
	float TurnRate = 10.f;
	/** The path still ahead (world space, at the height of Position: the caller adds the mesh-to-ground offset); the
	 *  last point is the goal, where the prediction stops. Empty: no path (the caller predicts some other way). */
	TArray<FVector, TInlineAllocator<MaxPoints>> Points;
	/** Strafing: the facing turns toward this point instead of the tangent. */
	bool bHasFocus = false;
	FVector Focus = FVector::ZeroVector;
};

namespace AniMantisPathTrajectory
{
	/**
	 * Fills the position and facing of every sample from its TimeInSeconds (the first sample is now, the others after it,
	 * as the stock prediction samples): a speed profile along Position -> Points (accelerate from the current speed,
	 * cruise at MaxSpeed, brake to stop at the last point) sampled at each time, facing along the path's tangent or
	 * toward the focus. False (samples untouched) when Points is empty. Any thread; no allocation.
	 */
	ANIMANTIS_API bool Predict(const FAniMantisPathMotion& Motion, TArrayView<FTransformTrajectorySample> Samples);
}
