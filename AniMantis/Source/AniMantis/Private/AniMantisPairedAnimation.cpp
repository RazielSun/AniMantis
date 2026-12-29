// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "AniMantisPairedAnimation.h"

#include "AniMantisLog.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "MotionWarpingComponent.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AniMantisPairedAnimation)

namespace AniMantisPairedPrivate
{
	UAnimInstance* InstanceOf(const ACharacter* Character)
	{
		return Character && Character->GetMesh() ? Character->GetMesh()->GetAnimInstance() : nullptr;
	}
}

bool UAniMantisPairedAnimation::PlayPaired(ACharacter* Leader, UAnimMontage* LeaderMontage, ACharacter* Follower, UAnimMontage* FollowerMontage,
	const FTransform FollowerOffset, const FName WarpTarget)
{
	using namespace AniMantisPairedPrivate;
	UAnimInstance* LeaderInstance = InstanceOf(Leader);
	UAnimInstance* FollowerInstance = InstanceOf(Follower);
	if (!LeaderInstance || !FollowerInstance || !LeaderMontage || !FollowerMontage || Leader == Follower)
	{
		return false;
	}
	// Both clips first: a pair that cannot play leaves the follower where it stood, without a warp target or a
	// motion warping component it never had.
	if (LeaderInstance->Montage_Play(LeaderMontage) <= 0.f || FollowerInstance->Montage_Play(FollowerMontage) <= 0.f)
	{
		LeaderInstance->Montage_Stop(0.1f, LeaderMontage);
		FollowerInstance->Montage_Stop(0.1f, FollowerMontage);
		return false;
	}
	// Then the follower's place, in the same frame: the clips' first root motion comes with the next update.
	const FTransform Place = FollowerOffset * Leader->GetActorTransform();
	if (WarpTarget.IsNone())
	{
		Follower->SetActorLocationAndRotation(Place.GetLocation(), Place.GetRotation(), false, nullptr, ETeleportType::TeleportPhysics);
	}
	else
	{
		UMotionWarpingComponent* Warping = Follower->FindComponentByClass<UMotionWarpingComponent>();
		if (!Warping)
		{
			Warping = NewObject<UMotionWarpingComponent>(Follower);
			Follower->AddInstanceComponent(Warping);
			Warping->RegisterComponent();
		}
		Warping->AddOrUpdateWarpTargetFromTransform(WarpTarget, Place);
	}
	if (UAniMantisPairedAnimationSubsystem* Pairs = Leader->GetWorld() ? Leader->GetWorld()->GetSubsystem<UAniMantisPairedAnimationSubsystem>() : nullptr)
	{
		Pairs->Add(*Leader, *LeaderMontage, *Follower, *FollowerMontage);
	}
	return true;
}

bool UAniMantisPairedAnimationSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld() && Super::ShouldCreateSubsystem(Outer);
}

TStatId UAniMantisPairedAnimationSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UAniMantisPairedAnimationSubsystem, STATGROUP_Tickables);
}

void UAniMantisPairedAnimationSubsystem::Add(ACharacter& Leader, UAnimMontage& LeaderMontage, ACharacter& Follower, UAnimMontage& FollowerMontage)
{
	Pairs.RemoveAll([&Follower](const FPair& Pair) { return Pair.Follower.Get() == &Follower; });
	Pairs.Add({&Leader, &LeaderMontage, &Follower, &FollowerMontage});
}

void UAniMantisPairedAnimationSubsystem::Tick(const float DeltaTime)
{
	using namespace AniMantisPairedPrivate;
	Super::Tick(DeltaTime);
	LastCorrection = 0.f;
	for (int32 Index = Pairs.Num() - 1; Index >= 0; --Index)
	{
		const FPair& Pair = Pairs[Index];
		UAnimInstance* LeaderInstance = InstanceOf(Pair.Leader.Get());
		UAnimInstance* FollowerInstance = InstanceOf(Pair.Follower.Get());
		UAnimMontage* LeaderMontage = Pair.LeaderMontage.Get();
		UAnimMontage* FollowerMontage = Pair.FollowerMontage.Get();
		if (!LeaderInstance || !FollowerInstance || !LeaderMontage || !FollowerMontage
			|| !LeaderInstance->Montage_IsPlaying(LeaderMontage) || !FollowerInstance->Montage_IsPlaying(FollowerMontage))
		{
			Pairs.RemoveAtSwap(Index);
			continue;
		}
		// The leader's time drives; the follower follows when it drifts by more than a frame (hitches, rate changes).
		const float Want = FMath::Min(LeaderInstance->Montage_GetPosition(LeaderMontage), FollowerMontage->GetPlayLength());
		const float Drift = FMath::Abs(FollowerInstance->Montage_GetPosition(FollowerMontage) - Want);
		if (Drift > FMath::Max(DeltaTime, 1.f / 60.f))
		{
			FollowerInstance->Montage_SetPosition(FollowerMontage, Want);
			LastCorrection = FMath::Max(LastCorrection, Drift);
		}
	}
}
