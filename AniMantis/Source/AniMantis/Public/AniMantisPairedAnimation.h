// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Kismet/BlueprintFunctionLibrary.h"
#include "Subsystems/WorldSubsystem.h"

#include "AniMantisPairedAnimation.generated.h"

class ACharacter;
class UAnimMontage;

/**
 * Paired (contextual) animations on montages, the way melee takedowns, grabs and CQC pair an attacker with a target:
 * both montages start in the same frame, the follower is aligned to the leader (Leader transform * FollowerOffset) and
 * its montage is kept on the leader's montage time until either stops. Works with AniMantis graphs (montages play
 * through their slots) and with AnimBlueprints alike.
 */
UCLASS()
class ANIMANTIS_API UAniMantisPairedAnimation : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/**
	 * Plays the pair. With WarpTarget set, the follower reaches its place through its montage's motion warping window
	 * of that name (a MotionWarping component is added when missing); without one it is snapped there at the start.
	 * Returns false when either montage does not play.
	 */
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	static bool PlayPaired(ACharacter* Leader, UAnimMontage* LeaderMontage, ACharacter* Follower, UAnimMontage* FollowerMontage,
		FTransform FollowerOffset, FName WarpTarget = NAME_None);
};

/** Keeps running pairs in sync (game worlds). */
UCLASS()
class ANIMANTIS_API UAniMantisPairedAnimationSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	void Add(ACharacter& Leader, UAnimMontage& LeaderMontage, ACharacter& Follower, UAnimMontage& FollowerMontage);
	int32 GetActivePairs() const { return Pairs.Num(); }
	/** Largest follower-to-leader montage time difference corrected on the last tick (seconds). */
	float GetLastCorrection() const { return LastCorrection; }

private:
	struct FPair
	{
		TWeakObjectPtr<ACharacter> Leader;
		TWeakObjectPtr<UAnimMontage> LeaderMontage;
		TWeakObjectPtr<ACharacter> Follower;
		TWeakObjectPtr<UAnimMontage> FollowerMontage;
	};
	TArray<FPair> Pairs;
	float LastCorrection = 0.f;
};
