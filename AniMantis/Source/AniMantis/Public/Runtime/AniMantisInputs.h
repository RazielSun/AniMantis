// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Compiler/AniMantisDefinition.h"
#include "Runtime/AniMantisMemberReader.h"

class AActor;
class UAnimInstance;

/** Per-proxy state of the inputs that need history. */
struct FAniMantisInputHistory
{
	float LastYaw = 0.f;
	bool bHasYaw = false;
	/** pawn.root_yaw_offset state: the offset, and the last turn curve value (RemainingTurnYaw / TurnYawWeight). */
	float RootYawOffset = 0.f;
	float TurnCurve = 0.f;
	/** The last evaluated pose's TurnYawWeight / RemainingTurnYaw curves, set by the proxy before sampling. */
	float TurnYawWeight = 0.f;
	float RemainingTurnYaw = 0.f;
	/** pawn.distance_traveled: ground distance since the pawn started to move. */
	float DistanceTraveled = 0.f;
	/** Previous raw (pre-edge) value of each input, for edge inputs; NaN: no history (the next sample fires no edge). */
	TArray<float> PreviousRaw;
	/** Simulated proxies: the last replicated ground speed, the time a seen deceleration still counts as braking,
	 *  and the acceleration AniMantis derived for the proxy this update (bProxyAcceleration: one was derived). */
	float ProxySpeed = 0.f;
	bool bHasProxySpeed = false;
	float ProxyBrakeHold = 0.f;
	FVector ProxyAcceleration = FVector::ZeroVector;
	bool bProxyAcceleration = false;
};

struct FAniMantisPawnSample
{
	float GroundSpeed = 0.f;
	float VelocityYaw = 0.f;
	float VerticalSpeed = 0.f;
	float Speed = 0.f;
	bool bFalling = false;
	bool bHasAcceleration = false;
	bool bCrouching = false;
	float AimPitch = 0.f;
	float AimYaw = 0.f;
	float YawRate = 0.f;
	float FacingYaw = 0.f;
	bool bMontagePlaying = false;
	/** World-space vectors for <vector> inputs. */
	FVector3f Velocity = FVector3f::ZeroVector;
	FVector3f Acceleration = FVector3f::ZeroVector;
	FVector3f Location = FVector3f::ZeroVector;
	FVector3f AimPoint = FVector3f::ZeroVector;
	float RootYawOffset = 0.f;
	float StopDistance = 0.f;
	float DistanceTraveled = 0.f;
};

class UCharacterMovementComponent;

namespace AniMantisInputs
{
	/** The acceleration a simulated proxy's graph reads: the movement component's when it is replicated data, else
	 *  one derived from the replicated velocity (zero while braking, MaxAcceleration along the velocity while moving). */
	ANIMANTIS_API FVector ProxyAcceleration(const UCharacterMovementComponent& Movement, const FVector& Velocity, const FVector& Acceleration, float DeltaSeconds,
		FAniMantisInputHistory& History);
	ANIMANTIS_API void GatherPawn(const AActor* Owner, float& OutGroundSpeed, float& OutVelocityYaw);
	/** Game thread: everything the pawn.* sources need, in one pass. */
	/** SourceMask (FAniMantisDefinition::SourceMask): the costlier values (montage state, aim, view point, stop
	 *  prediction) are computed only for the sources it names. */
	ANIMANTIS_API void SamplePawn(const AActor* Owner, const UAnimInstance* AnimInstance, float DeltaSeconds, FAniMantisInputHistory& History, FAniMantisPawnSample& Out,
		uint32 SourceMask = ~0u);
	/** The edge inputs' previous raw values of Definition, by input id. */
	ANIMANTIS_API void CaptureEdgeHistory(const FAniMantisDefinition& Definition, const FAniMantisInputHistory& History, TMap<FName, float>& Out);
	/** History's previous raw values for Definition from Previous (by input id); the inputs not in it get none
	 *  (no edge on their first sample), so a graph swap or reload never invents a rise for a flag that stayed set. */
	ANIMANTIS_API void SeedEdgeHistory(const FAniMantisDefinition& Definition, const TMap<FName, float>& Previous, FAniMantisInputHistory& History);
	ANIMANTIS_API void BuildSnapshot(const FAniMantisDefinition& Definition, float GroundSpeed, float VelocityYaw,
		TConstArrayView<float> HostValues, TArray<float>& OutValues);
	/** Readers are indexed like Definition.Inputs (unbound entries for non-owner inputs). HostPulses (by host slot, like
	 *  HostValues): bit 1 = the host input was set true, bit 2 = set false since the last snapshot - an edge input fires on a
	 *  pulse that rose and fell between two updates (a one-frame flag, an update skipped by URO). */
	ANIMANTIS_API void BuildSnapshot(const FAniMantisDefinition& Definition, const FAniMantisPawnSample& Pawn, TConstArrayView<float> HostValues,
		TConstArrayView<FAniMantisMemberReader> Readers, UObject* Owner, TArray<float>& OutValues, FAniMantisInputHistory* History = nullptr,
		TConstArrayView<uint8> HostPulses = {});
}
