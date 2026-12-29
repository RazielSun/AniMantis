// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Runtime/AniMantisAnimInstanceProxy.h"
#include "Animation/AnimMontage.h"

#include "AniMantisAnimInstance.h"
#include "AniMantisGraphComponent.h"
#include "AniMantisLog.h"
#include "Animation/Skeleton.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Runtime/AniMantisGraphInstance.h"
#include "Runtime/AniMantisNodes.h"
#include "Runtime/AniMantisPreparedGraph.h"
#include "Runtime/AniMantisResolver.h"
#include "PoseSearch/AnimNode_MotionMatching.h"
#include "PoseSearch/PoseSearchDatabase.h"
#include "ObjectPropertyTrace.h"
#if OBJECT_PROPERTY_TRACE_ENABLED
#include "ObjectTrace.h"
#endif

namespace AniMantisProxyPrivate
{
	int32 GSnapshotAll = 0;
	FAutoConsoleVariableRef CVarSnapshotAll(TEXT("AniMantis.Snapshot"), GSnapshotAll,
		TEXT("1: every AniMantis instance publishes the full debug snapshot (inputs, node weights). Costs a copy per update."));

#if OBJECT_PROPERTY_TRACE_ENABLED
	int32 GRewindTrace = 1;
	FAutoConsoleVariableRef CVarRewindTrace(TEXT("AniMantis.RewindTrace"), GRewindTrace,
		TEXT("1 (default): while a Rewind Debugger recording traces object properties, every AniMantis component is traced: its RewindTrace (machines, matchers, inputs, node weights) shows in its Properties track. 0: only components traced by hand (Trace Object Properties)."));
#endif
}

FAniMantisAnimInstanceProxy::~FAniMantisAnimInstanceProxy()
{
	TopRoot.Link(nullptr);
	Graph.Reset();
	RetiredGraphs.Reset();
	Definition.Reset();
}

void FAniMantisAnimInstanceProxy::Initialize(UAnimInstance* InAnimInstance)
{
	UAniMantisAnimInstance* Instance = Cast<UAniMantisAnimInstance>(InAnimInstance);
	if (Instance)
	{
		Instance->bCompleteGraph = false;
		Instance->GraphComponent.Reset();
		// The prepared graph already links the component's current layers and is the graph UseGraph queued.
		Instance->PendingLayers.Reset();
		Instance->PendingGraph.Reset();
	}
	// A re-initialization that cannot build (another skeleton, no mesh) must not keep running the old graph.
	TopRoot.Link(nullptr);
	Graph.Reset();
	RetiredGraphs.Reset();
	Definition.Reset();
	Component.Reset();
	Revision = 0;
	WarnedSlots.Reset();
	USkeletalMeshComponent* Mesh = InAnimInstance ? InAnimInstance->GetSkelMeshComponent() : nullptr;
	UAniMantisGraphComponent* Found = nullptr;
	if (Mesh && Mesh->GetOwner())
	{
		TInlineComponentArray<UAniMantisGraphComponent*> Components(Mesh->GetOwner());
		for (UAniMantisGraphComponent* Candidate : Components)
		{
			if (Candidate && Candidate->GetTargetMesh() == Mesh)
			{
				Found = Candidate;
				break;
			}
		}
	}
	const FAniMantisPreparedGraph* Prepared = Found ? Found->GetPreparedGraphForInit() : nullptr;
	// Resources were resolved against one skeleton; a mesh re-initialized on another (SetSkeletalMesh) needs UseGraph
	// again, unless the resolver accepts the skeletons as compatible (it resolved the resources the same way).
	const USkeleton* MeshSkeleton = Mesh && Mesh->GetSkeletalMeshAsset() ? Mesh->GetSkeletalMeshAsset()->GetSkeleton() : nullptr;
	if (Prepared && Prepared->Skeleton.IsValid() && (!MeshSkeleton || !AniMantisResolver::Compatible(*Prepared->Skeleton.Get(), *MeshSkeleton)))
	{
		UE_LOG(LogAniMantis, Warning, TEXT("AniMantis: %s now has skeleton %s, the graph was resolved for %s; call UseGraph / ReloadGraph again"),
			*GetNameSafe(Mesh), *GetNameSafe(MeshSkeleton), *GetNameSafe(Prepared->Skeleton.Get()));
		Prepared = nullptr;
	}
	if (Prepared)
	{
		TUniquePtr<FAniMantisGraphInstance> Candidate = MakeUnique<FAniMantisGraphInstance>();
		if (Candidate->Build(*Prepared, Mesh))
		{
			Definition = Prepared->Definition;
			Component = Found;
			Revision = Prepared->Revision;
			// A reload's carry-over keeps the edge inputs' history; a fresh start has none.
			History.PreviousRaw.Reset();
			if (Prepared->CarryOver)
			{
				AniMantisInputs::SeedEdgeHistory(*Definition, Prepared->CarryOver->EdgeInputs, History);
			}
			Graph = MoveTemp(Candidate);
			if (Instance)
			{
				Instance->bCompleteGraph = true;
				Instance->GraphComponent = Found;
			}
		}
	}
	if (Instance && Found)
	{
		// The root motion mode of the AnimBlueprint the graph replaced (copied before the base class reads it).
		Found->ApplyPriorRootMotionMode(*Instance);
	}
	if (!Graph)
	{
		const TCHAR* Why = !Found ? TEXT("no AniMantis component targets the mesh") : !Prepared ? TEXT("no prepared graph for this mesh") : TEXT("the graph did not build");
		// The component learns it too (it is not driving the mesh any more: HasStalledGraph), not only the log.
		if (Found && Found->IsGraphActive())
		{
			Found->Report(EAniMantisDiagnosticCode::InitFailed, FString::Printf(TEXT("AniMantis: %s re-initialized without the graph (%s); the pawn holds its reference pose until DeactivateGraph or UseGraph"),
				*GetNameSafe(Mesh), Why));
		}
		else
		{
			UE_LOG(LogAniMantis, Warning, TEXT("AniMantis graph initialization did not find a complete prepared graph (%s)"), Why);
		}
	}
	TopRoot.Link(Graph.Get());
	FAnimInstanceProxy::Initialize(InAnimInstance);
}

FAnimNode_Base* FAniMantisAnimInstanceProxy::GetCustomRootNode()
{
	// Stable across UseGraph swaps: the base class keeps this pointer.
	return Graph ? &TopRoot : nullptr;
}

void FAniMantisAnimInstanceProxy::GetCustomNodes(TArray<FAnimNode_Base*>& OutNodes)
{
	// The base class caches the game-thread hook nodes from this list; the root forwards them to whichever graph runs.
	if (Graph)
	{
		OutNodes.Add(&TopRoot);
	}
}

void FAniMantisAnimInstanceProxy::SwapPendingGraph(UAnimInstance* InAnimInstance)
{
	UAniMantisAnimInstance* Instance = Cast<UAniMantisAnimInstance>(InAnimInstance);
	if (!Instance || !Instance->PendingGraph.IsValid() || !Instance->PendingGraph->Graph)
	{
		return;
	}
	const bool bHadGraph = Graph.IsValid();
	TUniquePtr<FAniMantisGraphInstance> Next = MoveTemp(Instance->PendingGraph->Graph);
	const int32 NextRevision = Instance->PendingGraph->Revision;
	const float BlendTime = Instance->PendingGraph->BlendTime;
	Instance->PendingGraph.Reset();
	// Playback carries over by node id (machine states, player times, smoothed inputs), taken now from the graph that ran
	// the last update.
	if (Graph)
	{
		TSharedRef<FAniMantisCarryOver, ESPMode::ThreadSafe> Carry = MakeShared<FAniMantisCarryOver, ESPMode::ThreadSafe>();
		Graph->CaptureCarryOver(*Carry);
		Next->SetCarryOver(Carry);
		RetiredGraphs.Add({PreUpdateCount, MoveTemp(Graph)});
	}
	// Edge inputs keep their history by input id (a flag held through the swap fires no second rise).
	if (Definition && Next->Definition)
	{
		TMap<FName, float> Edges;
		AniMantisInputs::CaptureEdgeHistory(*Definition, History, Edges);
		AniMantisInputs::SeedEdgeHistory(*Next->Definition, Edges, History);
	}
	else
	{
		History.PreviousRaw.Reset();
	}
	Definition = Next->Definition;
	Revision = NextRevision;
	Graph = MoveTemp(Next);
	// The new graph's slot nodes register their slots again (the old ones are gone): no duplicate slot warnings.
	ReinitializeSlotNodes();
	TopRoot.Link(Graph.Get(), this, InAnimInstance);
	// The base PreUpdate ran the old graph's hooks; the new graph's nodes get theirs now.
	TopRoot.PreUpdate(InAnimInstance);
	// The new graph fades in over the last pose the old one produced (the mesh's local pose; the last parallel
	// evaluation has finished), and its inertialize nodes keep the old ones' pose history by node id.
	if (USkeletalMeshComponent* Mesh = InAnimInstance->GetSkelMeshComponent(); Mesh && BlendTime > 0.f && bHadGraph)
	{
		TopRoot.StartSwapBlend(Mesh->GetBoneSpaceTransforms(), BlendTime);
	}
	if (bHadGraph && !RetiredGraphs.IsEmpty())
	{
		Graph->TakeInertializationHistory(*RetiredGraphs.Last().Value);
	}
	WarnedSlots.Reset();
}

void FAniMantisAnimInstanceProxy::LinkPendingLayers(UAnimInstance* InAnimInstance)
{
	UAniMantisAnimInstance* Instance = Cast<UAniMantisAnimInstance>(InAnimInstance);
	if (!Instance || Instance->PendingLayers.IsEmpty())
	{
		return;
	}
	USkeletalMeshComponent* Mesh = InAnimInstance->GetSkelMeshComponent();
	for (TPair<FName, FAniMantisPreparedGraphPtr>& Pending : Instance->PendingLayers)
	{
		FAniMantisNode_Layer* Layer = Graph ? Graph->FindLayer(Pending.Key) : nullptr;
		if (!Layer || !Layer->Owner)
		{
			UE_LOG(LogAniMantis, Warning, TEXT("AniMantis: no layer '%s' to link a graph into"), *Pending.Key.ToString());
			continue;
		}
		TUniquePtr<FAniMantisGraphInstance> Linked;
		if (Pending.Value)
		{
			Linked = MakeUnique<FAniMantisGraphInstance>();
			if (!Linked->Build(*Pending.Value, Mesh, Layer->Owner->Definition.Get(), Layer->Path))
			{
				// The graph linked before keeps running (its references are its own); the component hears
				// of it, not only the log.
				const FString Message = FString::Printf(TEXT("AniMantis: layer '%s' could not build %s; the graph linked before keeps running"),
					*Pending.Key.ToString(), *Pending.Value->Definition->SourcePath);
				if (UAniMantisGraphComponent* Owner = Component.Get())
				{
					Owner->Report(EAniMantisDiagnosticCode::LayerBuildFailed, Message);
				}
				else
				{
					UE_LOG(LogAniMantis, Warning, TEXT("%s"), *Message);
				}
				continue;
			}
		}
		// Between updates (the game thread has waited for the last parallel work): initialize the new graph now, and
		// give its nodes the PreUpdate the base class gave the rest of the graph.
		Layer->Link(MoveTemp(Linked), this, InAnimInstance);
		Layer->PreUpdate(InAnimInstance);
	}
	Instance->PendingLayers.Reset();
}

void FAniMantisAnimInstanceProxy::PreUpdate(UAnimInstance* InAnimInstance, const float DeltaSeconds)
{
	FAnimInstanceProxy::PreUpdate(InAnimInstance, DeltaSeconds);
	++PreUpdateCount;
	RetiredGraphs.RemoveAll([this](const TPair<uint64, TUniquePtr<FAniMantisGraphInstance>>& Item) { return Item.Key + 2 <= PreUpdateCount; });
	// After the base PreUpdate: the proxy holds its mesh and anim instance only during an update.
	SwapPendingGraph(InAnimInstance);
	LinkPendingLayers(InAnimInstance);
	if (!Graph)
	{
		return;
	}
	// blend_stack: the clips the game asked for since the last update.
	if (UAniMantisAnimInstance* Instance = Cast<UAniMantisAnimInstance>(InAnimInstance); Instance && !Instance->PendingBlendStacks.IsEmpty())
	{
		for (const TPair<FName, FAniMantisBlendStackRequest>& Request : Instance->PendingBlendStacks)
		{
			Graph->QueueBlendStack(Request.Key, Request.Value);
		}
		Instance->PendingBlendStacks.Reset();
	}
	SCOPE_CYCLE_COUNTER(STAT_AniMantis_Inputs);
	History.TurnYawWeight = Graph->TurnYawWeight.load(std::memory_order_relaxed);
	History.RemainingTurnYaw = Graph->RemainingTurnYaw.load(std::memory_order_relaxed);
	const UAniMantisGraphComponent* Owner = Component.Get();
	if (Owner)
	{
		Owner->BuildInputSnapshot(*Definition, InAnimInstance, DeltaSeconds, History, Graph->CurrentSnapshot);
#if OBJECT_PROPERTY_TRACE_ENABLED
		// Rewind Debugger: RewindTrace is written after this update while object properties are traced and the
		// component is a traced object (AniMantis.RewindTrace registers it once).
		bTraceThisUpdate = false;
		if (UAniMantisGraphComponent* Traced = Component.Get(); Traced && FObjectPropertyTrace::IsEnabled())
		{
			if (AniMantisProxyPrivate::GRewindTrace != 0 && !Traced->bRewindRegistered)
			{
				Traced->bRewindRegistered = true;
				FObjectPropertyTrace::RegisterObject(Traced);
			}
			if (FObjectPropertyTrace::IsObjectRegistered(Traced))
			{
				// The component appears in the Rewind Debugger's object tree under its actor.
				TRACE_OBJECT(Traced);
				bTraceThisUpdate = true;
			}
		}
#endif
		Graph->bRecordRuntime = Owner->bPublishSnapshot || AniMantisProxyPrivate::GSnapshotAll != 0 || bTraceThisUpdate;
	}
	else
	{
		FAniMantisPawnSample Pawn;
		AniMantisInputs::SamplePawn(InAnimInstance && InAnimInstance->GetSkelMeshComponent() ? InAnimInstance->GetSkelMeshComponent()->GetOwner() : nullptr,
			InAnimInstance, DeltaSeconds, History, Pawn, Definition->SourceMask);
		AniMantisInputs::BuildSnapshot(*Definition, Pawn, {}, {}, nullptr, Graph->CurrentSnapshot, &History);
		Graph->bRecordRuntime = AniMantisProxyPrivate::GSnapshotAll != 0;
		bTraceThisUpdate = false;
	}
	// motion_matching trajectory="path": the movement and the path ahead, for the worker's prediction (M3).
	if (Graph->NeedsPathMotion())
	{
		Graph->CollectPathMotion(InAnimInstance, DeltaSeconds, Owner ? TConstArrayView<FVector>(Owner->TrajectoryPath) : TConstArrayView<FVector>(),
			History.bProxyAcceleration ? &History.ProxyAcceleration : nullptr);
	}
	// motion_matching trajectory="host": the game's own trajectory (SetHostTrajectory).
	if (Owner && !Owner->HostTrajectory.Samples.IsEmpty())
	{
		Graph->SetHostTrajectory(Owner->HostTrajectory);
	}
	// Smoothed inputs keep their last value until the anim update advances them (the raw values become targets).
	Graph->HoldSmoothedInputs();
	Graph->FeedLayers();
	Graph->ApplyRigVariables();
	WarnUnplayedMontageSlots(InAnimInstance);
}

void FAniMantisAnimInstanceProxy::WarnUnplayedMontageSlots(const UAnimInstance* InAnimInstance)
{
	// A montage in a slot the graph lacks plays without showing (a Sequencer section in DefaultSlot on a graph without one):
	// say so once per slot and graph.
	if (!InAnimInstance || !Graph)
	{
		return;
	}
	for (const FAnimMontageInstance* Instance : InAnimInstance->MontageInstances)
	{
		const UAnimMontage* Montage = Instance ? Instance->Montage.Get() : nullptr;
		if (!Montage)
		{
			continue;
		}
		for (const FSlotAnimationTrack& Track : Montage->SlotAnimTracks)
		{
			if (Track.SlotName.IsNone() || WarnedSlots.Contains(Track.SlotName) || Graph->PlaysSlot(Track.SlotName))
			{
				continue;
			}
			WarnedSlots.Add(Track.SlotName);
			UE_LOG(LogAniMantis, Warning, TEXT("AniMantis: montage %s plays in slot '%s', which graph %s has no slot for: it does not show. Add <slot name=\"%s\"> or map it in AniMantis settings, SlotAliases (e.g. %s -> %s)."),
				*Montage->GetName(), *Track.SlotName.ToString(), Definition ? *Definition->SourcePath : TEXT("?"), *Track.SlotName.ToString(),
				*Track.SlotName.ToString(), Graph->SlotNames.IsEmpty() ? TEXT("<a slot of the graph>") : *Graph->SlotNames[0].ToString());
		}
	}
}

void FAniMantisAnimInstanceProxy::PostUpdate(UAnimInstance* InAnimInstance) const
{
	FAnimInstanceProxy::PostUpdate(InAnimInstance);
	UAniMantisAnimInstance* Instance = Cast<UAniMantisAnimInstance>(InAnimInstance);
	if (!Instance || !Graph || !Definition)
	{
		return;
	}
	FAniMantisRuntimeSnapshot& Published = Instance->Published;
	Published.Revision = Revision;
	Published.SourceHash = Definition->SourceHash;
	Published.UpdateSerial = Graph->UpdateSerial;
	Published.bWorkerUpdate = Graph->bLastUpdateOnWorker;

	// Machines and matchers of the graph and of every linked layer graph (ids made at build: "<layer path>.<id>"),
	// written in place: no allocation per update once the arrays have their size.
	int32 MachineCount = 0;
	int32 MatchCount = 0;
	int32 LayerCount = 0;
	Graph->ForEachGraph([&](const FAniMantisGraphInstance& Each, const FString&)
	{
		const FAniMantisDefinition& Def = *Each.Definition;
		for (int32 Index = 0; Index < Each.Machines.Num(); ++Index)
		{
			const FAniMantisNode_StateMachine* Machine = Each.Machines[Index];
			if (!Published.Machines.IsValidIndex(MachineCount))
			{
				Published.Machines.AddDefaulted();
			}
			FAniMantisRuntimeMachine& Out = Published.Machines[MachineCount++];
			const FAniMantisMachineDesc& Desc = Def.Machines[Index];
			Out.NodeId = Each.NodeKeys[Desc.Node];
			Out.State = Desc.States.IsValidIndex(Machine->Current) ? Desc.States[Machine->Current].Id : NAME_None;
			Out.StateTime = Machine->StateTime;
			Out.StateWeight = Machine->GetCurrentStateWeight();
			Out.TransitionCount = Machine->TransitionCount;
		}
		for (int32 Index = 0; Index < Each.Matchers.Num(); ++Index)
		{
			if (const FAnimNode_MotionMatching* Matcher = static_cast<const FAnimNode_MotionMatching*>(Each.Matchers[Index]))
			{
				if (!Published.Matches.IsValidIndex(MatchCount))
				{
					Published.Matches.AddDefaulted();
				}
				FAniMantisRuntimeMatch& Match = Published.Matches[MatchCount++];
				Match.NodeId = Each.NodeKeys[Index];
				const UAnimationAsset* Asset = Matcher->GetAnimAsset();
				Match.Asset = Asset ? Asset->GetFName() : NAME_None;
				Match.Time = Matcher->GetAccumulatedTime();
				Match.Database = Each.MatchSelection[Index];
				const FPoseSearchBlueprintResult& Search = Matcher->GetMotionMatchingState().SearchResult;
				Match.DatabaseName = Search.SelectedDatabase ? Search.SelectedDatabase->GetFName() : NAME_None;
				Match.Cost = Search.SearchCost == MAX_flt ? -1.f : Search.SearchCost;
				Match.bContinuing = Search.bIsContinuingPoseSearch;
				Match.PlayRate = Search.WantedPlayRate;
				const FAniMantisNode_OffsetRoot* Offset = Each.OffsetRoots.IsValidIndex(Index) ? Each.OffsetRoots[Index] : nullptr;
				Match.OffsetRootYaw = Offset ? Offset->GetOffsetYaw() : 0.f;
				// The trajectory the matcher searched with: full snapshots only (a copy per update).
				const FTransformTrajectory* Trajectory = Each.bRecordRuntime ? Each.GetMatchTrajectory(Index) : nullptr;
				if (Trajectory)
				{
					Match.Trajectory = Trajectory->Samples;
				}
				else
				{
					Match.Trajectory.Reset();
				}
			}
		}
		for (const TPair<int32, FAniMantisNode_Layer*>& Pair : Each.Layers)
		{
			if (!Published.Layers.IsValidIndex(LayerCount))
			{
				Published.Layers.AddDefaulted();
			}
			FAniMantisRuntimeLayer& Layer = Published.Layers[LayerCount++];
			Layer.LayerId = Pair.Value->PathName;
			const FString* Source = Pair.Value->Linked && Pair.Value->Linked->Definition ? &Pair.Value->Linked->Definition->SourcePath : nullptr;
			if (!Source)
			{
				Layer.Graph.Reset();
			}
			else if (!Layer.Graph.Equals(*Source, ESearchCase::CaseSensitive))
			{
				Layer.Graph = *Source;
			}
		}
	});
	Published.Machines.SetNum(MachineCount, EAllowShrinking::No);
	Published.Matches.SetNum(MatchCount, EAllowShrinking::No);
	// blend_stack nodes of this graph and of its linked layers ("Layer.Node"; their game asks by node id).
	int32 StackCount = 0;
	Graph->ForEachGraph([&](const FAniMantisGraphInstance& Each, const FString&)
	{
		for (int32 Index = 0; Index < Each.BlendStacks.Num(); ++Index)
		{
			if (const FAniMantisNode_BlendStack* Stack = Each.BlendStacks[Index])
			{
				if (!Published.BlendStacks.IsValidIndex(StackCount))
				{
					Published.BlendStacks.AddDefaulted();
				}
				FAniMantisRuntimeBlendStack& Out = Published.BlendStacks[StackCount++];
				Out.NodeId = Each.NodeKeys[Index];
				Out.Asset = Stack->GetAnimAsset();
				Out.Time = Stack->GetAccumulatedTime();
				Out.Length = Stack->GetCurrentAssetLength();
				Out.PlayRate = Stack->AnimPlayers.IsEmpty() ? 1.f : Stack->AnimPlayers[0].GetPlayRate();
				Out.bLoop = Stack->IsCurrentLooping();
			}
		}
	});
	Published.BlendStacks.SetNum(StackCount, EAllowShrinking::No);
	Published.Layers.SetNum(LayerCount, EAllowShrinking::No);
	Published.bFull = Graph->bRecordRuntime;
	if (!Graph->bRecordRuntime)
	{
		Published.Inputs.Reset();
		Published.Nodes.Reset();
		return;
	}
	Published.Inputs.SetNum(Definition->Inputs.Num());
	Published.Nodes.SetNum(Definition->Nodes.Num());
	for (int32 I = 0; I < Definition->Inputs.Num(); ++I)
	{
		Published.Inputs[I].Id = Definition->Inputs[I].Id;
		Published.Inputs[I].Value = Graph->CurrentSnapshot.IsValidIndex(I) ? Graph->CurrentSnapshot[I] : 0.f;
	}
	for (int32 I = 0; I < Definition->Nodes.Num(); ++I)
	{
		const FAniMantisNodeDesc& Desc = Definition->Nodes[I];
		FAniMantisRuntimeNode& Node = Published.Nodes[I];
		Node.Id = Desc.Id;
		Node.Kind = Desc.Kind;
		Node.ResourceName = Definition->Resources.IsValidIndex(Desc.ResourceIndex) ? Definition->Resources[Desc.ResourceIndex].Id : NAME_None;
		const FAniMantisNodeRuntime& Runtime = Graph->NodeRuntime[I];
		Node.Weight = Runtime.Weight;
		Node.Time = Runtime.Time;
		Node.PositionX = Runtime.PositionX;
		Node.PositionY = Runtime.PositionY;
		Node.PlayerWeight = Runtime.PlayerWeight;
	}
	// The linked layers' nodes too, as "<layer>.<node>" (nested layers by their path): a graph built on layers
	// is otherwise invisible in the snapshot.
	TFunction<void(const FAniMantisGraphInstance&, const FString&)> AddLayers = [&](const FAniMantisGraphInstance& Host, const FString& Prefix)
	{
		const FAniMantisDefinition* HostDef = Host.Definition.Get();
		for (const TPair<int32, FAniMantisNode_Layer*>& Pair : Host.Layers)
		{
			const FAniMantisGraphInstance* Child = Pair.Value ? Pair.Value->Linked.Get() : nullptr;
			const FAniMantisDefinition* ChildDef = Child ? Child->Definition.Get() : nullptr;
			if (!ChildDef || !HostDef || !HostDef->Nodes.IsValidIndex(Pair.Key))
			{
				continue;
			}
			const FString LayerPrefix = Prefix + HostDef->Nodes[Pair.Key].Id.ToString() + TEXT(".");
			for (int32 I = 0; I < ChildDef->Nodes.Num() && Child->NodeRuntime.IsValidIndex(I); ++I)
			{
				const FAniMantisNodeDesc& Desc = ChildDef->Nodes[I];
				const FAniMantisNodeRuntime& Runtime = Child->NodeRuntime[I];
				FAniMantisRuntimeNode& Node = Published.Nodes.AddDefaulted_GetRef();
				Node.Id = FName(*(LayerPrefix + Desc.Id.ToString()));
				Node.Kind = Desc.Kind;
				Node.ResourceName = ChildDef->Resources.IsValidIndex(Desc.ResourceIndex) ? ChildDef->Resources[Desc.ResourceIndex].Id : NAME_None;
				Node.Weight = Runtime.Weight;
				Node.Time = Runtime.Time;
				Node.PositionX = Runtime.PositionX;
				Node.PositionY = Runtime.PositionY;
				Node.PlayerWeight = Runtime.PlayerWeight;
			}
			AddLayers(*Child, LayerPrefix);
		}
	};
	AddLayers(*Graph, FString());
	// Rewind Debugger (M11): the component's RewindTrace property, traced by the engine's object property trace.
	if (bTraceThisUpdate)
	{
		if (UAniMantisGraphComponent* Traced = Component.Get())
		{
			Traced->RecordTrace(Published);
		}
	}
}
