// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "AniMantisPairedAnimation.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "CQTest.h"
#include "MotionWarpingComponent.h"
#include "Support/AniMantisRuntimeTestUtils.h"

/**
 * UAniMantisPairedAnimation::PlayPaired: a pair that cannot play changes nothing. The follower used to be moved,
 * and given a motion warping component and target, before either clip was asked to play.
 */
namespace FAniMantisPairedAnimationSpecPrivate
{
	using namespace AniMantisRuntimeTest;
}

using namespace FAniMantisPairedAnimationSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisPairedAnimationSpec, "AniMantis.Runtime.PairedAnimation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;

	TEST_METHOD(APairThatCannotPlayLeavesTheFollowerAlone)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		UAnimSequence* Idle = LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s/Unarmed/MM_Idle.MM_Idle"), Anims));
		ASSERT_THAT(IsNotNull(Idle));
		const FString Graph = WriteGraph(TEXT("paired_host"), TEXT("<animantis version=\"2\">\n") + UnarmedResources()
			+ TEXT("  <graph output=\"S\">\n    <slot id=\"S\" source=\"P\" name=\"DefaultSlot\"/>\n    <sequence id=\"P\" asset=\"Idle\"/>\n  </graph>\n</animantis>\n"));
		ACharacter& Leader = SpawnManny(Spawner);
		ACharacter& Follower = SpawnManny(Spawner);
		{ const bool bOk = AddComponent(Leader).UseGraphFile(*Leader.GetMesh(), Graph); ASSERT_THAT(IsTrue(bOk)); }
		{ const bool bOk = AddComponent(Follower).UseGraphFile(*Follower.GetMesh(), Graph); ASSERT_THAT(IsTrue(bOk)); }
		Leader.SetActorLocation(FVector(0.0, 0.0, 100.0));
		Follower.SetActorLocation(FVector(500.0, 0.0, 100.0));
		const FVector Before = Follower.GetActorLocation();
		UAnimMontage* LeaderClip = UAnimMontage::CreateSlotAnimationAsDynamicMontage(Idle, TEXT("DefaultSlot"));
		// No track and no length: Montage_Play refuses it.
		UAnimMontage* Empty = NewObject<UAnimMontage>(GetTransientPackage());
		ASSERT_THAT(IsNotNull(LeaderClip));
		const FTransform Offset(FVector(100.0, 0.0, 0.0));

		ASSERT_THAT(IsFalse(UAniMantisPairedAnimation::PlayPaired(&Leader, LeaderClip, &Follower, Empty, Offset, NAME_None)));
		ASSERT_THAT(IsTrue(Follower.GetActorLocation().Equals(Before, 0.1), FString::Printf(TEXT("the follower moved to %s"), *Follower.GetActorLocation().ToCompactString())));
		ASSERT_THAT(IsFalse(UAniMantisPairedAnimation::PlayPaired(&Leader, LeaderClip, &Follower, Empty, Offset, TEXT("Pair"))));
		ASSERT_THAT(IsNull(Follower.FindComponentByClass<UMotionWarpingComponent>(), TEXT("a failed pair added a motion warping component")));

		// A pair that plays puts the follower at its offset from the leader.
		UAnimMontage* FollowerClip = UAnimMontage::CreateSlotAnimationAsDynamicMontage(Idle, TEXT("DefaultSlot"));
		ASSERT_THAT(IsTrue(UAniMantisPairedAnimation::PlayPaired(&Leader, LeaderClip, &Follower, FollowerClip, Offset, NAME_None)));
		ASSERT_THAT(IsTrue(Follower.GetActorLocation().Equals(FVector(100.0, 0.0, 100.0), 0.1), FString::Printf(TEXT("the follower stands at %s"),
			*Follower.GetActorLocation().ToCompactString())));
	}
};

#endif
