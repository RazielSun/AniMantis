// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Runtime/AniMantisInputs.h"

#include "Animation/AnimInstance.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Controller.h"
#include "AnimCharacterMovementLibrary.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PawnMovementComponent.h"
#include "UObject/Class.h"
#include "UObject/UnrealType.h"
#include "HAL/IConsoleManager.h"

#include <limits>

namespace AniMantisInputsPrivate
{
	int32 GProxyAcceleration = 1;
	FAutoConsoleVariableRef CVarProxyAcceleration(TEXT("AniMantis.ProxyAcceleration"), GProxyAcceleration,
		TEXT("1 (default): a simulated proxy's graph reads an acceleration derived from the replicated velocity when the movement component has no replicated one (pawn.should_move turns off while it brakes). 0: the movement component's value as is."));

	bool IsReadable(const FProperty* Property)
	{
		return Property && (Property->IsA<FBoolProperty>() || Property->IsA<FNumericProperty>() || Property->IsA<FEnumProperty>());
	}

	float ReadValue(const FProperty* Property, const void* ValuePtr)
	{
		if (const FBoolProperty* Bool = CastField<FBoolProperty>(Property))
		{
			return Bool->GetPropertyValue(ValuePtr) ? 1.f : 0.f;
		}
		const FNumericProperty* Numeric = CastField<FNumericProperty>(Property);
		if (const FEnumProperty* Enum = CastField<FEnumProperty>(Property))
		{
			Numeric = Enum->GetUnderlyingProperty();
		}
		if (!Numeric)
		{
			return 0.f;
		}
		if (Numeric->IsFloatingPoint())
		{
			return static_cast<float>(Numeric->GetFloatingPointPropertyValue(ValuePtr));
		}
		return static_cast<float>(Numeric->GetSignedIntPropertyValue(ValuePtr));
	}
}

bool FAniMantisMemberReader::Bind(const UClass& OwnerClass, const FName Member, FAniMantisMemberReader& Out, FString& OutWhy)
{
	using namespace AniMantisInputsPrivate;
	Out = FAniMantisMemberReader();
	FString MemberText = Member.ToString();
	if (MemberText.Contains(TEXT(".")))
	{
		TArray<FString> Segments;
		MemberText.ParseIntoArray(Segments, TEXT("."));
		const UStruct* Scope = &OwnerClass;
		for (int32 At = 0; At < Segments.Num(); ++At)
		{
			const FProperty* Property = Scope ? Scope->FindPropertyByName(FName(*Segments[At])) : nullptr;
			if (!Property || Property->ArrayDim != 1)
			{
				OutWhy = FString::Printf(TEXT("'%s' has no property '%s' at '%s'"), *MemberText, *Segments[At], Scope ? *Scope->GetName() : TEXT("?"));
				return false;
			}
			if (At + 1 == Segments.Num())
			{
				if (!IsReadable(Property))
				{
					OutWhy = FString::Printf(TEXT("'%s' does not end in a bool, number or enum"), *MemberText);
					return false;
				}
				Out.Property = Property;
				return true;
			}
			if (const FObjectPropertyBase* Object = CastField<FObjectPropertyBase>(Property))
			{
				Scope = Object->PropertyClass;
			}
			else if (const FStructProperty* Struct = CastField<FStructProperty>(Property))
			{
				Scope = Struct->Struct;
			}
			else
			{
				OutWhy = FString::Printf(TEXT("'%s': '%s' is neither an object nor a struct"), *MemberText, *Segments[At]);
				return false;
			}
			Out.Path.Add(Property);
		}
		return false;
	}
	if (const FProperty* Property = OwnerClass.FindPropertyByName(Member))
	{
		if (!IsReadable(Property) || Property->ArrayDim != 1)
		{
			OutWhy = FString::Printf(TEXT("'%s' on %s is not a bool, number or enum"), *Member.ToString(), *OwnerClass.GetName());
			return false;
		}
		Out.Property = Property;
		return true;
	}
	if (UFunction* Function = OwnerClass.FindFunctionByName(Member))
	{
		const FProperty* Return = Function->GetReturnProperty();
		if (Function->NumParms != 1 || !IsReadable(Return))
		{
			OutWhy = FString::Printf(TEXT("'%s' on %s must take no parameters and return a bool, number or enum"), *Member.ToString(), *OwnerClass.GetName());
			return false;
		}
		// It runs in the anim instance's PreUpdate, every update: a function that changes things (a graph swap, the
		// mesh's class, destroying the actor) would run there too. The contract is a getter: BlueprintPure or const.
		if (!Function->HasAnyFunctionFlags(FUNC_BlueprintPure | FUNC_Const))
		{
			OutWhy = FString::Printf(TEXT("'%s' on %s must be BlueprintPure or const (owner functions are read every update)"), *Member.ToString(), *OwnerClass.GetName());
			return false;
		}
		Out.Function = Function;
		Out.ReturnProperty = Return;
		return true;
	}
	OutWhy = FString::Printf(TEXT("%s has no property or function '%s'"), *OwnerClass.GetName(), *Member.ToString());
	return false;
}

float FAniMantisMemberReader::Read(UObject* Owner) const
{
	using namespace AniMantisInputsPrivate;
	if (!Owner)
	{
		return 0.f;
	}
	if (Property)
	{
		const void* Container = Owner;
		for (const FProperty* Segment : Path)
		{
			if (const FObjectPropertyBase* Object = CastField<FObjectPropertyBase>(Segment))
			{
				Container = Object->GetObjectPropertyValue_InContainer(Container);
			}
			else
			{
				Container = Segment->ContainerPtrToValuePtr<void>(Container);
			}
			if (!Container)
			{
				return 0.f;
			}
		}
		return ReadValue(Property, Property->ContainerPtrToValuePtr<void>(Container));
	}
	if (Function && ReturnProperty)
	{
		uint8* Params = static_cast<uint8*>(FMemory_Alloca_Aligned(Function->ParmsSize, Function->GetMinAlignment()));
		FMemory::Memzero(Params, Function->ParmsSize);
		Owner->ProcessEvent(Function, Params);
		return ReadValue(ReturnProperty, ReturnProperty->ContainerPtrToValuePtr<void>(Params));
	}
	return 0.f;
}

void AniMantisInputs::GatherPawn(const AActor* Owner, float& OutGroundSpeed, float& OutVelocityYaw)
{
	OutGroundSpeed = 0.f;
	OutVelocityYaw = 0.f;
	const APawn* Pawn = Cast<APawn>(Owner);
	if (!Pawn) return;
	const FVector Velocity = Pawn->GetVelocity();
	if (Velocity.ContainsNaN()) return;
	OutGroundSpeed = Velocity.Size2D();
	if (!FMath::IsFinite(OutGroundSpeed) || OutGroundSpeed <= KINDA_SMALL_NUMBER)
	{
		OutGroundSpeed = 0.f;
		return;
	}
	OutVelocityYaw = FMath::FindDeltaAngleDegrees(Pawn->GetActorRotation().Yaw, Velocity.Rotation().Yaw);
	if (!FMath::IsFinite(OutVelocityYaw)) OutVelocityYaw = 0.f;
}

FVector AniMantisInputs::ProxyAcceleration(const UCharacterMovementComponent& Movement, const FVector& Velocity, const FVector& Acceleration, const float DeltaSeconds,
	FAniMantisInputHistory& History)
{
	// A simulated proxy has no input. Its movement component holds the server's acceleration only when the character
	// replicates it (ACharacter::ShouldReplicateAcceleration); otherwise the engine puts
	// the velocity's direction there (unit length), which stays non-zero while the pawn brakes to a stop.
	if (AniMantisInputsPrivate::GProxyAcceleration == 0)
	{
		return Acceleration;
	}
	const FVector Ground(Velocity.X, Velocity.Y, 0.0);
	const float Speed = Velocity.ContainsNaN() ? 0.f : static_cast<float>(Ground.Size());
	const float Change = History.bHasProxySpeed && DeltaSeconds > KINDA_SMALL_NUMBER ? (Speed - History.ProxySpeed) / DeltaSeconds : 0.f;
	History.ProxySpeed = Speed;
	History.bHasProxySpeed = true;
	const bool bFallback = !Acceleration.IsNearlyZero() && FMath::IsNearlyEqual(Acceleration.Size(), 1.0, 1.0e-3)
		&& (Velocity.IsNearlyZero() || FVector::DotProduct(Acceleration, Velocity.GetSafeNormal()) > 0.999);
	if (!bFallback)
	{
		return Acceleration; // replicated data: trusted as is
	}
	// From the replicated velocity: moving and not braking means input. Replicated velocity arrives in steps, so a seen
	// deceleration of at least half the braking rate holds "braking" for a moment (no flicker between net updates).
	const float Braking = FMath::Max(Movement.GetMaxBrakingDeceleration(), 1.f);
	if (Change < -0.5f * Braking)
	{
		History.ProxyBrakeHold = 0.2f;
	}
	else if (Change > 0.1f * Braking)
	{
		History.ProxyBrakeHold = 0.f;
	}
	else
	{
		History.ProxyBrakeHold = FMath::Max(0.f, History.ProxyBrakeHold - DeltaSeconds);
	}
	const bool bInput = Speed > 3.f && History.ProxyBrakeHold <= 0.f;
	History.ProxyAcceleration = bInput ? Ground.GetSafeNormal() * Movement.GetMaxAcceleration() : FVector::ZeroVector;
	History.bProxyAcceleration = true;
	return History.ProxyAcceleration;
}

void AniMantisInputs::SamplePawn(const AActor* Owner, const UAnimInstance* AnimInstance, const float DeltaSeconds, FAniMantisInputHistory& History, FAniMantisPawnSample& Out,
	const uint32 SourceMask)
{
	auto Uses = [SourceMask](const EAniMantisInputSource Source) { return ((SourceMask >> static_cast<uint32>(Source)) & 1u) != 0; };
	Out = FAniMantisPawnSample();
	Out.bMontagePlaying = Uses(EAniMantisInputSource::AnimMontagePlaying) && AnimInstance && AnimInstance->IsAnyMontagePlaying();
	GatherPawn(Owner, Out.GroundSpeed, Out.VelocityYaw);
	const APawn* Pawn = Cast<APawn>(Owner);
	if (!Pawn)
	{
		return;
	}
	const FVector Velocity = Pawn->GetVelocity();
	if (!Velocity.ContainsNaN())
	{
		Out.VerticalSpeed = static_cast<float>(Velocity.Z);
		Out.Speed = static_cast<float>(Velocity.Size());
	}
	if (const UPawnMovementComponent* Movement = Pawn->GetMovementComponent())
	{
		Out.bFalling = Movement->IsFalling();
		Out.bCrouching = Movement->IsCrouching();
		const UCharacterMovementComponent* Character = Cast<UCharacterMovementComponent>(Movement);
		FVector Acceleration = Character ? Character->GetCurrentAcceleration() : Movement->GetLastInputVector();
		History.bProxyAcceleration = false;
		if (Character && Pawn->GetLocalRole() == ROLE_SimulatedProxy)
		{
			Acceleration = AniMantisInputs::ProxyAcceleration(*Character, Velocity, Acceleration, DeltaSeconds, History);
		}
		Out.bHasAcceleration = Acceleration.SizeSquared() > KINDA_SMALL_NUMBER;
		Out.Acceleration = FVector3f(Acceleration);
		// Distance matching: where braking will stop the pawn (the stock prediction, the movement component's braking).
		if (Character && !Out.bHasAcceleration && !Out.bFalling && Out.GroundSpeed > 1.f && Uses(EAniMantisInputSource::PawnStopDistance))
		{
			const FVector Velocity2D(Velocity.X, Velocity.Y, 0.0);
			const FVector Stop = UAnimCharacterMovementLibrary::PredictGroundMovementStopLocation(Velocity2D, Character->bUseSeparateBrakingFriction,
				Character->BrakingFriction, Character->GroundFriction, Character->BrakingFrictionFactor, Character->BrakingDecelerationWalking);
			Out.StopDistance = FMath::IsFinite(Stop.Size2D()) ? static_cast<float>(Stop.Size2D()) : 0.f;
		}
	}
	History.DistanceTraveled = Out.GroundSpeed > 3.f && Out.bHasAcceleration ? History.DistanceTraveled + Out.GroundSpeed * DeltaSeconds : 0.f;
	Out.DistanceTraveled = History.DistanceTraveled;
	Out.Velocity = Velocity.ContainsNaN() ? FVector3f::ZeroVector : FVector3f(Velocity);
	Out.Location = FVector3f(Pawn->GetActorLocation());
	if (Uses(EAniMantisInputSource::PawnAimPoint))
	{
		// The camera for a player, the eyes for anything else; 100 m out along the view.
		FVector ViewLocation;
		FRotator ViewRotation;
		if (const AController* Controller = Pawn->GetController())
		{
			Controller->GetPlayerViewPoint(ViewLocation, ViewRotation);
		}
		else
		{
			Pawn->GetActorEyesViewPoint(ViewLocation, ViewRotation);
		}
		const FVector Aim = ViewLocation + ViewRotation.Vector() * 10000.0;
		Out.AimPoint = Aim.ContainsNaN() ? Out.Location : FVector3f(Aim);
	}
	const FRotator Actor = Pawn->GetActorRotation();
	if (Uses(EAniMantisInputSource::PawnAimPitch) || Uses(EAniMantisInputSource::PawnAimYaw))
	{
		const FRotator Aim = Pawn->GetBaseAimRotation();
		Out.AimPitch = FRotator::NormalizeAxis(static_cast<float>(Aim.Pitch - Actor.Pitch));
		Out.AimYaw = FRotator::NormalizeAxis(static_cast<float>(Aim.Yaw - Actor.Yaw));
	}
	const float Yaw = static_cast<float>(Actor.Yaw);
	if (Uses(EAniMantisInputSource::PawnFacingYaw))
	{
		const ACharacter* Body = Cast<ACharacter>(Pawn);
		const USceneComponent* Mesh = Body && Body->GetMesh() ? static_cast<const USceneComponent*>(Body->GetMesh()) : Pawn->GetRootComponent();
		Out.FacingYaw = Mesh ? static_cast<float>(Mesh->GetComponentRotation().Yaw) : Yaw;
	}
	const float DeltaYaw = History.bHasYaw ? FMath::FindDeltaAngleDegrees(History.LastYaw, Yaw) : 0.f;
	if (History.bHasYaw && DeltaSeconds > KINDA_SMALL_NUMBER)
	{
		Out.YawRate = DeltaYaw / DeltaSeconds;
	}
	// Root yaw offset (turn in place). Moving or falling: blend it out. Standing: the mesh keeps its
	// facing while the actor turns, and a playing turn animation eats the offset through its curves.
	if (Out.GroundSpeed > 3.f || Out.bFalling)
	{
		History.RootYawOffset = FMath::FInterpTo(History.RootYawOffset, 0.f, DeltaSeconds, 10.f);
		History.TurnCurve = 0.f;
	}
	else
	{
		History.RootYawOffset = FRotator::NormalizeAxis(History.RootYawOffset - DeltaYaw);
		const float Weight = History.TurnYawWeight;
		if (FMath::IsNearlyZero(Weight))
		{
			History.TurnCurve = 0.f;
		}
		else
		{
			const float Curve = History.RemainingTurnYaw / Weight;
			if (History.TurnCurve != 0.f)
			{
				History.RootYawOffset -= Curve - History.TurnCurve;
			}
			History.TurnCurve = Curve;
		}
	}
	History.RootYawOffset = FMath::IsFinite(History.RootYawOffset) ? FMath::Clamp(History.RootYawOffset, -120.f, 120.f) : 0.f;
	Out.RootYawOffset = History.RootYawOffset;
	History.LastYaw = Yaw;
	History.bHasYaw = true;
	for (float* Value : {&Out.VerticalSpeed, &Out.Speed, &Out.AimPitch, &Out.AimYaw, &Out.YawRate})
	{
		if (!FMath::IsFinite(*Value))
		{
			*Value = 0.f;
		}
	}
}

void AniMantisInputs::CaptureEdgeHistory(const FAniMantisDefinition& Definition, const FAniMantisInputHistory& History, TMap<FName, float>& Out)
{
	for (int32 Index = 0; Index < Definition.Inputs.Num() && Index < History.PreviousRaw.Num(); ++Index)
	{
		if (Definition.Inputs[Index].Edge != EAniMantisEdge::None && !FMath::IsNaN(History.PreviousRaw[Index]))
		{
			Out.Add(Definition.Inputs[Index].Id, History.PreviousRaw[Index]);
		}
	}
}

void AniMantisInputs::SeedEdgeHistory(const FAniMantisDefinition& Definition, const TMap<FName, float>& Previous, FAniMantisInputHistory& History)
{
	History.PreviousRaw.Init(std::numeric_limits<float>::quiet_NaN(), Definition.Inputs.Num());
	for (int32 Index = 0; Index < Definition.Inputs.Num(); ++Index)
	{
		if (const float* Value = Previous.Find(Definition.Inputs[Index].Id))
		{
			History.PreviousRaw[Index] = *Value;
		}
	}
}

void AniMantisInputs::BuildSnapshot(const FAniMantisDefinition& Definition, const float GroundSpeed, const float VelocityYaw,
	const TConstArrayView<float> HostValues, TArray<float>& OutValues)
{
	FAniMantisPawnSample Pawn;
	Pawn.GroundSpeed = GroundSpeed;
	Pawn.VelocityYaw = VelocityYaw;
	BuildSnapshot(Definition, Pawn, HostValues, {}, nullptr, OutValues);
}

void AniMantisInputs::BuildSnapshot(const FAniMantisDefinition& Definition, const FAniMantisPawnSample& Pawn,
	const TConstArrayView<float> HostValues, const TConstArrayView<FAniMantisMemberReader> Readers, UObject* Owner, TArray<float>& OutValues,
	FAniMantisInputHistory* History, const TConstArrayView<uint8> HostPulses)
{
	OutValues.SetNumUninitialized(Definition.Inputs.Num());
	if (History && History->PreviousRaw.Num() != Definition.Inputs.Num())
	{
		// A fresh start is no edge either, like a graph swap.
		History->PreviousRaw.Init(std::numeric_limits<float>::quiet_NaN(), Definition.Inputs.Num());
	}
	int32 HostIndex = 0;
	for (int32 Index = 0; Index < Definition.Inputs.Num(); ++Index)
	{
		const FAniMantisInputDesc& Input = Definition.Inputs[Index];
		float Value = Input.Default;
		uint8 Pulse = 0;
		switch (Input.Source)
		{
		case EAniMantisInputSource::PawnGroundSpeed: Value = Pawn.GroundSpeed; break;
		case EAniMantisInputSource::PawnVelocityYaw: Value = Pawn.VelocityYaw; break;
		case EAniMantisInputSource::PawnIsFalling: Value = Pawn.bFalling ? 1.f : 0.f; break;
		case EAniMantisInputSource::PawnVerticalSpeed: Value = Pawn.VerticalSpeed; break;
		case EAniMantisInputSource::PawnSpeed: Value = Pawn.Speed; break;
		case EAniMantisInputSource::PawnHasAcceleration: Value = Pawn.bHasAcceleration ? 1.f : 0.f; break;
		// The template AnimBlueprints' rule: moving faster than 3 cm/s while accelerating.
		case EAniMantisInputSource::PawnShouldMove: Value = (Pawn.GroundSpeed > 3.f && Pawn.bHasAcceleration) ? 1.f : 0.f; break;
		case EAniMantisInputSource::PawnIsCrouching: Value = Pawn.bCrouching ? 1.f : 0.f; break;
		case EAniMantisInputSource::PawnAimPitch: Value = Pawn.AimPitch; break;
		case EAniMantisInputSource::PawnAimYaw: Value = Pawn.AimYaw; break;
		case EAniMantisInputSource::PawnYawRate: Value = Pawn.YawRate; break;
		case EAniMantisInputSource::AnimMontagePlaying: Value = Pawn.bMontagePlaying ? 1.f : 0.f; break;
		case EAniMantisInputSource::PawnVelocityVector: Value = Pawn.Velocity[FMath::Clamp(Input.VectorComponent, 0, 2)]; break;
		case EAniMantisInputSource::PawnAccelerationVector: Value = Pawn.Acceleration[FMath::Clamp(Input.VectorComponent, 0, 2)]; break;
		case EAniMantisInputSource::PawnLocation: Value = Pawn.Location[FMath::Clamp(Input.VectorComponent, 0, 2)]; break;
		case EAniMantisInputSource::PawnAimPoint: Value = Pawn.AimPoint[FMath::Clamp(Input.VectorComponent, 0, 2)]; break;
		case EAniMantisInputSource::PawnRootYawOffset: Value = Pawn.RootYawOffset; break;
		case EAniMantisInputSource::PawnStopDistance: Value = Pawn.StopDistance; break;
		case EAniMantisInputSource::PawnDistanceTraveled: Value = Pawn.DistanceTraveled; break;
		case EAniMantisInputSource::PawnFacingYaw: Value = Pawn.FacingYaw; break;
		case EAniMantisInputSource::OwnerMember:
			if (Readers.IsValidIndex(Index) && Readers[Index].IsBound())
			{
				Value = Readers[Index].Read(Owner);
			}
			break;
		case EAniMantisInputSource::Host:
			if (HostValues.IsValidIndex(HostIndex))
			{
				Value = HostValues[HostIndex];
			}
			Pulse = HostPulses.IsValidIndex(HostIndex) ? HostPulses[HostIndex] : 0;
			++HostIndex;
			break;
		}
		if (!FMath::IsFinite(Value)) Value = 0.f;
		if (Input.bBool)
		{
			Value = Value > 0.5f ? 1.f : 0.f;
			if (Input.Edge != EAniMantisEdge::None)
			{
				// Without history (no proxy) an edge input never fires.
				const float Recorded = History ? History->PreviousRaw[Index] : Value;
				// NaN: no history across a graph swap for this input: its first sample is no edge.
				const float Previous = FMath::IsNaN(Recorded) ? Value : Recorded;
				if (History)
				{
					History->PreviousRaw[Index] = Value;
				}
				// A host pulse that came and went since the last update still counts (the value now equals the previous one).
				const bool bRose = Value > Previous || (Previous < 0.5f && (Pulse & 1) != 0);
				const bool bFell = Value < Previous || (Previous > 0.5f && (Pulse & 2) != 0);
				Value = (Input.Edge == EAniMantisEdge::Rise ? bRose : bFell) ? 1.f : 0.f;
			}
		}
		else if (Input.bRemap)
		{
			const float Clamped = FMath::Clamp(Value, FMath::Min(Input.RangeIn.X, Input.RangeIn.Y), FMath::Max(Input.RangeIn.X, Input.RangeIn.Y));
			const float Alpha = FMath::IsNearlyEqual(Input.RangeIn.X, Input.RangeIn.Y) ? 0.f : (Clamped - Input.RangeIn.X) / (Input.RangeIn.Y - Input.RangeIn.X);
			Value = FMath::Lerp(Input.RangeOut.X, Input.RangeOut.Y, Alpha);
		}
		OutValues[Index] = Value;
	}
}
