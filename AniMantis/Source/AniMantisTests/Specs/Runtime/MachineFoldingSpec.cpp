// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "Animation/AnimSequence.h"
#include "Animation/BlendProfile.h"
#include "Animation/Skeleton.h"
#include "CQTest.h"
#include "Compiler/AniMantisCompiler.h"
#include "Support/AniMantisRuntimeTestUtils.h"

/**
 * State machines: `from` lists a subset of states, a `conduit`
 * folds into the transitions that lead to it (conditions joined by "and", the outgoing
 * transition's blend), and a crossfade takes a blend profile, blending each bone on its own clock.
 */
namespace FAniMantisMachineFoldingSpecPrivate
{
	using namespace AniMantisRuntimeTest;

	FString Machine(const FString& Inputs, const FString& Body)
	{
		return TEXT("<animantis version=\"2\">\n  <inputs>\n") + Inputs + TEXT("  </inputs>\n") + UnarmedResources()
			+ TEXT("  <graph output=\"M\">\n    <state_machine id=\"M\">\n      <state id=\"Idle\" pose=\"IdleP\"/>\n      <state id=\"Run\" pose=\"RunP\"/>\n")
			+ TEXT("      <state id=\"Jump\" pose=\"JumpP\"/>\n      <state id=\"Fall\" pose=\"FallP\"/>\n") + Body
			+ TEXT("    </state_machine>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <sequence id=\"RunP\" asset=\"Land\"/>\n    <sequence id=\"JumpP\" asset=\"Jump\"/>\n    <sequence id=\"FallP\" asset=\"Fall\"/>\n  </graph>\n</animantis>\n");
	}

	const TCHAR* Bools = TEXT("    <bool id=\"Go\" source=\"host\"/>\n    <bool id=\"Up\" source=\"host\"/>\n    <bool id=\"Alt\" source=\"host\"/>\n");
}

using namespace FAniMantisMachineFoldingSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisMachineFoldingSpec, "AniMantis.Runtime.MachineFolding",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;

	TEST_METHOD(SourceListsAndConduitsFoldIntoPlainTransitions)
	{
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Definition = AniMantisCompiler::CompileString(TEXT("machine_folding.xml"), Machine(Bools,
			TEXT("      <conduit id=\"Selector\"/>\n")
			TEXT("      <transition from=\"Idle Run\" to=\"Selector\" when=\"Go or Alt\" blend=\"0.3\"/>\n")
			TEXT("      <transition from=\"Selector\" to=\"Jump\" when=\"Up\" blend=\"0.1\"/>\n")
			TEXT("      <transition from=\"Selector\" to=\"Fall\" when=\"not Up\" blend=\"0.4\"/>\n")), Out);
		ASSERT_THAT(IsTrue(Definition.IsValid() && !Out.HasErrors(), Out.Items.Num() ? *Out.Items[0].ToString() : TEXT("no definition")));
		const FAniMantisMachineDesc& M = Definition->Machines[0];
		ASSERT_THAT(AreEqual(4, M.States.Num()));
		ASSERT_THAT(AreEqual(4, M.Transitions.Num()));
		auto Pair = [&M](int32 Index) { return M.States[M.Transitions[Index].From].Id.ToString() + TEXT(">") + M.States[M.Transitions[Index].To].Id.ToString(); };
		ASSERT_THAT(AreEqual(FString(TEXT("Idle>Jump")), Pair(0)));
		ASSERT_THAT(AreEqual(FString(TEXT("Idle>Fall")), Pair(1)));
		ASSERT_THAT(AreEqual(FString(TEXT("Run>Jump")), Pair(2)));
		ASSERT_THAT(AreEqual(FString(TEXT("Run>Fall")), Pair(3)));
		// (Go or Alt) and Up = Go and Up or Alt and Up: four terms, the third starts a disjunct; the outgoing blend.
		const TArray<FAniMantisConditionTerm>& Condition = M.Transitions[0].Condition;
		ASSERT_THAT(AreEqual(4, Condition.Num()));
		ASSERT_THAT(IsTrue(!Condition[0].bOrBefore && !Condition[1].bOrBefore && Condition[2].bOrBefore && !Condition[3].bOrBefore));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(M.Transitions[0].BlendTime, 0.1f) && FMath::IsNearlyEqual(M.Transitions[1].BlendTime, 0.4f)));

		FAniMantisDiagnosticList Bad;
		AniMantisCompiler::CompileString(TEXT("x.xml"), Machine(Bools, TEXT("      <transition from=\"Idle Nope\" to=\"Jump\" when=\"Go\"/>\n")), Bad);
		ASSERT_THAT(IsTrue(Bad.HasErrors(), TEXT("a listed source that names no state is an error")));
	}

	TEST_METHOD(AConduitTakesTheMachineStraightToItsTarget)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Xml = Machine(Bools, TEXT("      <conduit id=\"Selector\"/>\n")
			TEXT("      <transition from=\"Idle Run\" to=\"Selector\" when=\"Go\"/>\n")
			TEXT("      <transition from=\"Selector\" to=\"Jump\" when=\"Up\" blend=\"0\"/>\n")
			TEXT("      <transition from=\"Selector\" to=\"Fall\" when=\"not Up\" blend=\"0\"/>\n"));
		{ const bool bOk = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("conduit"), Xml)); ASSERT_THAT(IsTrue(bOk, *DiagnosticsOf(Component))); }
		Step(Character, 2);
		ASSERT_THAT(AreEqual(FName(TEXT("Idle")), Component.GetCurrentState(TEXT("M"))));
		Component.SetBoolInput(TEXT("Up"), false);
		Component.SetBoolInput(TEXT("Go"), true);
		Step(Character, 2);
		AddInfo(FString::Printf(TEXT("Go without Up: %s"), *Component.GetCurrentState(TEXT("M")).ToString()));
		ASSERT_THAT(AreEqual(FName(TEXT("Fall")), Component.GetCurrentState(TEXT("M"))));
	}

	TEST_METHOD(TimeRemainingLooksThroughALayerToItsClip)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		// The automatic rule over a layer: the layer state ends when the linked graph's clip does.
		const FString Layer = WriteGraph(TEXT("tr_layer"), TEXT("<animantis version=\"2\">\n") + UnarmedResources()
			+ TEXT("  <graph output=\"P\">\n    <sequence id=\"P\" asset=\"Land\" loop=\"false\"/>\n  </graph>\n</animantis>\n"));
		const FString Host = TEXT("<animantis version=\"2\">\n") + UnarmedResources().Replace(TEXT("  </resources>\n"),
				*FString::Printf(TEXT("    <layer_graph id=\"LandLayer\" path=\"%s\"/>\n  </resources>\n"), *Layer))
			+ TEXT("  <graph output=\"M\">\n    <state_machine id=\"M\">\n      <state id=\"A\" pose=\"L\"/>\n      <state id=\"B\" pose=\"IdleP\"/>\n")
			+ TEXT("      <transition from=\"A\" to=\"B\" when=\"time_remaining le 0.1\" blend=\"0\"/>\n    </state_machine>\n")
			+ TEXT("    <layer id=\"L\" graph=\"LandLayer\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>\n  </graph>\n</animantis>\n");
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		{ const bool bOk = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("tr_host"), Host)); ASSERT_THAT(IsTrue(bOk, *DiagnosticsOf(Component))); }
		Step(Character, 3);
		ASSERT_THAT(AreEqual(FName(TEXT("A")), Component.GetCurrentState(TEXT("M"))));
		UAnimSequence* Land = LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s/Unarmed/Jump/MM_Land.MM_Land"), Anims));
		ASSERT_THAT(IsNotNull(Land));
		Step(Character, FMath::CeilToInt(Land->GetPlayLength() * 30.f) + 2);
		AddInfo(FString::Printf(TEXT("after the %.2f s Land clip: %s"), Land->GetPlayLength(), *Component.GetCurrentState(TEXT("M")).ToString()));
		ASSERT_THAT(AreEqual(FName(TEXT("B")), Component.GetCurrentState(TEXT("M"))));
	}

	TEST_METHOD(ACrossfadeWithAProfileBlendsEachBoneOnItsOwnClock)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SK_Mannequin.SK_Mannequin"));
		ASSERT_THAT(IsNotNull(Skeleton));
		const FName ProfileName(TEXT("AniMantisTestFastHand"));
		UBlendProfile* Profile = Skeleton->GetBlendProfile(ProfileName);
		if (!Profile)
		{
			Profile = Skeleton->CreateNewBlendProfile(ProfileName);
		}
		ASSERT_THAT(IsNotNull(Profile));
		Profile->Mode = EBlendProfileMode::TimeFactor;
		Profile->SetBoneBlendScale(FName(TEXT("hand_r")), 0.1f, false, true);
		ON_SCOPE_EXIT { Skeleton->BlendProfiles.Remove(Profile); };
		auto Graph = [](const TCHAR* ProfileAttribute)
		{
			return Machine(Bools, FString::Printf(TEXT("      <transition from=\"Idle\" to=\"Fall\" when=\"Go\" blend=\"0.5\"%s/>\n"), ProfileAttribute));
		};
		ACharacter& Plain = SpawnManny(Spawner);
		ACharacter& Profiled = SpawnManny(Spawner);
		ACharacter& Fallen = SpawnManny(Spawner);
		UAniMantisGraphComponent& PlainGraph = AddComponent(Plain);
		UAniMantisGraphComponent& ProfiledGraph = AddComponent(Profiled);
		UAniMantisGraphComponent& FallenGraph = AddComponent(Fallen);
		{ const bool bOk = PlainGraph.UseGraphFile(*Plain.GetMesh(), WriteGraph(TEXT("xf_plain"), Graph(TEXT("")))); ASSERT_THAT(IsTrue(bOk, *DiagnosticsOf(PlainGraph))); }
		{ const bool bOk = ProfiledGraph.UseGraphFile(*Profiled.GetMesh(), WriteGraph(TEXT("xf_profile"), Graph(TEXT(" profile=\"AniMantisTestFastHand\"")))); ASSERT_THAT(IsTrue(bOk, *DiagnosticsOf(ProfiledGraph))); }
		{ const bool bOk = FallenGraph.UseGraphFile(*Fallen.GetMesh(), WriteGraph(TEXT("xf_fallen"), Graph(TEXT(" profile=\"AniMantisTestFastHand\"")))); ASSERT_THAT(IsTrue(bOk, *DiagnosticsOf(FallenGraph))); }
		Step(Plain, 5);
		Step(Profiled, 5);
		Step(Fallen, 5);
		PlainGraph.SetBoolInput(TEXT("Go"), true);
		ProfiledGraph.SetBoolInput(TEXT("Go"), true);
		FallenGraph.SetBoolInput(TEXT("Go"), true);
		Step(Plain, 4);
		Step(Profiled, 4);
		Step(Fallen, 30);
		auto Turn = [](const ACharacter& A, const ACharacter& B, const TCHAR* Bone)
		{
			return FMath::RadiansToDegrees(A.GetMesh()->GetBoneQuaternion(Bone).AngularDistance(B.GetMesh()->GetBoneQuaternion(Bone)));
		};
		const double Right = Turn(Plain, Profiled, TEXT("hand_r"));
		const double Left = Turn(Plain, Profiled, TEXT("hand_l"));
		AddInfo(FString::Printf(TEXT("0.13 s into a 0.5 s crossfade: right hands %.2f degrees apart (hand_r 10x faster with the profile), left hands %.2f"), Right, Left));
		ASSERT_THAT(IsTrue(Right > 2.0, TEXT("the profiled bone is further along")));
		ASSERT_THAT(IsTrue(Left < 0.5, TEXT("the other bones blend as without the profile")));
		ASSERT_THAT(AreEqual(FName(TEXT("Fall")), FallenGraph.GetCurrentState(TEXT("M"))));
	}
};

#endif
