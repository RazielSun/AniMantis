// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "AniMantisAnimInstance.h"
#include "AniMantisRuntimeSnapshot.h"
#include "CQTest.h"
#include "Support/AniMantisRuntimeTestUtils.h"

/*
 * M5: smoothed float inputs (<float rise fall>, half-lives). The smoothing runs in the anim update (the worker with
 * parallel animation), restarts at the source value after a re-initialization and resumes after AniMantis.Reload.
 */
namespace FAniMantisSmoothingSpecPrivate
{
	using namespace AniMantisRuntimeTest;

	constexpr float Dt = 0.025f;

	FString SmoothedGraph()
	{
		return TEXT("<animantis version=\"2\">\n  <inputs>\n")
			TEXT("    <float id=\"E\" source=\"host\" rise=\"0.5\" fall=\"0.5\"/>\n")
			TEXT("    <float id=\"F\" source=\"host\" default=\"1\" rise=\"0.5\" fall=\"0.5\"/>\n")
			TEXT("    <float id=\"G\" source=\"host\" default=\"1\" rise=\"1\" fall=\"0.25\"/>\n")
			TEXT("    <float id=\"Raw\" source=\"host\"/>\n")
			TEXT("  </inputs>\n") + UnarmedResources() + TEXT(R"(  <graph output="M">
    <blend2 id="M" a="IdleP" b="FallP" alpha="E"/>
    <sequence id="IdleP" asset="Idle"/>
    <sequence id="FallP" asset="Fall"/>
  </graph>
</animantis>
)");
	}

	float InputValue(const UAniMantisGraphComponent& Component, const TCHAR* Id)
	{
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		const FAniMantisRuntimeInput* Input = Snapshot ? Snapshot->Inputs.FindByPredicate([Id](const FAniMantisRuntimeInput& Item) { return Item.Id == FName(Id); }) : nullptr;
		return Input ? Input->Value : -1.f;
	}
}

using namespace FAniMantisSmoothingSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisSmoothingSpec, "AniMantis.Runtime.Smoothing",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;

	TEST_METHOD(StepResponseHalfLifeSymmetryResetAndReload)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.bPublishSnapshot = true;
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("smoothing"), SmoothedGraph())); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }

		// The first update starts at the source value (no ramp from zero).
		Step(Character, 1, Dt);
		ASSERT_THAT(IsTrue(InputValue(Component, TEXT("E")) == 0.f && InputValue(Component, TEXT("F")) == 1.f && InputValue(Component, TEXT("G")) == 1.f,
			*FString::Printf(TEXT("first update takes the source: E %f F %f G %f"), InputValue(Component, TEXT("E")), InputValue(Component, TEXT("F")), InputValue(Component, TEXT("G")))));

		// Steps: E 0 -> 1 and F 1 -> 0 (half-life 0.5 s both ways), G 1 -> 0 (fall half-life 0.25 s), Raw unsmoothed.
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("E"), 1.f) && Component.SetFloatInput(TEXT("F"), 0.f) && Component.SetFloatInput(TEXT("G"), 0.f)
			&& Component.SetFloatInput(TEXT("Raw"), 1.f)));
		Step(Character, 10, Dt);
		const float GQuarter = InputValue(Component, TEXT("G"));
		ASSERT_THAT(IsTrue(InputValue(Component, TEXT("Raw")) == 1.f, TEXT("an input without rise / fall follows at once")));
		Step(Character, 10, Dt);
		const float E = InputValue(Component, TEXT("E"));
		const float F = InputValue(Component, TEXT("F"));
		AddInfo(FString::Printf(TEXT("after 0.5 s: E %.4f (rise 0 -> 1), F %.4f (fall 1 -> 0); G %.4f after 0.25 s (fall half-life 0.25)"), E, F, GQuarter));
		ASSERT_THAT(IsTrue(FMath::Abs(E - 0.5f) <= 0.02f, TEXT("one half-life covers half the step (rise)")));
		ASSERT_THAT(IsTrue(FMath::Abs(F - 0.5f) <= 0.02f, TEXT("one half-life covers half the step (fall)")));
		ASSERT_THAT(IsTrue(FMath::Abs(E + F - 1.f) <= 0.002f, TEXT("rise and fall with the same half-life are symmetric")));
		ASSERT_THAT(IsTrue(FMath::Abs(GQuarter - 0.5f) <= 0.02f, TEXT("the fall half-life applies while falling")));

		// A re-initialization (mesh swap, animation mode change) starts again at the source value.
		Character.GetMesh()->InitializeAnimScriptInstance(true);
		Step(Character, 1, Dt);
		ASSERT_THAT(IsTrue(InputValue(Component, TEXT("E")) == 1.f && InputValue(Component, TEXT("F")) == 0.f,
			*FString::Printf(TEXT("reset on reinit: E %f F %f"), InputValue(Component, TEXT("E")), InputValue(Component, TEXT("F")))));

		// A reload carries the smoothed value over: E falls from 1 for 0.25 s, then resumes after the reload.
		ASSERT_THAT(IsTrue(Component.SetFloatInput(TEXT("E"), 0.f)));
		Step(Character, 10, Dt);
		const float Before = InputValue(Component, TEXT("E"));
		ASSERT_THAT(IsTrue(FMath::Abs(Before - FMath::Exp2(-0.5f)) <= 0.02f, *FString::Printf(TEXT("E %f after 0.25 s of a 0.5 s fall"), Before)));
		ASSERT_THAT(IsTrue(Component.Reload(), *DiagnosticsOf(Component)));
		Step(Character, 1, Dt);
		const float After = InputValue(Component, TEXT("E"));
		AddInfo(FString::Printf(TEXT("reload: E %.4f before, %.4f one update after"), Before, After));
		ASSERT_THAT(IsTrue(FMath::Abs(After - Before * FMath::Exp2(-Dt / 0.5f)) <= 0.005f, TEXT("the reload resumes the smoothed value")));
		// The carry-over is the reload's alone: a later re-initialization starts at the source again.
		Character.GetMesh()->InitializeAnimScriptInstance(true);
		Step(Character, 1, Dt);
		ASSERT_THAT(IsTrue(InputValue(Component, TEXT("E")) == 0.f));
	}
};
#endif
