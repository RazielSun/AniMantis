// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "CQTest.h"
#include "Runtime/AniMantisOffsetRoot.h"

/*
 * motion_matching offset_root: the offset's arithmetic (AniMantisOffsetRoot::Step). The root keeps its world yaw when the
 * component turns, the clips' root motion turns it back, and the hold mode lets a clip only consume the offset.
 */
TEST_CLASS_WITH_FLAGS(FAniMantisOffsetRootStepSpec, "AniMantis.Runtime.OffsetRootStep",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TEST_METHOD(AComponentTurnLeavesTheRootBehind)
	{
		// Held, no clip turn: the whole turn stays as the offset, of the opposite sign, up to the clamp.
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(AniMantisOffsetRoot::Step(0.f, 60.f, 0.f, true, 0.12f, 90.f, 1.f / 60.f), -60.f)));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(AniMantisOffsetRoot::Step(-60.f, 60.f, 0.f, true, 0.12f, 90.f, 1.f / 60.f), -90.f), TEXT("clamped")));
	}

	TEST_METHOD(HeldTheClipOnlyConsumesTheOffset)
	{
		// Offset -90 (the component turned right): a clip turning right 20 consumes 20; one turning left does nothing;
		// one turning right past the offset stops at zero.
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(AniMantisOffsetRoot::Step(-90.f, 0.f, 20.f, true, 0.12f, 180.f, 1.f / 60.f), -70.f)));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(AniMantisOffsetRoot::Step(-90.f, 0.f, -20.f, true, 0.12f, 180.f, 1.f / 60.f), -90.f)));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(AniMantisOffsetRoot::Step(-10.f, 0.f, 25.f, true, 0.12f, 180.f, 1.f / 60.f), 0.f)));
	}

	TEST_METHOD(InterpolatedTheOffsetDecaysByItsHalfLife)
	{
		// One half-life halves it (the stock damper's approximation, within a degree); the clip's turn applies whole first.
		const float Half = AniMantisOffsetRoot::Step(-80.f, 0.f, 0.f, false, 0.12f, 180.f, 0.12f);
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Half, -40.f, 1.f), FString::Printf(TEXT("%.2f"), Half)));
		const float WithClip = AniMantisOffsetRoot::Step(-80.f, 0.f, 20.f, false, 0.12f, 180.f, 0.12f);
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(WithClip, -30.f, 1.f), FString::Printf(TEXT("%.2f"), WithClip)));
	}

	TEST_METHOD(AccumulatedItNeverDecays)
	{
		// Accumulate (a negative half-life): the component's turn and the clip's add up, nothing pulls it back.
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(AniMantisOffsetRoot::Step(-80.f, 0.f, 0.f, false, -1.f, 180.f, 1.f), -80.f)));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(AniMantisOffsetRoot::Step(-80.f, 10.f, 30.f, false, -1.f, 180.f, 0.1f), -60.f)));
	}

	TEST_METHOD(HeldItDecaysOnlyByTheHoldHalfLife)
	{
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(AniMantisOffsetRoot::Step(-80.f, 0.f, 0.f, true, 0.12f, 180.f, 0.4f, 0.f), -80.f), TEXT("no hold half-life: kept")));
		const float Half = AniMantisOffsetRoot::Step(-80.f, 0.f, 0.f, true, 0.12f, 180.f, 0.4f, 0.4f);
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Half, -40.f, 1.f), FString::Printf(TEXT("%.2f"), Half)));
	}

	TEST_METHOD(TheRootRunsOnByTheClipAndIsPulledBack)
	{
		// The capsule stopped (no move); the clip's root moved 10 cm: the root runs on by it, then half of it decays per
		// half-life, within the clamp; the capsule moving on alone leaves the root behind by as much.
		const FVector2D Ran = AniMantisOffsetRoot::StepTranslation(FVector2D::ZeroVector, FVector2D::ZeroVector, FVector2D(10.0, 0.0), 0.f, 40.f, 1.f / 60.f);
		ASSERT_THAT(IsTrue(Ran.Equals(FVector2D(10.0, 0.0), 0.01)));
		const FVector2D Half = AniMantisOffsetRoot::StepTranslation(FVector2D(20.0, 0.0), FVector2D::ZeroVector, FVector2D::ZeroVector, 0.1f, 40.f, 0.1f);
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Half.X, 10.0, 0.5), FString::Printf(TEXT("%.2f"), Half.X)));
		ASSERT_THAT(IsTrue(AniMantisOffsetRoot::StepTranslation(FVector2D::ZeroVector, FVector2D(0.0, 60.0), FVector2D::ZeroVector, 0.f, 40.f, 0.1f).Equals(FVector2D(0.0, -40.0), 0.01),
			TEXT("clamped")));
		ASSERT_THAT(IsTrue(AniMantisOffsetRoot::StepTranslation(FVector2D(30.0, 0.0), FVector2D(500.0, 0.0), FVector2D::ZeroVector, 0.1f, 40.f, 0.016f).IsZero(), TEXT("teleport clears")));
	}

	TEST_METHOD(TurnsWrapAroundAndBadInputResets)
	{
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(AniMantisOffsetRoot::Step(170.f, -20.f, 0.f, true, 0.12f, 180.f, 1.f / 60.f), -170.f), TEXT("190 wraps to -170")));
		ASSERT_THAT(IsTrue(AniMantisOffsetRoot::Step(NAN, 0.f, 0.f, true, 0.12f, 90.f, 1.f / 60.f) == 0.f));
	}
};
#endif
