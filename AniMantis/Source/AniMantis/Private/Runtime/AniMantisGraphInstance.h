// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Compiler/AniMantisDefinition.h"
#include "Runtime/AniMantisNode_Root.h"
#include "UObject/ObjectPtr.h"
#include "UObject/WeakObjectPtrTemplates.h"

#include <atomic>

struct FAniMantisPreparedGraph;
struct FAnimNode_Base;
struct FAnimNode_AssetPlayerBase;
struct FAniMantisNode_StateMachine;
struct FAniMantisNode_Layer;
struct FAniMantisNode_InputPose;
struct FAnimInstanceProxy;
class UAnimInstance;
class FReferenceCollector;
struct FAnimNode_ControlRig;
struct FAnimationUpdateContext;
class USkeletalMeshComponent;
class FBoolProperty;

struct FAniMantisNodeRuntime { float Weight = 0.f; float Time = 0.f; float PositionX = 0.f; float PositionY = 0.f; float PlayerWeight = 0.f; };

/**
 * One instance of a definition: the stock nodes it was built into, plus the per-update input values. Built on the game
 * thread at proxy initialization; updated and evaluated on the anim worker; never shared between anim instances.
 */
struct FAniMantisGraphInstance
{
	TArray<TUniquePtr<FAnimNode_Base>> Nodes;
	FAniMantisNode_Root Root;
	FAniMantisDefinitionPtr Definition;
	/** Input values for this update, written in PreUpdate on the game thread. */
	TArray<float> CurrentSnapshot;
	/** Filled only while bRecordRuntime (the debug snapshot); weights are a walk over node weights. */
	TArray<FAniMantisNodeRuntime> NodeRuntime;
	/** By machine index. */
	TArray<FAniMantisNode_StateMachine*> Machines;
	/** Stock nodes a desc node adds besides its own (motion matching: the matcher under its history collector). */
	TArray<TUniquePtr<FAnimNode_Base>> AuxNodes;
	/** Montage slots this graph plays (its slot nodes and their SlotAliases); linked layers keep their own. */
	TArray<FName> SlotNames;
	/** This graph or a linked layer graph has a slot named Name. */
	bool PlaysSlot(FName Name) const;
	/** By node index: the warping control of a stride_warp / orientation_warp node, else null. */
	TArray<FAnimNode_Base*> Controls;
	/** By node index: the matcher of a motion_matching node, its databases, and the database index chosen last. */
	TArray<FAnimNode_Base*> Matchers;
	/** By node index: a motion_matching node's offset_root (between the matcher and its history), else null. */
	TArray<struct FAniMantisNode_OffsetRoot*> OffsetRoots;
	TArray<TArray<class UPoseSearchDatabase*>> MatchDatabases;
	TArray<int32> MatchSelection;
	/** By node index: a database_mask node's last mask (24 bits per input), to set its databases only on a change. */
	TArray<TArray<uint32>> MatchMasks;
	/** By node index: a matcher's bShouldSearch (private in the stock node, found by reflection at build) when its search
	 *  attribute names an input, else null; written every update. */
	struct FAniMantisMatchSearch
	{
		const FBoolProperty* Property = nullptr;
		void* Flag = nullptr;
	};
	TArray<FAniMantisMatchSearch> MatchSearch;
	/** By node index: a matcher's BlendTime (reflected) and whether a set change set it this update (restored next). */
	TArray<float*> MatchBlendTimes;
	TArray<bool> MatchBlendPending;
	/** By node index: a distance-matched sequence's curve, sampled as (time, distance) and shared by every instance; null
	 *  for other nodes. */
	TArray<TSharedPtr<const TArray<FVector2f>>> DistanceTables;
	/** Sequence nodes whose clip carries a turn-in-place curve (the only ones pawn.root_yaw_offset reads). */
	TArray<int32> TurnCurveNodes;
	/** By node index: the id this graph publishes it under ("<layer path>.<id>" in a layer graph). */
	TArray<FName> NodeKeys;
	/** Per control rig node (parallel to ControlRigNodes): its variables' property and memory, for the rig they were
	 *  looked up on. */
	struct FAniMantisRigSlots
	{
		TWeakObjectPtr<class UControlRig> Rig;
		TArray<TPair<const FProperty*, uint8*>> Entries;
	};
	TArray<FAniMantisRigSlots> RigVariableSlots;
	/** Folded data (UAniMantisFoldedData) of stock nodes that read it (the matcher), and the values it points at. */
	TObjectPtr<UObject> FoldedData;
	/**
	 * The resolved resources this graph was built from, reported to GC with the graph itself. The non-reflected
	 * references (clip_player clips, unsearched match databases, a blend stack's mirror table) were kept only by the
	 * component's ActiveResources, rebuilt for a new graph before the old one stops, and not at all for a layer graph
	 * that keeps running after its relink failed to build.
	 */
	TArray<TObjectPtr<UObject>> BuiltResources;
	TArray<TUniquePtr<struct FAniMantisMatcherFolded>> FoldedValues;
	/** Stock nodes with their reflection struct, for the anim instance's AddReferencedObjects (GC). */
	TArray<TPair<const UScriptStruct*, FAnimNode_Base*>> ReflectedNodes;
	/** Node index of each control rig node (their variables are pushed on the game thread). */
	TArray<int32> ControlRigNodes;
	/** Alpha field of each control rig node (private in the stock node), parallel to ControlRigNodes. */
	TArray<float*> ControlRigAlphas;
	/** pawn.root_yaw_offset: the turn clips' curves of the last evaluated pose (written on the worker, read next PreUpdate). */
	bool bReadsTurnCurves = false;
	std::atomic<float> TurnYawWeight{0.f};
	std::atomic<float> RemainingTurnYaw{0.f};
	uint64 UpdateSerial = 0;
	bool bRecordRuntime = false;
	/** The last update ran off the game thread (the engine's parallel animation path). */
	bool bLastUpdateOnWorker = false;
	/** Applied (machines, then player times) on the first update after a reload, then dropped. */
	TSharedPtr<const struct FAniMantisCarryOver, ESPMode::ThreadSafe> CarryOver;
	/** Carry-over keys of a layer graph's nodes: "<layer path>.<node id>" (None for the top-level graph). */
	FString CarryPrefix;
	void ApplyCarryOver(const FAnimationUpdateContext& Context);

	// Linked layers.
	/** The layer nodes of this graph (owned by Nodes), with their node indices. */
	TArray<TPair<int32, FAniMantisNode_Layer*>> Layers;
	/** This graph's input_pose node, if any (owned by Nodes), and its node index. */
	FAniMantisNode_InputPose* InputPose = nullptr;
	int32 InputPoseIndex = INDEX_NONE;
	/** A layer graph: the host input index of each of its inputs (its values are the host's, by id). */
	TArray<int32> HostInputMap;

	// Path trajectories (motion_matching trajectory="path", M3).
	/** The path nodes' history collectors and the game-thread copy of the movement and path they predict from; null
	 *  when this graph has no path node and was never fed one. */
	TUniquePtr<struct FAniMantisPathState> PathState;
	/** This graph or a linked layer graph has a trajectory="path" node. */
	bool NeedsPathMotion() const;
	/** Game thread, in PreUpdate: copies the character movement and the path ahead (HostPath when not empty, else the
	 *  controller's path following) for the path nodes of this graph and its layers. A simulated proxy (no controller,
	 *  no path) predicts from its movement, with the acceleration derived from replication (ProxyAcceleration) when given. */
	void CollectPathMotion(const UAnimInstance* AnimInstance, float DeltaSeconds, TConstArrayView<FVector> HostPath, const FVector* ProxyAcceleration = nullptr);
	/** Anim update, before the graph's nodes: writes each path node's trajectory (history + prediction) into its collector. */
	void UpdatePathTrajectories(float DeltaTime);
	/** Game thread: the trajectory a motion_matching node's pose history holds (null when unknown). */
	const struct FTransformTrajectory* GetMatchTrajectory(int32 NodeIndex) const;
	/** By node index: the history collector of a motion_matching node (the node itself), else null. */
	TArray<FAnimNode_Base*> Collectors;
	/** By node index: a blend_stack node's stack, else null. */
	TArray<struct FAniMantisNode_BlendStack*> BlendStacks;
	/** Game thread, between updates: the blend_stack node NodeId of this graph plays Request next update (false: none). */
	bool QueueBlendStack(FName NodeId, const struct FAniMantisBlendStackRequest& Request);
	/** By node index: the live values of a motion_matching / blend_stack node's clip graph (clip_* attributes), else null. */
	TArray<TUniquePtr<struct FAniMantisClipGraphParams>> ClipParams;
	/** trajectory="host" nodes' collectors (this graph only). */
	TArray<FAnimNode_Base*> HostTrajectoryCollectors;
	/** Game thread, in PreUpdate: writes the game's trajectory into every trajectory="host" collector of this graph and
	 *  its linked layers. */
	void SetHostTrajectory(const struct FTransformTrajectory& Trajectory);

	// Smoothed inputs (<float rise fall>); a layer graph reads its host's smoothed values and smooths nothing itself.
	/** Input indices of the smoothed inputs, and per entry the raw target, the smoothed value and whether it has one. */
	TArray<int32> SmoothedInputs;
	TArray<float> SmoothTargets;
	TArray<float> SmoothValues;
	TArray<bool> SmoothPrimed;
	/** Game thread, after the snapshot: keeps the raw source values as targets and shows the last smoothed values to the
	 *  game-thread readers (control rig variables, layers) until the worker update advances them. */
	void HoldSmoothedInputs();
	/** Anim update (worker or game thread), before ApplyInputs: advances every smoothed input by DeltaTime toward its
	 *  target (alpha = 1 - 2^(-dt / half_life)); an input without a value yet takes its target. */
	void SmoothInputs(float DeltaTime);
	/** Initialization: the next update starts every smoothed input at its target (no smoothing from an old value). */
	void ResetSmoothedInputs();

	FAniMantisGraphInstance();
	~FAniMantisGraphInstance();
	/** Host: the definition this graph runs as a layer of (inputs map by id); null for a top-level graph. Builds the
	 *  graphs Prepared.Layers links, recursively. */
	bool Build(const FAniMantisPreparedGraph& Prepared, USkeletalMeshComponent* Mesh, const FAniMantisDefinition* Host = nullptr, const FString& InCarryPrefix = FString());
	void ApplyInputs(TConstArrayView<float> Snapshot);
	void ApplyClipGraph(int32 Index, const FAniMantisNodeDesc& Desc, TConstArrayView<float> Snapshot);
	/** Cache nodes, a cache before every cache inside its source (UpdateCaches updates them in one pass). */
	TArray<struct FAniMantisNode_Cache*> Caches;
	/** Anim update, after the graph's: each cache node updates its source with its highest-weighted caller. */
	void UpdateCaches();
	/** Game thread, after the snapshot: control rig variables from their bindings (this graph and its layers). */
	void ApplyRigVariables();
	/** Game thread, after the snapshot: each linked layer graph gets its inputs from this one, recursively. */
	void FeedLayers();
	void RecordRuntime();
	void GatherNodes(TArray<FAnimNode_Base*>& OutNodes);
	/** The asset player with the highest blend weight of the last update (time_remaining through a layer), else null. */
	const FAnimNode_AssetPlayerBase* MostRelevantAssetPlayer() const;
	float ReadBinding(const FAniMantisFloatBinding& Binding) const;
	/** A layer node of this graph or of a linked layer graph ("Outer.Inner" for nested ones); null when unknown. */
	FAniMantisNode_Layer* FindLayer(FName LayerId);
	/**
	 * The graph that runs node NodeKey ("Node" in this graph, "Layer.Node" or "Outer.Inner.Node" in a graph
	 * linked into a layer) and the node's index in that graph's definition; null when there is none.
	 */
	FAniMantisGraphInstance* FindNodeGraph(FName NodeKey, int32& OutIndex);
	/** GC: the object references of this graph's stock nodes and of every graph linked into its layers. */
	void AddReferencedObjects(FReferenceCollector& Collector, const UObject* Referencer);
	/** Calls Visit for this graph and every linked layer graph (depth first); Path is "" or "Layer" / "Outer.Inner". */
	void ForEachGraph(TFunctionRef<void(const FAniMantisGraphInstance&, const FString& Path)> Visit, const FString& Path = FString()) const;

	/** The host input index of each input of Layer, by id and kind; false (with the input) when one is missing. */
	static bool MapLayerInputs(const FAniMantisDefinition& Host, const FAniMantisDefinition& Layer, TArray<int32>& OutMap, int32& OutMissing);

	/** Game thread, no update running: asset player times, machine states and smoothed inputs by node / input id, this
	 *  graph's and its linked layers' (keys "<layer path>.<id>"), for a graph that replaces it. */
	void CaptureCarryOver(struct FAniMantisCarryOver& Out) const;
	/** Game thread between updates: each inertialize node takes the pose history of Old's node with its id. */
	void TakeInertializationHistory(const FAniMantisGraphInstance& Old);
	/** This graph and every linked layer graph resume from Carry on their first update. */
	void SetCarryOver(const TSharedPtr<const struct FAniMantisCarryOver, ESPMode::ThreadSafe>& Carry);
};

/** A graph UseGraph / Reload built on the game thread, waiting for the proxy's next PreUpdate to replace the running one. */
struct FAniMantisPendingGraph
{
	TUniquePtr<FAniMantisGraphInstance> Graph;
	int32 Revision = 0;
	/** Seconds the proxy root crossfades from the last pose of the old graph (0: switch at once). */
	float BlendTime = 0.f;
};
