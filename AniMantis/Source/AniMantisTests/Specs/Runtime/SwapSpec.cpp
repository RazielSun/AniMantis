// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "AniMantisAnimInstance.h"
#include "AniMantisRuntimeSnapshot.h"
#include "Animation/AnimInstance.h"
#include "CQTest.h"
#include "Runtime/AniMantisMemberReader.h"
#include "Support/AniMantisRuntimeTestUtils.h"

/*
 * Graph swap and ownership: UseGraph between different graphs blends, edge inputs keep their history across a swap,
 * host pulses follow the input id, Reload never re-initializes an AnimBlueprint gameplay put on the mesh, owner
 * functions must be getters.
 */
namespace FAniMantisSwapSpecPrivate
{
	using namespace AniMantisRuntimeTest;

	constexpr float Dt = 1.f / 30.f;

	/** One sequence (Idle, Fall, ...) as the whole graph, with Extra inputs. */
	FString PoseGraph(const TCHAR* Asset, const TCHAR* Inputs = TEXT(""))
	{
		return FString::Printf(TEXT("<animantis version=\"2\">\n  <inputs>\n%s  </inputs>\n%s  <graph output=\"P\">\n    <sequence id=\"P\" asset=\"%s\"/>\n  </graph>\n</animantis>\n"),
			Inputs, *UnarmedResources(), Asset);
	}

	float InputValue(const UAniMantisGraphComponent& Component, const TCHAR* Id)
	{
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		const FAniMantisRuntimeInput* Input = Snapshot ? Snapshot->Inputs.FindByPredicate([Id](const FAniMantisRuntimeInput& Item) { return Item.Id == FName(Id); }) : nullptr;
		return Input ? Input->Value : -1.f;
	}

	/** Largest one-frame pelvis move over Frames frames after a UseGraph from the idle graph to the fall graph. */
	float SwapStep(FActorTestSpawner& Spawner, const float BlendTime, const TCHAR* Name, FString& OutError)
	{
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.GraphSwapBlendTime = BlendTime;
		if (!Component.UseGraphFile(*Character.GetMesh(), WriteGraph(FString(Name) + TEXT("_a"), PoseGraph(TEXT("Idle")))))
		{
			OutError = DiagnosticsOf(Component);
			return -1.f;
		}
		Step(Character, 4, Dt);
		FVector Last = BoneLocation(Character, TEXT("pelvis"));
		if (!Component.UseGraph(WriteGraph(FString(Name) + TEXT("_b"), PoseGraph(TEXT("Land")))))
		{
			OutError = DiagnosticsOf(Component);
			return -1.f;
		}
		float Largest = 0.f;
		for (int32 Frame = 0; Frame < 12; ++Frame)
		{
			Step(Character, 1, Dt);
			const FVector Now = BoneLocation(Character, TEXT("pelvis"));
			Largest = FMath::Max(Largest, static_cast<float>(FVector::Dist(Last, Now)));
			Last = Now;
		}
		return Largest;
	}
}

using namespace FAniMantisSwapSpecPrivate;

#define ANIMANTIS_NEEDS_MANNEQUIN() \
	if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }

TEST_CLASS_WITH_FLAGS(FAniMantisSwapSpec, "AniMantis.Runtime.Swap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;

	/** UseGraph from one stance graph to another crossfades: no frame moves the pelvis by the whole difference. */
	TEST_METHOD(UseGraphBetweenGraphsBlends)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		FString Error;
		const float Cut = SwapStep(Spawner, 0.f, TEXT("swap_cut"), Error);
		ASSERT_THAT(IsTrue(Cut >= 0.f, *Error));
		const float Blended = SwapStep(Spawner, 0.25f, TEXT("swap_blend"), Error);
		ASSERT_THAT(IsTrue(Blended >= 0.f, *Error));
		AddInfo(FString::Printf(TEXT("largest pelvis step after UseGraph idle -> land: %.2f cm without a blend, %.2f cm with 0.25 s"), Cut, Blended));
		ASSERT_THAT(IsTrue(Cut > 3.f, TEXT("the two graphs' poses differ (else the spec proves nothing)")));
		ASSERT_THAT(IsTrue(Blended < 0.5f * Cut, TEXT("the swap blend spreads the change over several frames")));
	}

	/** An owner flag held through UseGraph / Reload fires its rise edge once, not again on the new graph. */
	TEST_METHOD(EdgeInputHeldThroughASwapDoesNotFireAgain)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.bPublishSnapshot = true;
		const TCHAR* Inputs = TEXT("    <bool id=\"Crouched\" source=\"owner.bIsCrouched\" edge=\"rise\"/>\n");
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("swap_edge_a"), PoseGraph(TEXT("Idle"), Inputs))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 2, Dt);
		Character.bIsCrouched = true;
		Step(Character, 1, Dt);
		ASSERT_THAT(IsTrue(InputValue(Component, TEXT("Crouched")) == 1.f, TEXT("the rise fires")));
		Step(Character, 1, Dt);
		ASSERT_THAT(IsTrue(InputValue(Component, TEXT("Crouched")) == 0.f, TEXT("once")));
		ASSERT_THAT(IsTrue(Component.UseGraph(WriteGraph(TEXT("swap_edge_b"), PoseGraph(TEXT("Fall"), Inputs))), *DiagnosticsOf(Component)));
		Step(Character, 1, Dt);
		ASSERT_THAT(IsTrue(InputValue(Component, TEXT("Crouched")) == 0.f, TEXT("no second rise after UseGraph")));
		ASSERT_THAT(IsTrue(Component.Reload(true), *DiagnosticsOf(Component)));
		Step(Character, 1, Dt);
		ASSERT_THAT(IsTrue(InputValue(Component, TEXT("Crouched")) == 0.f, TEXT("no second rise after Reload")));
		Character.bIsCrouched = false;
		Step(Character, 1, Dt);
		Character.bIsCrouched = true;
		Step(Character, 1, Dt);
		ASSERT_THAT(IsTrue(InputValue(Component, TEXT("Crouched")) == 1.f, TEXT("a new rise still fires")));
	}

	/** A host pulse set before UseGraph lands on the same input id in a graph whose host inputs are ordered otherwise. */
	TEST_METHOD(HostPulseFollowsTheInputIdThroughASwap)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.bPublishSnapshot = true;
		const TCHAR* AB = TEXT("    <bool id=\"A\" source=\"host\" edge=\"rise\"/>\n    <bool id=\"B\" source=\"host\" edge=\"rise\"/>\n");
		const TCHAR* BA = TEXT("    <bool id=\"B\" source=\"host\" edge=\"rise\"/>\n    <bool id=\"A\" source=\"host\" edge=\"rise\"/>\n");
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("swap_pulse_a"), PoseGraph(TEXT("Idle"), AB))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 2, Dt);
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("A"), true)));
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("A"), false)));
		ASSERT_THAT(IsTrue(Component.UseGraph(WriteGraph(TEXT("swap_pulse_b"), PoseGraph(TEXT("Idle"), BA))), *DiagnosticsOf(Component)));
		Step(Character, 1, Dt);
		AddInfo(FString::Printf(TEXT("after the swap: A %.0f, B %.0f"), InputValue(Component, TEXT("A")), InputValue(Component, TEXT("B"))));
		ASSERT_THAT(IsTrue(InputValue(Component, TEXT("B")) == 0.f, TEXT("the pulse does not land on B")));
		ASSERT_THAT(IsTrue(InputValue(Component, TEXT("A")) == 1.f, TEXT("A's pulse fires on the new graph")));
	}

	/**
	 * Gameplay gives the mesh another AnimBlueprint (a weapon ABP) behind a component's back: Reload lets the mesh
	 * go without re-initializing that ABP; UseGraph takes the mesh again and gives that ABP back on release.
	 */
	TEST_METHOD(ReloadLeavesAForeignAnimBlueprintAlone)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		UClass* Foreign = LoadClass<UAnimInstance>(nullptr, UnarmedBlueprint);
		if (!Foreign)
		{
			AddInfo(TEXT("skipped: no ABP_Unarmed"));
			return;
		}
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Path = WriteGraph(TEXT("swap_foreign"), PoseGraph(TEXT("Idle")));
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 2, Dt);
		Character.GetMesh()->SetAnimInstanceClass(Foreign);
		UAnimInstance* Weapon = Character.GetMesh()->GetAnimInstance();
		ASSERT_THAT(IsTrue(Weapon && Weapon->GetClass() == Foreign));
		Step(Character, 2, Dt);
		const bool bReloaded = Component.Reload();
		ASSERT_THAT(IsFalse(bReloaded, TEXT("no graph drives the mesh: nothing to reload")));
		ASSERT_THAT(IsTrue(Character.GetMesh()->GetAnimInstance() == Weapon, TEXT("the foreign AnimBlueprint instance is untouched")));
		ASSERT_THAT(IsFalse(Component.IsGraphActive(), TEXT("the component let the mesh go")));
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		ASSERT_THAT(IsTrue(Component.IsDrivingMesh()));
		ASSERT_THAT(IsTrue(Component.DeactivateGraph()));
		ASSERT_THAT(IsTrue(Character.GetMesh()->GetAnimClass() == Foreign, TEXT("release gives the mesh back to the ABP it found")));
	}

	/** owner.<Function> binds getters only (BlueprintPure or const), not any parameterless function. */
	TEST_METHOD(OwnerFunctionsMustBeGetters)
	{
		ACharacter& Character = Spawner.SpawnActor<ACharacter>();
		FAniMantisMemberReader Reader;
		FString Why;
		ASSERT_THAT(IsTrue(FAniMantisMemberReader::Bind(*Character.GetClass(), TEXT("CanJump"), Reader, Why), *Why));
		ASSERT_THAT(IsFalse(FAniMantisMemberReader::Bind(*Character.GetClass(), TEXT("GetTickableWhenPaused"), Reader, Why), TEXT("a BlueprintCallable, non-const function is refused")));
		ASSERT_THAT(IsTrue(Why.Contains(TEXT("BlueprintPure")), *Why));
	}
};

#undef ANIMANTIS_NEEDS_MANNEQUIN
#endif
