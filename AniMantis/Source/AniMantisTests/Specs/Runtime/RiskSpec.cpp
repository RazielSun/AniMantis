// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "AniMantisAnimInstance.h"
#include "AniMantisGraphAsset.h"
#include "AniMantisRuntimeSnapshot.h"
#include "AniMantisSettings.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimNode_Inertialization.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimNodeFunctionRef.h"
#include "Animation/Skeleton.h"
#include "Runtime/AniMantisFoldedData.h"
#include "Runtime/AniMantisResolver.h"
#include "Compiler/AniMantisCompiler.h"
#include "Compiler/AniMantisConditionCompiler.h"
#include "CQTest.h"
#include "HAL/IConsoleManager.h"
#include "Support/AniMantisRuntimeTestUtils.h"
#include "UObject/GarbageCollection.h"
#include "UObject/UObjectGlobals.h"

/*
 * Regressions once found in a risk review: graph swap without re-initializing the anim instance, mesh / skeleton
 * changes, the root motion mode of the replaced AnimBlueprint, cache weight, graph assets that stay loaded, several
 * SlotAliases per slot, and the low items
 * (edge pulses between updates, inertialization history under skipped evaluation, stale compile caches).
 */
namespace FAniMantisRiskSpecPrivate
{
	using namespace AniMantisRuntimeTest;

	constexpr float Dt = 1.f / 30.f;

	/** A slot named Slot over one sequence (resources: the unarmed set). */
	FString SlotGraph(const TCHAR* Slot, const TCHAR* Asset)
	{
		return FString::Printf(TEXT("<animantis version=\"2\">\n%s  <graph output=\"S\">\n    <slot id=\"S\" name=\"%s\" source=\"P\"/>\n    <sequence id=\"P\" asset=\"%s\"/>\n  </graph>\n</animantis>\n"),
			*UnarmedResources(), Slot, Asset);
	}

	UAnimSequence* Clip(const TCHAR* Name)
	{
		return LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s/Unarmed/%s"), Anims, Name));
	}

	/** A copy of the mannequin on a copy of its skeleton (compatible with the original or not). */
	USkeletalMesh* MannyOnSkeletonCopy(const bool bCompatible)
	{
		USkeletalMesh* Original = LoadObject<USkeletalMesh>(nullptr, AniMantisRuntimeTest::Manny);
		USkeleton* Skeleton = Original ? Original->GetSkeleton() : nullptr;
		if (!Skeleton)
		{
			return nullptr;
		}
		USkeleton* Copy = DuplicateObject<USkeleton>(Skeleton, GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), USkeleton::StaticClass(), TEXT("AniMantisRiskSkeleton")));
		if (bCompatible)
		{
			Copy->AddCompatibleSkeleton(Skeleton);
		}
		USkeletalMesh* Mesh = DuplicateObject<USkeletalMesh>(Original, GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass(), TEXT("AniMantisRiskManny")));
		Mesh->SetSkeleton(Copy);
		return Mesh;
	}

	const UScriptStruct* MatcherStruct()
	{
		return FindObject<UScriptStruct>(nullptr, TEXT("/Script/PoseSearch.AnimNode_MotionMatching"));
	}

	/** The folded properties AniMantis supplies for the matcher (AniMantisGraphInstance.cpp, AttachMatcherFolded). */
	TArray<FName> MatcherFoldNames()
	{
		return {TEXT("BlendParameters"), TEXT("BlendParametersDeltaThreshold"), TEXT("GroupName"), TEXT("GroupRole"),
			TEXT("bOverridePositionWhenJoiningSyncGroupAsLeader"), TEXT("BlendspaceUpdateMode"), TEXT("Method"), TEXT("bIgnoreForRelevancyTest"),
			TEXT("OnMotionMatchingStateUpdated")};
	}

	/** Restores the folded-data overrides and cooked layouts a spec changed. */
	struct FFoldedReset
	{
		~FFoldedReset()
		{
			UAniMantisFoldedData::SetTableOverridesForTest(false, {});
			UAniMantisFoldedData::ResetCookedLayoutsForTest();
		}
	};

	/** Attaches folded data with Names to a fresh matcher node; bOutNodeData: whether the node got folded data. */
	bool TryAttachMatcher(const UScriptStruct& Struct, const TArray<FName>& Names, FString& OutWhy, bool& bOutNodeData)
	{
		// The node and its values only need to live through Attach (nothing runs it); one value slot per name.
		static uint8 Storage[9][64] = {};
		UAniMantisFoldedData* Folded = NewObject<UAniMantisFoldedData>(GetTransientPackage());
		TArray<uint8> Node;
		Node.SetNumZeroed(Struct.GetStructureSize());
		Struct.InitializeStruct(Node.GetData());
		UAniMantisFoldedData::FValues Values;
		for (int32 Index = 0; Index < Names.Num() && Index < UE_ARRAY_COUNT(Storage); ++Index)
		{
			Values.Add({Names[Index], Storage[Index]});
		}
		OutWhy.Reset();
		const bool bAttached = Folded->Attach(*reinterpret_cast<FAnimNode_Base*>(Node.GetData()), Struct, Values, OutWhy);
		bOutNodeData = UAniMantisFoldedData::HasNodeDataForTest(*reinterpret_cast<const FAnimNode_Base*>(Node.GetData()));
		Struct.DestroyStruct(Node.GetData());
		return bAttached;
	}

	uint64 Serial(const UAniMantisGraphComponent& Component)
	{
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		return Snapshot ? Snapshot->UpdateSerial : 0;
	}

	const FAniMantisRuntimeNode* Node(const UAniMantisGraphComponent& Component, const TCHAR* Id)
	{
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		return Snapshot ? Snapshot->Nodes.FindByPredicate([Id](const FAniMantisRuntimeNode& Item) { return Item.Id == FName(Id); }) : nullptr;
	}

	float InputValue(const UAniMantisGraphComponent& Component, const TCHAR* Id)
	{
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		const FAniMantisRuntimeInput* Input = Snapshot ? Snapshot->Inputs.FindByPredicate([Id](const FAniMantisRuntimeInput& Item) { return Item.Id == FName(Id); }) : nullptr;
		return Input ? Input->Value : -1.f;
	}

	/** Restores the project's SlotAliases when a spec ends. */
	struct FAliasGuard
	{
		TMap<FName, FName> Saved = GetDefault<UAniMantisSettings>()->SlotAliases;
		~FAliasGuard() { GetMutableDefault<UAniMantisSettings>()->SlotAliases = Saved; }
	};

	/** A condition compiler that refuses everything (to tell a recompile from a cached definition). */
	struct FRefusingCompiler : IAniMantisConditionCompiler
	{
		virtual EAniMantisConditionResult Compile(FStringView, const FAniMantisConditionEnv&, TArray<FAniMantisConditionTerm>&, FAniMantisConditionError& OutError) const override
		{
			OutError.Message = TEXT("refused");
			return EAniMantisConditionResult::Error;
		}
	};
}

using namespace FAniMantisRiskSpecPrivate;

#define ANIMANTIS_NEEDS_MANNEQUIN() \
	if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }

TEST_CLASS_WITH_FLAGS(FAniMantisRiskSpec, "AniMantis.Runtime.Risk",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;

	/** UseGraph and Reload swap the graph inside the proxy; a playing montage keeps playing, uninterrupted. */
	TEST_METHOD(UseGraphAndReloadKeepAPlayingMontage)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString A = WriteGraph(TEXT("risk_montage_a"), SlotGraph(TEXT("DefaultSlot"), TEXT("Idle")));
		const FString B = WriteGraph(TEXT("risk_montage_b"), SlotGraph(TEXT("DefaultSlot"), TEXT("Fall")));
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), A); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 3, Dt);
		UAnimInstance* Instance = Character.GetMesh()->GetAnimInstance();
		UAnimMontage* Montage = Instance->PlaySlotAnimationAsDynamicMontage(Clip(TEXT("Jump/MM_Land.MM_Land")), TEXT("DefaultSlot"), 0.1f, 0.1f, 0.25f, 1);
		ASSERT_THAT(IsNotNull(Montage));
		int32 Ended = 0;
		bool bInterrupted = false;
		FOnMontageEnded OnEnded = FOnMontageEnded::CreateLambda([&Ended, &bInterrupted](UAnimMontage*, const bool bWasInterrupted) { ++Ended; bInterrupted |= bWasInterrupted; });
		Instance->Montage_SetEndDelegate(OnEnded, Montage);
		Step(Character, 6, Dt);
		const float Before = Instance->Montage_GetPosition(Montage);
		ASSERT_THAT(IsTrue(Component.UseGraph(B), *DiagnosticsOf(Component)));
		Step(Character, 3, Dt);
		AddInfo(FString::Printf(TEXT("after UseGraph: same instance %d, playing %d, position %.3f -> %.3f, slot weight %.2f, ended %d (interrupted %d)"),
			Character.GetMesh()->GetAnimInstance() == Instance, Instance->Montage_IsPlaying(Montage), Before, Instance->Montage_GetPosition(Montage),
			Instance->GetSlotMontageGlobalWeight(TEXT("DefaultSlot")), Ended, bInterrupted));
		ASSERT_THAT(IsTrue(Character.GetMesh()->GetAnimInstance() == Instance, TEXT("the anim instance is kept")));
		ASSERT_THAT(IsTrue(Instance->Montage_IsPlaying(Montage), TEXT("the montage plays on after UseGraph")));
		ASSERT_THAT(AreEqual(0, Ended));
		ASSERT_THAT(IsTrue(Instance->Montage_GetPosition(Montage) > Before, TEXT("the montage advanced")));
		ASSERT_THAT(IsTrue(Instance->GetSlotMontageGlobalWeight(TEXT("DefaultSlot")) > 0.5f, TEXT("the new graph's slot shows it")));
		ASSERT_THAT(IsTrue(Component.Reload(), *DiagnosticsOf(Component)));
		Step(Character, 3, Dt);
		ASSERT_THAT(IsTrue(Instance->Montage_IsPlaying(Montage), TEXT("the montage plays on after Reload")));
		ASSERT_THAT(AreEqual(0, Ended));
		ASSERT_THAT(IsTrue(Instance->GetSlotMontageGlobalWeight(TEXT("DefaultSlot")) > 0.5f));
	}

	/** A mesh swap onto a skeleton the graph was not resolved for drops the graph (no stale graph keeps running). */
	TEST_METHOD(MeshOnAnIncompatibleSkeletonDropsTheGraph)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("risk_skeleton"), SlotGraph(TEXT("DefaultSlot"), TEXT("Idle")))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 3, Dt);
		USkeletalMesh* Other = MannyOnSkeletonCopy(false);
		ASSERT_THAT(IsNotNull(Other));
		Character.GetMesh()->SetSkeletalMesh(Other);
		const uint64 After = Serial(Component);
		Step(Character, 3, Dt);
		const UAniMantisAnimInstance* Instance = Cast<UAniMantisAnimInstance>(Character.GetMesh()->GetAnimInstance());
		AddInfo(FString::Printf(TEXT("incompatible skeleton: complete graph %d, updates after the swap %llu"), Instance && Instance->HasCompleteGraph(), Serial(Component) - After));
		ASSERT_THAT(IsTrue(Instance && !Instance->HasCompleteGraph()));
		ASSERT_THAT(AreEqual(After, Serial(Component), TEXT("the old graph does not run on the new skeleton")));
		// The component knows: it is not driving the mesh, it is stalled, and says why.
		ASSERT_THAT(IsFalse(Component.IsDrivingMesh(), TEXT("a mesh with no graph running counts as driven")));
		ASSERT_THAT(IsTrue(Component.HasStalledGraph()));
		ASSERT_THAT(IsTrue(Component.GetLastDiagnostics().Items.ContainsByPredicate([](const FAniMantisDiagnostic& Item) { return Item.Code == EAniMantisDiagnosticCode::InitFailed; }),
			*DiagnosticsOf(Component)));
		ASSERT_THAT(IsFalse(Component.Reload()));
		Step(Character, 2, Dt);
		ASSERT_THAT(IsTrue(Component.DeactivateGraph()));
		ASSERT_THAT(IsFalse(Component.HasStalledGraph()));
	}

	/** A skeleton the resolver accepts as compatible keeps the graph running. */
	TEST_METHOD(MeshOnACompatibleSkeletonKeepsTheGraph)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("risk_skeleton"), SlotGraph(TEXT("DefaultSlot"), TEXT("Idle")))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 3, Dt);
		USkeletalMesh* Other = MannyOnSkeletonCopy(true);
		ASSERT_THAT(IsNotNull(Other));
		Character.GetMesh()->SetSkeletalMesh(Other);
		const uint64 After = Serial(Component);
		Step(Character, 3, Dt);
		const UAniMantisAnimInstance* Instance = Cast<UAniMantisAnimInstance>(Character.GetMesh()->GetAnimInstance());
		AddInfo(FString::Printf(TEXT("compatible skeleton: complete graph %d, updates after the swap %llu"), Instance && Instance->HasCompleteGraph(), Serial(Component) - After));
		ASSERT_THAT(IsTrue(Instance && Instance->HasCompleteGraph(), TEXT("a compatible skeleton keeps the graph")));
		ASSERT_THAT(IsTrue(Serial(Component) > After));
	}

	/** The AniMantis instance takes the replaced AnimBlueprint's root motion mode, also after a re-initialization. */
	TEST_METHOD(RootMotionModeOfTheReplacedAnimBlueprintCarriesOver)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		UClass* Blueprint = LoadClass<UAnimInstance>(nullptr, UnarmedBlueprint);
		if (!Blueprint)
		{
			AddInfo(TEXT("skipped: no ABP_Unarmed"));
			return;
		}
		ACharacter& Character = SpawnManny(Spawner, Blueprint);
		Step(Character, 1, Dt);
		Character.GetMesh()->GetAnimInstance()->RootMotionMode = ERootMotionMode::RootMotionFromEverything;
		UAniMantisGraphComponent& Component = AddComponent(Character);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("risk_root"), SlotGraph(TEXT("DefaultSlot"), TEXT("Idle")))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 1, Dt);
		AddInfo(FString::Printf(TEXT("root motion mode after adoption: %d (ABP instance had %d)"), static_cast<int32>(Character.GetMesh()->GetAnimInstance()->RootMotionMode.GetValue()),
			static_cast<int32>(ERootMotionMode::RootMotionFromEverything)));
		ASSERT_THAT(AreEqual(static_cast<int32>(ERootMotionMode::RootMotionFromEverything), static_cast<int32>(Character.GetMesh()->GetAnimInstance()->RootMotionMode.GetValue())));
		Character.GetMesh()->InitializeAnimScriptInstance(true);
		Step(Character, 1, Dt);
		ASSERT_THAT(AreEqual(static_cast<int32>(ERootMotionMode::RootMotionFromEverything), static_cast<int32>(Character.GetMesh()->GetAnimInstance()->RootMotionMode.GetValue())));
		ASSERT_THAT(IsTrue(Component.DeactivateGraph()));
		ASSERT_THAT(IsTrue(Character.GetMesh()->GetAnimInstance() && Character.GetMesh()->GetAnimInstance()->GetClass() == Blueprint));
	}

	/** A cache named by two parents updates its source with the higher weight (as the stock save cached pose). */
	TEST_METHOD(CacheUpdatesItsSourceWithTheHighestWeight)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.bPublishSnapshot = true;
		const FString Xml = FString::Printf(TEXT("<animantis version=\"2\">\n%s  <graph output=\"Mix\">\n")
			TEXT("    <blend2 id=\"Mix\" a=\"Shared\" b=\"Look\" alpha=\"0.9\"/>\n    <look_at id=\"Look\" source=\"Shared\" bone=\"head\" alpha=\"0\"/>\n")
			TEXT("    <cache id=\"Shared\" source=\"IdleP\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>\n  </graph>\n</animantis>\n"), *UnarmedResources());
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("risk_cache"), Xml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 3, Dt);
		const FAniMantisRuntimeNode* Player = Node(Component, TEXT("IdleP"));
		ASSERT_THAT(IsNotNull(Player));
		AddInfo(FString::Printf(TEXT("cached player's update weight %.2f (callers 0.1 and 0.9)"), Player->PlayerWeight));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Player->PlayerWeight, 0.9f, 0.01f), TEXT("the source updates with the highest caller weight")));
	}

	/** SlotAliases: two montage slots aliased to one graph slot both show (the review's "first alias only"). */
	TEST_METHOD(TwoAliasesOfOneSlotBothShow)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		USkeleton* Skeleton = LoadObject<USkeletalMesh>(nullptr, Manny)->GetSkeleton();
		TArray<FName> Slots;
		for (const FAnimSlotGroup& Group : Skeleton->GetSlotGroups())
		{
			for (const FName Slot : Group.SlotNames)
			{
				if (Slot != TEXT("FullBody"))
				{
					Slots.AddUnique(Slot);
				}
			}
		}
		if (Slots.Num() < 2)
		{
			AddInfo(TEXT("skipped: the mannequin skeleton has fewer than two slots besides FullBody"));
			return;
		}
		FAliasGuard Guard;
		TMap<FName, FName>& Aliases = GetMutableDefault<UAniMantisSettings>()->SlotAliases;
		Aliases.Reset();
		Aliases.Add(Slots[0], TEXT("FullBody"));
		Aliases.Add(Slots[1], TEXT("FullBody"));
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("risk_aliases"), SlotGraph(TEXT("FullBody"), TEXT("Idle")))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 2, Dt);
		UAnimInstance* Instance = Character.GetMesh()->GetAnimInstance();
		for (const FName Slot : {Slots[0], Slots[1]})
		{
			Instance->PlaySlotAnimationAsDynamicMontage(Clip(TEXT("Jump/MM_Fall_Loop.MM_Fall_Loop")), Slot, 0.f, 0.f, 1.f, 10);
			Step(Character, 3, Dt);
			const float Weight = Instance->GetSlotMontageGlobalWeight(Slot);
			AddInfo(FString::Printf(TEXT("montage in %s (aliased to FullBody): slot weight %.2f"), *Slot.ToString(), Weight));
			ASSERT_THAT(IsTrue(Weight > 0.5f, *FString::Printf(TEXT("a montage in %s shows"), *Slot.ToString())));
			Instance->StopAllMontages(0.f);
			Step(Character, 2, Dt);
		}
	}

	/** Low item: a host bool pulse that rises and falls between two updates still fires its rise edge once. */
	TEST_METHOD(HostBoolPulseBetweenUpdatesFiresTheEdge)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		Component.bPublishSnapshot = true;
		const FString Xml = FString::Printf(TEXT("<animantis version=\"2\">\n  <inputs>\n    <bool id=\"Fire\" source=\"host\"/>\n    <bool id=\"Fired\" source=\"host\" edge=\"rise\"/>\n  </inputs>\n%s")
			TEXT("  <graph output=\"P\">\n    <sequence id=\"P\" asset=\"Idle\"/>\n  </graph>\n</animantis>\n"), *UnarmedResources());
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("risk_edge"), Xml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 2, Dt);
		// Up and down again before the next update (a one-frame flag, or an update skipped by URO).
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Fired"), true)));
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Fired"), false)));
		Step(Character, 1, Dt);
		AddInfo(FString::Printf(TEXT("rise edge after a pulse between updates: %.0f"), InputValue(Component, TEXT("Fired"))));
		ASSERT_THAT(IsTrue(InputValue(Component, TEXT("Fired")) == 1.f, TEXT("the rise edge fires")));
		Step(Character, 1, Dt);
		ASSERT_THAT(IsTrue(InputValue(Component, TEXT("Fired")) == 0.f, TEXT("once")));
		// A plain rise held over updates fires once too.
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Fired"), true)));
		Step(Character, 1, Dt);
		ASSERT_THAT(IsTrue(InputValue(Component, TEXT("Fired")) == 1.f, TEXT("the rise edge fires")));
		Step(Character, 1, Dt);
		ASSERT_THAT(IsTrue(InputValue(Component, TEXT("Fired")) == 0.f, TEXT("and only once")));
	}

	/**
	 * Low item: inertialization history is written when the mesh evaluates. Updates without evaluation (URO, off screen,
	 * a server ticking montages only) leave it stale: a request then must not blend from the pose of a second ago.
	 */
	TEST_METHOD(InertializeIgnoresAStaleHistory)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		auto Graph = [](const bool bInertialize)
		{
			return FString::Printf(TEXT("<animantis version=\"2\">\n  <inputs>\n    <bool id=\"Idle\" source=\"host\"/>\n    <bool id=\"Fall\" source=\"host\"/>\n  </inputs>\n%s")
				TEXT("  <graph output=\"I\">\n    <inertialize id=\"I\" source=\"M\"/>\n    <state_machine id=\"M\" entry=\"J\">\n")
				TEXT("      <state id=\"J\" pose=\"JumpP\"/>\n      <state id=\"D\" pose=\"IdleP\"/>\n      <state id=\"F\" pose=\"FallP\"/>\n")
				TEXT("      <transition from=\"J\" to=\"D\" when=\"Idle\" blend=\"0\"/>\n      <transition from=\"D\" to=\"F\" when=\"Fall\" %s/>\n    </state_machine>\n")
				TEXT("    <sequence id=\"JumpP\" asset=\"Jump\" loop=\"false\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <sequence id=\"FallP\" asset=\"Fall\"/>\n  </graph>\n</animantis>\n"),
				*UnarmedResources(), bInertialize ? TEXT("blend=\"0.3\" mode=\"inertialize\"") : TEXT("blend=\"0\""));
		};
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("risk_stale"), Graph(true))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		// Reference: the same machine without inertialization (the target pose after the switch).
		ACharacter& Reference = SpawnManny(Spawner);
		UAniMantisGraphComponent& ReferenceComponent = AddComponent(Reference);
		{ const bool bActivated = ReferenceComponent.UseGraphFile(*Reference.GetMesh(), WriteGraph(TEXT("risk_stale_ref"), Graph(false))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(ReferenceComponent))); }
		Step(Character, 6, Dt);
		Step(Reference, 6, Dt);
		const FVector JumpHand = BoneLocation(Character, TEXT("hand_r"));
		// One second of updates without evaluation; the machine moves on to idle meanwhile. With parallel update on, the
		// graph update waits for the evaluation task, so update on the game thread here (as a server or URO would).
		IConsoleVariable* ParallelUpdate = IConsoleManager::Get().FindConsoleVariable(TEXT("a.ParallelAnimUpdate"));
		const int32 SavedParallelUpdate = ParallelUpdate ? ParallelUpdate->GetInt() : 1;
		if (ParallelUpdate)
		{
			ParallelUpdate->Set(0, ECVF_SetByCode);
		}
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Idle"), true) && ReferenceComponent.SetBoolInput(TEXT("Idle"), true)));
		for (int32 Frame = 0; Frame < 30; ++Frame)
		{
			Character.GetMesh()->TickAnimation(Dt, true);
			Reference.GetMesh()->TickAnimation(Dt, true);
		}
		if (ParallelUpdate)
		{
			ParallelUpdate->Set(SavedParallelUpdate, ECVF_SetByCode);
		}
		AddInfo(FString::Printf(TEXT("after the updates without evaluation: machine in %s"), *Component.GetCurrentState(TEXT("M")).ToString()));
		ASSERT_THAT(AreEqual(FName(TEXT("D")), Component.GetCurrentState(TEXT("M")), TEXT("the updates ran")));
		ASSERT_THAT(IsTrue(Component.SetBoolInput(TEXT("Fall"), true) && ReferenceComponent.SetBoolInput(TEXT("Fall"), true)));
		Step(Character, 1, Dt);
		Step(Reference, 1, Dt);
		const FVector Hand = BoneLocation(Character, TEXT("hand_r"));
		const FVector Target = BoneLocation(Reference, TEXT("hand_r"));
		AddInfo(FString::Printf(TEXT("first frame after the request: hand %.1f cm from the target, %.1f cm from the stale jump pose (%.1f cm apart)"),
			FVector::Dist(Hand, Target), FVector::Dist(Hand, JumpHand), FVector::Dist(Target, JumpHand)));
		ASSERT_THAT(IsTrue(FVector::Dist(Target, JumpHand) > 5.f, TEXT("the scenario separates the poses")));
		ASSERT_THAT(IsTrue(FVector::Dist(Hand, Target) < 1.f, TEXT("no blend from a pose a second old")));
	}

	/** Low item: the compiled-file cache recompiles when the condition compilers change (NodeLang registered later). */
	TEST_METHOD(CompileCacheFollowsTheConditionCompilers)
	{
		const FString Path = WriteGraph(TEXT("risk_cache_env"), FString::Printf(TEXT("<animantis version=\"2\">\n  <inputs>\n    <bool id=\"Go\" source=\"host\"/>\n  </inputs>\n%s")
			TEXT("  <graph output=\"M\">\n    <state_machine id=\"M\">\n      <state id=\"A\" pose=\"IdleP\"/>\n      <state id=\"B\" pose=\"FallP\"/>\n")
			TEXT("      <transition from=\"A\" to=\"B\" when=\"Go\"/>\n    </state_machine>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <sequence id=\"FallP\" asset=\"Fall\"/>\n  </graph>\n</animantis>\n"),
			*UnarmedResources()));
		FAniMantisDiagnosticList Out;
		{
			FAniMantisScopedConditionModeForTest BuiltIn(EAniMantisConditionMode::BuiltInOnly);
			ASSERT_THAT(IsTrue(AniMantisCompiler::CompileFileCached(Path, Out, true).IsValid()));
		}
		FRefusingCompiler Refusing;
		const IAniMantisConditionCompiler* List[] = {&Refusing};
		FAniMantisScopedConditionModeForTest External(List);
		const FAniMantisDefinitionPtr Cached = AniMantisCompiler::CompileFileCached(Path, Out, false);
		AddInfo(FString::Printf(TEXT("after the condition compilers changed: %s"), Cached.IsValid() && !Out.HasErrors() ? TEXT("cached definition") : TEXT("recompiled (refused)")));
		ASSERT_THAT(IsTrue(!Cached.IsValid() || Out.HasErrors(), TEXT("a cached definition built by other condition compilers is not reused")));
	}

	/**
	 * A game build uses the compiled-in folded layout only on the exact engine patch it was checked on and
	 * with the recorded fingerprint; anything else refuses (no crash, no guessed index). The editor path is forced to the
	 * game one here.
	 */
	TEST_METHOD(FoldedLayoutRefusesAChangedStruct)
	{
		FString Why;
		ASSERT_THAT(IsTrue(UAniMantisFoldedData::CheckTable(0x1234u, 0x1234u, 4, 4, Why), TEXT("same fields, same patch")));
		ASSERT_THAT(IsFalse(UAniMantisFoldedData::CheckTable(0x1234u, 0x1234u, 5, 4, Why), TEXT("same fields on another patch")));
		ASSERT_THAT(IsFalse(UAniMantisFoldedData::CheckTable(0x9999u, 0x1234u, 4, 4, Why), TEXT("changed fields")));
		ASSERT_THAT(IsFalse(UAniMantisFoldedData::CheckTable(0x9999u, 0u, 5, 4, Why), TEXT("another patch without a recorded fingerprint")));
		ASSERT_THAT(IsFalse(UAniMantisFoldedData::CheckTable(0x9999u, 0u, 4, 4, Why), TEXT("no recorded fingerprint")));
		const UScriptStruct* Struct = MatcherStruct();
		ASSERT_THAT(IsNotNull(Struct));
		uint32 Recorded = 0;
		int32 Patch = INDEX_NONE;
		ASSERT_THAT(IsTrue(UAniMantisFoldedData::RecordedFingerprint(*Struct, Recorded, Patch)));
		FFoldedReset Reset;
		bool bNodeData = false;
		UAniMantisFoldedData::SetTableOverridesForTest(true, {});
		const bool bAttached = TryAttachMatcher(*Struct, MatcherFoldNames(), Why, bNodeData);
		ASSERT_THAT(IsTrue(bAttached, *FString::Printf(TEXT("the game path attaches on this engine: %s"), *Why)));
		ASSERT_THAT(IsTrue(bNodeData));
		UAniMantisFoldedData::SetTableOverridesForTest(true, Recorded ^ 0x5a5a5a5au);
		ASSERT_THAT(IsFalse(TryAttachMatcher(*Struct, MatcherFoldNames(), Why, bNodeData), TEXT("a struct with other fields is refused")));
		ASSERT_THAT(IsFalse(bNodeData, TEXT("a refused node gets no folded data")));
		AddInfo(FString::Printf(TEXT("refused: %s"), *Why));
	}

	/** The compiled-in table on another engine patch (same fields) refuses with the reason; nothing reads through it. */
	TEST_METHOD(FoldedLayoutRefusesAnotherPatch)
	{
		const UScriptStruct* Struct = MatcherStruct();
		ASSERT_THAT(IsNotNull(Struct));
		uint32 Recorded = 0;
		int32 Patch = INDEX_NONE;
		ASSERT_THAT(IsTrue(UAniMantisFoldedData::RecordedFingerprint(*Struct, Recorded, Patch)));
		FFoldedReset Reset;
		UAniMantisFoldedData::SetTableOverridesForTest(true, {}, Patch + 1);
		FString Why;
		bool bNodeData = true;
		ASSERT_THAT(IsFalse(TryAttachMatcher(*Struct, MatcherFoldNames(), Why, bNodeData), TEXT("another patch is refused")));
		ASSERT_THAT(IsFalse(bNodeData, TEXT("the refused node has no folded data: nothing reads through it")));
		ASSERT_THAT(IsTrue(Why.Contains(TEXT("patch")), *Why));
		AddInfo(FString::Printf(TEXT("refused: %s"), *Why));
	}

	/**
	 * The layout the cook captured is used on its own engine version (even where the table would refuse), a record
	 * from another engine build is ignored, and a record listing a FoldProperty AniMantis does not supply refuses.
	 */
	TEST_METHOD(FoldedLayoutUsesTheCookedRecordOfItsEngineOnly)
	{
#if WITH_EDITORONLY_DATA
		const UScriptStruct* Struct = MatcherStruct();
		ASSERT_THAT(IsNotNull(Struct));
		FAniMantisFoldedLayoutRecord Record;
		ASSERT_THAT(IsTrue(UAniMantisFoldedData::CaptureLayout(*Struct, Record)));
		uint32 Recorded = 0;
		int32 Patch = INDEX_NONE;
		ASSERT_THAT(IsTrue(UAniMantisFoldedData::RecordedFingerprint(*Struct, Recorded, Patch)));
		FFoldedReset Reset;
		FString Why;
		bool bNodeData = false;

		// The table refuses (another patch), the cooked record of this engine attaches.
		UAniMantisFoldedData::SetTableOverridesForTest(true, {}, Patch + 1);
		ASSERT_THAT(AreEqual(1, UAniMantisFoldedData::RegisterCookedLayouts(MakeArrayView(&Record, 1), TEXT("spec"))));
		const bool bAttached = TryAttachMatcher(*Struct, MatcherFoldNames(), Why, bNodeData);
		ASSERT_THAT(IsTrue(bAttached, *FString::Printf(TEXT("the cooked record attaches: %s"), *Why)));
		ASSERT_THAT(IsTrue(bNodeData));

		// A record from another engine build is not taken.
		UAniMantisFoldedData::ResetCookedLayoutsForTest();
		UAniMantisFoldedData::SetTableOverridesForTest(true, {}, Patch + 1);
		FAniMantisFoldedLayoutRecord Foreign = Record;
		Foreign.EngineVersion = TEXT("5.8.99-0+++UE5+Release-5.8");
		TestRunner->AddExpectedMessage(TEXT("from engine 5.8.99"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
		ASSERT_THAT(AreEqual(0, UAniMantisFoldedData::RegisterCookedLayouts(MakeArrayView(&Foreign, 1), TEXT("spec"))));
		ASSERT_THAT(IsFalse(TryAttachMatcher(*Struct, MatcherFoldNames(), Why, bNodeData), TEXT("another engine's record is ignored")));
		ASSERT_THAT(IsFalse(bNodeData));

		// An engine update with a new FoldProperty: refused, not a Fatal on the first update.
		UAniMantisFoldedData::ResetCookedLayoutsForTest();
		UAniMantisFoldedData::SetTableOverridesForTest(true, {}, Patch + 1);
		FAniMantisFoldedLayoutRecord Grown = Record;
		Grown.FoldNames.Add(TEXT("SomeNewFoldedSetting"));
		ASSERT_THAT(AreEqual(1, UAniMantisFoldedData::RegisterCookedLayouts(MakeArrayView(&Grown, 1), TEXT("spec"))));
		ASSERT_THAT(IsFalse(TryAttachMatcher(*Struct, MatcherFoldNames(), Why, bNodeData), TEXT("an unsupplied FoldProperty refuses")));
		ASSERT_THAT(IsTrue(Why.Contains(TEXT("SomeNewFoldedSetting")), *Why));
		ASSERT_THAT(IsFalse(bNodeData));
#else
		AddInfo(TEXT("skipped: the cook layout is captured from editor-only properties"));
#endif
	}

	/**
	 * The cook also captures the stock Inertialization node's layout (`inertialize kind: inertialization`). It has no
	 * compiled-in table, so a game without an AnimBlueprint holding that node refused it until the cook carried it
	 * (seen in a game: the packaged leader graph did not activate once its AnimBlueprints were removed).
	 */
	TEST_METHOD(TheCookCapturesTheInertializationLayout)
	{
#if WITH_EDITORONLY_DATA
		const UScriptStruct* Struct = FAnimNode_Inertialization::StaticStruct();
		ASSERT_THAT(IsTrue(UAniMantisFoldedData::FoldedStructs().Contains(Struct)));
		FAniMantisFoldedLayoutRecord Record;
		ASSERT_THAT(IsTrue(UAniMantisFoldedData::CaptureLayout(*Struct, Record)));
		ASSERT_THAT(IsTrue(Record.Count > 0));
		FFoldedReset Reset;
		FString Why;
		bool bNodeData = false;

		// As in a game with no AnimBlueprint holding the node (the forced table path skips loaded classes): refused.
		UAniMantisFoldedData::SetTableOverridesForTest(true, {});
		ASSERT_THAT(IsFalse(TryAttachMatcher(*Struct, {}, Why, bNodeData), TEXT("no record and no table refuses")));
		ASSERT_THAT(IsTrue(Why.Contains(TEXT("no folded layout captured by the cook")), *Why));

		// The cook's record attaches.
		UAniMantisFoldedData::SetTableOverridesForTest(true, {});
		ASSERT_THAT(AreEqual(1, UAniMantisFoldedData::RegisterCookedLayouts(MakeArrayView(&Record, 1), TEXT("spec"))));
		ASSERT_THAT(IsTrue(TryAttachMatcher(*Struct, {}, Why, bNodeData), *FString::Printf(TEXT("the cooked record attaches: %s"), *Why)));
#else
		AddInfo(TEXT("skipped: the cook layout is captured from editor-only properties"));
#endif
	}

	/** The editor refuses folded data that leaves out a FoldProperty of the struct (instead of a Fatal later). */
	TEST_METHOD(FoldedLayoutRefusesAMissingFoldProperty)
	{
		const UScriptStruct* Struct = MatcherStruct();
		ASSERT_THAT(IsNotNull(Struct));
		FFoldedReset Reset;
		TArray<FName> Names = MatcherFoldNames();
		Names.Remove(TEXT("OnMotionMatchingStateUpdated"));
		FString Why;
		bool bNodeData = true;
#if WITH_EDITORONLY_DATA
		ASSERT_THAT(IsFalse(TryAttachMatcher(*Struct, Names, Why, bNodeData), TEXT("the editor path refuses")));
		ASSERT_THAT(IsTrue(Why.Contains(TEXT("OnMotionMatchingStateUpdated")), *Why));
		ASSERT_THAT(IsFalse(bNodeData));
#endif
		UAniMantisFoldedData::SetTableOverridesForTest(true, {});
		ASSERT_THAT(IsFalse(TryAttachMatcher(*Struct, Names, Why, bNodeData), TEXT("the game path refuses")));
		ASSERT_THAT(IsFalse(bNodeData));
	}

	/** The second character on a graph takes the first one's resolved resources (no LoadObject per resource). */
	TEST_METHOD(ResolveIsCachedPerSourceAndSkeleton)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		const FString Path = WriteGraph(TEXT("risk_resolve"), SlotGraph(TEXT("DefaultSlot"), TEXT("Fall")));
		ACharacter& First = SpawnManny(Spawner);
		UAniMantisGraphComponent& FirstComponent = AddComponent(First);
		{ const bool bActivated = FirstComponent.UseGraphFile(*First.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(FirstComponent))); }
		const int32 Hits = AniMantisResolver::GetCacheHits();
		ACharacter& Second = SpawnManny(Spawner);
		UAniMantisGraphComponent& SecondComponent = AddComponent(Second);
		{ const bool bActivated = SecondComponent.UseGraphFile(*Second.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(SecondComponent))); }
		AddInfo(FString::Printf(TEXT("resolve cache hits for the second activation: %d"), AniMantisResolver::GetCacheHits() - Hits));
		ASSERT_THAT(IsTrue(AniMantisResolver::GetCacheHits() > Hits));
		Step(Second, 2, Dt);
		ASSERT_THAT(IsTrue(SecondComponent.IsDrivingMesh()));
	}

	/** A graph asset activated once stays loaded (no synchronous package load on the next spawn after a GC). */
	TEST_METHOD(GraphAssetStaysLoadedAfterGarbageCollection)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		const FString Name = FString::Printf(TEXT("GA_Risk%s"), *FGuid::NewGuid().ToString(EGuidFormats::Digits));
		UPackage* Package = CreatePackage(*(TEXT("/Game/AniMantisTests/") + Name));
		UAniMantisGraphAsset* Asset = NewObject<UAniMantisGraphAsset>(Package, FName(Name), RF_Public);
		Asset->Source = SlotGraph(TEXT("DefaultSlot"), TEXT("Idle"));
		const FString AssetPath = Asset->GetPathName();
		{
			ACharacter& Character = SpawnManny(Spawner);
			UAniMantisGraphComponent& Component = AddComponent(Character);
			{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), AssetPath); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
			Step(Character, 1, Dt);
			ASSERT_THAT(IsTrue(Component.DeactivateGraph()));
		}
		Asset = nullptr;
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		const UObject* After = FindObject<UAniMantisGraphAsset>(nullptr, *AssetPath);
		AddInfo(FString::Printf(TEXT("graph asset after GC: %s"), After ? TEXT("loaded") : TEXT("collected")));
		ASSERT_THAT(IsNotNull(After));
	}
};

/** A mesh without a skeletal mesh asset never crashes UseGraph, Reload or LinkLayer (they fail with a diagnostic). */
TEST_CLASS_WITH_FLAGS(FAniMantisNullMeshSpec, "AniMantis.Runtime.NullMesh",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;

	TEST_METHOD(UseGraphReloadAndLinkLayerFailCleanly)
	{
		ANIMANTIS_NEEDS_MANNEQUIN();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Path = WriteGraph(TEXT("risk_null"), SlotGraph(TEXT("DefaultSlot"), TEXT("Idle")));
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 2, Dt);
		Character.GetMesh()->SetSkeletalMesh(nullptr);
		Step(Character, 2, Dt);
		ASSERT_THAT(IsFalse(Component.Reload()));
		ASSERT_THAT(IsFalse(Component.UseGraph(Path)));
		ASSERT_THAT(IsFalse(Component.LinkLayer(TEXT("Layer"), Path)));
		Step(Character, 2, Dt);
		Component.DeactivateGraph();
		Character.GetMesh()->SetSkeletalMesh(LoadObject<USkeletalMesh>(nullptr, Manny));
		ASSERT_THAT(IsTrue(Component.UseGraph(Path), *DiagnosticsOf(Component)));
		Step(Character, 2, Dt);
		ASSERT_THAT(IsTrue(Component.IsDrivingMesh()));
	}
};

#undef ANIMANTIS_NEEDS_MANNEQUIN

#endif
