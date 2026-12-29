// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Runtime/AniMantisPathTrajectory.h"

namespace AniMantisPathTrajectoryPrivate
{
	/** Simulation step of the speed profile (the samples are 0.1-0.4 s apart). */
	constexpr float StepSeconds = 1.f / 60.f;
}

bool AniMantisPathTrajectory::Predict(const FAniMantisPathMotion& Motion, const TArrayView<FTransformTrajectorySample> Samples)
{
	using namespace AniMantisPathTrajectoryPrivate;
	if (Motion.Points.IsEmpty() || Samples.IsEmpty())
	{
		return false;
	}
	// The polyline from the current position through the path, with the distance along it at each corner.
	constexpr int32 MaxCorners = FAniMantisPathMotion::MaxPoints + 1;
	FVector Corners[MaxCorners];
	float Lengths[MaxCorners];
	Corners[0] = Motion.Position;
	Lengths[0] = 0.f;
	int32 CornerCount = 1;
	for (const FVector& Point : Motion.Points)
	{
		if (CornerCount == MaxCorners)
		{
			break;
		}
		Corners[CornerCount] = Point;
		Lengths[CornerCount] = Lengths[CornerCount - 1] + static_cast<float>(FVector::Dist(Corners[CornerCount - 1], Point));
		++CornerCount;
	}
	const float Total = Lengths[CornerCount - 1];

	// Position and ground direction at a distance along the polyline (zero-length segments have no direction).
	auto At = [&](const float Distance, FVector& OutPosition, FVector& OutDirection)
	{
		int32 Segment = 1;
		while (Segment < CornerCount - 1 && Lengths[Segment] < Distance)
		{
			++Segment;
		}
		const float Span = Lengths[Segment] - Lengths[Segment - 1];
		const float Alpha = Span > UE_KINDA_SMALL_NUMBER ? FMath::Clamp((Distance - Lengths[Segment - 1]) / Span, 0.f, 1.f) : 1.f;
		OutPosition = FMath::Lerp(Corners[Segment - 1], Corners[Segment], static_cast<double>(Alpha));
		OutDirection = FVector::ZeroVector;
		// The segment's direction, else the nearest later (then earlier) segment that has one.
		for (int32 Try = Segment; Try < CornerCount && OutDirection.IsNearlyZero(); ++Try)
		{
			OutDirection = (Corners[Try] - Corners[Try - 1]).GetSafeNormal2D();
		}
		for (int32 Try = Segment - 1; Try >= 1 && OutDirection.IsNearlyZero(); --Try)
		{
			OutDirection = (Corners[Try] - Corners[Try - 1]).GetSafeNormal2D();
		}
	};

	const float Cruise = FMath::Max(Motion.MaxSpeed, 0.f);
	const float Accel = Motion.MaxAcceleration;
	const float Brake = Motion.BrakingDeceleration > 0.f ? Motion.BrakingDeceleration : Motion.MaxAcceleration;
	const float Start = Samples[0].TimeInSeconds;
	float Speed = static_cast<float>(Motion.Velocity.Size2D());
	float Distance = 0.f;
	float Time = 0.f;
	float PreviousTime = 0.f;
	float PreviousDistance = 0.f;
	FQuat Facing = Motion.Facing;
	for (int32 Index = 0; Index < Samples.Num(); ++Index)
	{
		FTransformTrajectorySample& Sample = Samples[Index];
		if (Index == 0)
		{
			Sample.Position = Motion.Position;
			Sample.Facing = Motion.Facing;
			continue;
		}
		// The speed profile up to this sample: accelerate toward the cruise speed, never faster than the speed that
		// still stops at the goal with the braking deceleration (v = sqrt(2 * b * remaining)).
		const float Target = FMath::Max(Sample.TimeInSeconds - Start, 0.f);
		while (Time < Target - UE_KINDA_SMALL_NUMBER)
		{
			const float Step = FMath::Min(StepSeconds, Target - Time);
			const float Remaining = FMath::Max(Total - Distance, 0.f);
			const float Limit = Brake > 0.f ? FMath::Min(Cruise, FMath::Sqrt(2.f * Brake * Remaining)) : (Remaining > 0.f ? Cruise : 0.f);
			const float Previous = Speed;
			Speed = Speed < Limit && Accel > 0.f ? FMath::Min(Speed + Accel * Step, Limit) : Limit;
			Distance = FMath::Min(Total, Distance + 0.5f * (Previous + Speed) * Step);
			const float Before = Time;
			Time += Step;
			if (Time <= Before)
			{
				// At a large Target the step rounds away in float: stop instead of spinning.
				Time = Target;
			}
		}
		FVector Direction;
		At(Distance, Sample.Position, Direction);
		// Facing: along the tangent while moving (or toward the focus when strafing), turning at TurnRate as the stock
		// prediction turns toward the acceleration; standing still keeps it.
		FVector Want = Direction;
		if (Motion.bHasFocus)
		{
			const FVector ToFocus = (Motion.Focus - Sample.Position).GetSafeNormal2D();
			Want = ToFocus.IsNearlyZero() ? Direction : ToFocus;
		}
		const bool bMoved = Distance - PreviousDistance > 1.f;
		if (!Want.IsNearlyZero() && (bMoved || Motion.bHasFocus))
		{
			const FQuat Wanted = FRotator(0.0, FMath::RadiansToDegrees(FMath::Atan2(Want.Y, Want.X)), 0.0).Quaternion() * Motion.MeshRelativeRotation;
			Facing = Motion.TurnRate > 0.f ? FMath::QInterpConstantTo(Facing, Wanted, Target - PreviousTime, Motion.TurnRate) : Wanted;
		}
		Sample.Facing = Facing;
		PreviousTime = Target;
		PreviousDistance = Distance;
	}
	return true;
}
