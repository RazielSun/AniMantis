// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Animation/AnimNodeBase.h"
#include "BlendStack/AnimNode_BlendStack.h"
#include "Animation/AnimNode_SequencePlayer.h"
#include "AnimNodes/AnimNode_BlendSpacePlayer.h"
#include "AnimNodes/AnimNode_Slot.h"
#include "Animation/AnimNodeSpaceConversions.h"
#include "BoneControllers/AnimNode_OrientationWarping.h"
#include "BoneControllers/AnimNode_ResetRoot.h"
#include "BoneControllers/AnimNode_Steering.h"
#include "AniMantisRuntimeSnapshot.h"
#include "Compiler/AniMantisDefinition.h"
#include "Runtime/Launch/Resources/Version.h"

struct FAniMantisGraphInstance;
struct FAnimNode_AssetPlayerBase;
class UBlendProfile;

/**
 * State machine over pose links. Crossfade: on a transition every state keeps its share of the old blend, scaled by
 * (1 - alpha), while the target grows to 1 over the blend time. A state entered from zero weight is re-initialized, so
 * one-shot states (jump, land) start from their first frame. mode="inertialize" switches instantly and asks the
 * enclosing stock inertialization node to hide the pop. At most one transition fires per update; authored order wins.
 */
struct FAniMantisNode_StateMachine : public FAnimNode_Base
{
	/** The proxy's update counter at this machine's last update (relevant again resets it to its entry). */
	FGraphTraversalCounter RelevancyCounter;
	TArray<FPoseLink> States;
	/** Per state: the asset player of a sequence/blendspace pose (for time_remaining), else null. */
	TArray<FAnimNode_AssetPlayerBase*> StatePlayers;
	/** Per state: the layer node of a layer pose (time_remaining reads its linked graph's most relevant player), else null. */
	TArray<struct FAniMantisNode_Layer*> StateLayers;
	/** Per state whose pose is neither: the asset players under it (time_remaining reads the most relevant). */
	TArray<TArray<FAnimNode_AssetPlayerBase*>> StateSubtreePlayers;
	const FAniMantisMachineDesc* Desc = nullptr;
	FAniMantisGraphInstance* Owner = nullptr;

	int32 Current = 0;
	float StateTime = 0.f;
	TArray<float> Weights;
	TArray<float> FromWeights;
	float BlendAlpha = 1.f;
	float BlendDuration = 0.f;
	/** The running crossfade's EAlphaBlendOption (BlendAlpha is linear time; weights take it through this curve). */
	uint8 BlendCurve = 0;
	/**
	 * The crossfades still running, oldest first, over BaseState (the stock state machine's active transition stack): a
	 * new transition does not freeze the one it interrupts, which keeps blending under it. The newest takes its curved
	 * alpha of the weight, each older one its alpha of what is left, BaseState the rest; a finished one drops itself and
	 * everything under it.
	 */
	struct FCrossfade
	{
		int32 To = INDEX_NONE;
		float Alpha = 0.f;
		float Duration = 0.f;
		uint8 Curve = 0;
		/** Its blend profile (each crossfade keeps its own, as the stock transitions do) and authored blend time. */
		const UBlendProfile* Profile = nullptr;
		float BaseTime = 0.f;
	};
	TArray<FCrossfade, TInlineAllocator<4>> Crossfades;
	int32 BaseState = 0;
	/** Transitions taken since initialization (tests and debug). */
	int32 TransitionCount = 0;
	/** By transition: its blend profile (from the mesh's skeleton), else null. */
	TArray<const UBlendProfile*> TransitionProfiles;
	/** The proxy of the running update (sync_valid reads its sync groups); null outside Update. */
	const FAnimInstanceProxy* UpdateProxy = nullptr;
	/** The running crossfade's blend profile (per-bone blend in Evaluate), and its authored duration. */
	const UBlendProfile* CrossfadeProfile = nullptr;
	float CrossfadeBaseDuration = 0.f;

	void Setup(const FAniMantisMachineDesc& InDesc, FAniMantisGraphInstance& InOwner);
	/** Worker, first update after a reload: jump to the named state (re-initializing it) with its elapsed time. */
	void Resume(const FAnimationUpdateContext& Context, FName StateId, float InStateTime);
	float GetCurrentStateWeight() const { return Weights.IsValidIndex(Current) ? Weights[Current] : 0.f; }

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
	virtual void GatherDebugData(FNodeDebugData& DebugData) override;

private:
	float ReadOperand(const FAniMantisOperand& Operand) const;
	bool Passes(const FAniMantisTransitionDesc& Transition) const;
	void StartTransition(const FAnimationUpdateContext& Context, const FAniMantisTransitionDesc& Transition);
	void EvaluateProfiledCrossfade(FPoseContext& Output, TConstArrayView<int32> Active);
	/** The crossfade stack bone by bone (a running crossfade has a blend profile): BaseState, then each crossfade's
	 *  target over it by that crossfade's per-bone weights. */
	void EvaluateCrossfadeStack(FPoseContext& Output);
};

/**
 * Aim offset over a stand-alone blend space player: evaluates the base pose, then accumulates the mesh-space rotation
 * additive blend space with alpha. The stock FAnimNode_RotationOffsetBlendSpace keeps its blend space in folded
 * anim-class data that only an AnimBlueprint provides, so it cannot be driven outside one in cooked builds.
 * Plain C++ (no USTRUCT): the stand-alone player struct is not exported for reflection inheritance.
 */
struct FAniMantisNode_AimOffset : public FAnimNode_BlendSpacePlayer_Standalone
{
	FPoseLink BasePose;
	float Alpha = 1.f;
	int32 LodThreshold = INDEX_NONE;
	float ActualAlpha = 0.f;
	bool bLodEnabled = true;

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
	virtual void UpdateAssetPlayer(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
	virtual void GatherDebugData(FNodeDebugData& DebugData) override;
	virtual int32 GetLODThreshold() const override { return LodThreshold; }
};

/**
 * Dead blending (D. Holden, "Dead Blending", 2023): on a request the last output pose keeps moving with its per-bone
 * velocity, which decays exponentially, while a smoothstep crossfade hands over to the new pose. kind="freeze" skips
 * the extrapolation (a plain crossfade from the frozen last pose; cheapest). Receives requests from state machine
 * transitions below it through the stock UE::Anim::IInertializationRequester graph message. The stock inertialization
 * nodes need AnimBlueprint class data (node index for tracing) and cannot run in a custom graph.
 */
struct FAniMantisNode_Inertialize : public FAnimNode_Base
{
	FPoseLink Source;
	bool bExtrapolate = true;

	/** A blend profile (time factors) scales each bone's blend time; null blends every bone over Duration. */
	void Request(float Duration, const UBlendProfile* Profile = nullptr);

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
	virtual void GatherDebugData(FNodeDebugData& DebugData) override;
	virtual bool NeedsDynamicReset() const override { return true; }
	virtual void ResetDynamics(ETeleportType InTeleportType) override;
	/** Drops the pose history and any blend (initialization only). */
	void ResetHistory();
	/** A graph swap: the pose history of the swapped-out graph's node with this id (same required bones). */
	void TakeHistory(const FAniMantisNode_Inertialize& Other);

	bool IsBlending() const { return bActive || PendingDuration >= 0.f; }

private:
	TArray<FTransform> Last;
	TArray<FTransform> Prev;
	/** Required bones the history was recorded for (CacheBones keeps the history while they stay the same). */
	TArray<FBoneIndexType> CachedBoneIndices;
	TArray<FTransform> From;
	TArray<FVector> LinearVelocity;
	TArray<FVector> AngularVelocity;
	float LastDeltaTime = 0.f;
	float HistoryDeltaTime = 0.f;
	/** Update time since the history was last written (Evaluate). */
	float TimeSinceEvaluate = 0.f;
	/** Older history is dropped: a request then switches without a blend. the limit grows with the measured
	 *  evaluation interval (URO skipping frames on far LODs), up to MaxHistoryAgeCap. */
	static constexpr float MaxHistoryAge = 0.25f;
	static constexpr float MaxHistoryAgeCap = 1.f;
	/** Update time between the last two evaluations (0: unknown). */
	float LastEvaluateInterval = 0.f;
	float PendingDuration = -1.f;
	const UBlendProfile* PendingProfile = nullptr;
	const UBlendProfile* Profile = nullptr;
	/** By compact bone, with a profile: the bone's blend time. */
	TArray<float> BoneDurations;
	float Duration = 0.f;
	float Elapsed = 0.f;
	bool bActive = false;
	bool bStart = false;
	int32 HistoryCount = 0;
};
/**
 * motion_matching offset_root, between the matcher and its pose history: the root
 * bone keeps its world yaw when the component turns and turns by the source's root motion (the matched clips' own turn),
 * so the feet stay planted and the history the matcher queries against sees the mesh still to turn. Hold (> 0.5): the
 * clips may only consume the offset; else the clips' turn applies whole
 * and the offset also decays by HalfLife (Interpolate). Clamped to MaxYaw degrees.
 */
struct FAniMantisNode_OffsetRoot : public FAnimNode_Base
{
	FPoseLink Source;
	float Hold = 0.f;
	/** > 0.5: both offsets go back to the component quickly. */
	float Release = 0.f;
	float HalfLife = 0.12f;
	float HoldHalfLife = 0.f;
	float MaxYaw = 90.f;
	/** Translation: 0 half-life is off. */
	float TranslationHalfLife = 0.f;
	/** Held (standing), the translation is pulled back this slowly instead (feet planted: a quick pull slides them). */
	float TranslationHoldHalfLife = 0.f;
	float MaxTranslation = 40.f;

	/** Degrees the root's world yaw differs from the component's (the mesh lagging a turn: opposite sign to the turn). */
	float GetOffsetYaw() const { return OffsetYaw; }

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
	virtual void GatherDebugData(FNodeDebugData& DebugData) override;

private:
	float OffsetYaw = 0.f;
	float LastComponentYaw = 0.f;
	float PendingComponentDelta = 0.f;
	FVector2D OffsetTranslation = FVector2D::ZeroVector;
	FVector2D LastComponentLocation = FVector2D::ZeroVector;
	FVector2D PendingComponentMove = FVector2D::ZeroVector;
	FQuat PendingComponentRotation = FQuat::Identity;
	float PendingDeltaSeconds = 0.f;
	bool bHasLastYaw = false;
	bool bPendingStep = false;
};

/**
 * blend_stack: the stock stand-alone blend stack, fed by the game. A request blends its clip in over the playing ones (the
 * stock FAnimNode_BlendStack::ConditionalBlendTo rule: a different asset, or forced); PlayRate drives the newest clip.
 */
struct FAniMantisNode_BlendStack : public FAnimNode_BlendStack_Standalone
{
	/** Set on the game thread between updates (the proxy's PreUpdate), consumed by the next update. */
	TOptional<FAniMantisBlendStackRequest> Pending;
	TObjectPtr<UMirrorDataTable> MirrorTable = nullptr;
	EAlphaBlendOption BlendOption = EAlphaBlendOption::Linear;
	float PlayRate = 1.f;
	bool bPlayRateBound = false;

	virtual void UpdateAssetPlayer(const FAnimationUpdateContext& Context) override;
	/** The newest clip loops (false without one). */
	bool IsCurrentLooping() const { return !AnimPlayers.IsEmpty() && AnimPlayers[0].IsLooping(); }
};

/** Live values of a matcher's / blend stack's clip graph, written by the graph instance every update (ApplyInputs). */
struct FAniMantisClipGraphParams
{
	FVector WarpDirection = FVector::ZeroVector;
	float SteerYaw = 0.f;
	bool bSteerOn = false;
	float TurnOn = 0.f;
	float Speed = 0.f;
};

/** A clip graph's input: the stock blend stack's player for this sample graph (what FAnimNode_BlendStackInput does in an
 *  AnimBlueprint, without its anim class lookup). */
struct FAniMantisNode_ClipInput : public FAnimNode_Base
{
	FAnimNode_BlendStack_Standalone* Stack = nullptr;
	int32 Sample = INDEX_NONE;

	FBlendStackAnimPlayer* GetPlayer() const;
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
};

/**
 * One sample graph of a stock blend stack (motion_matching or blend_stack clip_* attributes):
 * run on every clip the stack plays, not on their blend. The clip, then in component space steering of its root motion
 * toward the target yaw (the newest clip only), turn steering, orientation warping (alpha: the clip's own curve at its
 * own time) and a root reset, back to local space; the clip's play rate is matched to the speed by its curves first.
 */
struct FAniMantisNode_ClipGraph : public FAnimNode_Base
{
	FAniMantisNode_ClipInput Input;
	FAnimNode_ConvertLocalToComponentSpace ToComponent;
	FAnimNode_Steering Steer;
	FAnimNode_Steering Turn;
	FAnimNode_OrientationWarping Warp;
	FAnimNode_ResetRoot Reset;
	FAnimNode_ConvertComponentToLocalSpace ToLocal;
	const FAniMantisClipGraphParams* Params = nullptr;
	bool bSteer = false;
	bool bTurn = false;
	bool bWarp = false;
	bool bSpeed = false;
	FName WarpCurve;
	FName TurnCurve;
	FName SpeedCurve;
	FName SpeedAlphaCurve;

	/** Settings from the node, then the links Input -> ToComponent -> [Steer] -> [Turn] -> [Warp -> Reset] -> ToLocal. */
	void Setup(const FAniMantisNodeDesc& Desc, FAnimNode_BlendStack_Standalone* InStack, int32 InSample, const FAniMantisClipGraphParams* InParams);

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override { ToLocal.Initialize_AnyThread(Context); }
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override { ToLocal.CacheBones_AnyThread(Context); }
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override { ToLocal.Evaluate_AnyThread(Output); }
	virtual void GatherDebugData(FNodeDebugData& DebugData) override;
};

/**
 * Procedural look / aim chain (the Uncharted and MGS V way of pointing head and spine at a target): the requested yaw
 * and pitch (degrees, relative to the actor) are split evenly over the listed bones, root first, as rotations about the
 * component's up axis and its lateral axis, then clamped to Limit. Cheap: one component-space pass over a few bones.
 */
struct FAniMantisNode_LookAt : public FAnimNode_Base
{
	FPoseLink Source;
	TArray<FName> BoneNames;
	float Yaw = 0.f;
	float Pitch = 0.f;
	float Alpha = 1.f;
	float BlendSeconds = 0.f;
	float SmoothedAlpha = 0.f;
	float Limit = 90.f;
	FVector Forward = FVector(0.0, 1.0, 0.0);
	int32 LodThreshold = INDEX_NONE;
	/** Look at a world-space point instead of Yaw / Pitch: the angles come from the last bone towards Target. */
	bool bTarget = false;
	FVector Target = FVector::ZeroVector;

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
	virtual void GatherDebugData(FNodeDebugData& DebugData) override;
	virtual int32 GetLODThreshold() const override { return LodThreshold; }

private:
	/** Compact indices of BoneNames present at this LOD, parents first. */
	TArray<FCompactPoseBoneIndex> Bones;
	bool bLodEnabled = true;
};

/**
 * Points a weapon's bore at a target in the same frame (aim_weapon). The weapon hangs rigidly on Bone; Muzzle and Axis
 * are its bore in Bone's space, Pivot the point it turns about (the stock on the shoulder, or the wrist at zero). An
 * optional Chain (spine bones, parents first) takes ChainShare of the turn first, split evenly; then Bone turns about
 * the pivot by what is left, capped at Limit degrees (a pivot off the bone moves it: put an IK target bone here and
 * solve the arm after). Roll levels the weapon's Up against the component's up about the bore. The kick, in component
 * space, is added about the pivot afterwards at full weight; Alpha weighs the aim and the roll only.
 */
struct FAniMantisNode_AimWeapon : public FAnimNode_Base
{
	FPoseLink Source;
	FName BoneName;
	TArray<FName> ChainNames;
	FVector Target = FVector::ZeroVector;
	bool bTargetInWorld = true;
	FVector Muzzle = FVector::ZeroVector;
	FVector Axis = FVector(1.0, 0.0, 0.0);
	FVector Up = FVector::ZeroVector;
	FVector Pivot = FVector::ZeroVector;
	FVector KickLocation = FVector::ZeroVector;
	FVector KickRotation = FVector::ZeroVector;
	float ChainShare = 0.f;
	float Roll = 0.f;
	float Limit = 30.f;
	float Alpha = 1.f;
	int32 LodThreshold = INDEX_NONE;

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
	virtual void GatherDebugData(FNodeDebugData& DebugData) override;
	virtual int32 GetLODThreshold() const override { return LodThreshold; }

	/**
	 * The turn, in component space about Pivot, that puts the bore of a weapon on a bone at BoneTransform onto Target.
	 * Three passes: the muzzle moves as the bone turns about a pivot off the bore. Pure, for the specs.
	 */
	static FQuat SolveAim(const FTransform& BoneTransform, const FVector& Muzzle, const FVector& Axis, const FVector& Pivot,
		const FVector& Target);

	/** The last aim turn applied, degrees (debug and specs). */
	float LastAimDegrees = 0.f;

private:
	FCompactPoseBoneIndex Bone = FCompactPoseBoneIndex(INDEX_NONE);
	TArray<FCompactPoseBoneIndex> Chain;
	bool bLodEnabled = true;
};

/** steady_bone's settings: the shares of the swing removed, the level height and its weight, the mean's half-life and range. */
struct FAniMantisSteadySettings
{
	/** Share of the vertical swing about the mean removed, 0..1. */
	float Amount = 0.f;
	/** Share of the horizontal swing about the mean removed, 0..1. */
	float SideAmount = 0.f;
	/** Component-space height the mean is moved to, by HeightAlpha (0..1). */
	float Height = 0.f;
	float HeightAlpha = 0.f;
	/** Seconds for the mean to close half its distance to the bone. */
	float HalfLife = 0.2f;
	/** The swing removed saturates at this (cm): Range * tanh(swing / Range), so a stance change or a start (the bone far
	 *  from the mean) is followed at the bone's own speed. The mean never trails by more than three ranges. */
	float Range = 10.f;
};

/**
 * Steadies a bone's location (steady_bone), for the pelvis of a walk that bobs. A running mean of the bone's
 * component-space location follows it (Settings.HalfLife); Amount of the vertical swing about that mean and SideAmount
 * of the horizontal one are removed, saturating at Settings.Range, and HeightAlpha moves the mean's height to
 * Height. Alpha weighs all three. Only the bone moves (its children follow); put leg IK after it so the feet stay planted.
 */
struct FAniMantisNode_SteadyBone : public FAnimNode_Base
{
	FPoseLink Source;
	FName BoneName;
	FAniMantisSteadySettings Settings;
	float Alpha = 1.f;
	int32 LodThreshold = INDEX_NONE;

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
	virtual void GatherDebugData(FNodeDebugData& DebugData) override;
	virtual int32 GetLODThreshold() const override { return LodThreshold; }

	/**
	 * One step: moves Mean toward Location (half-life, range) and returns where the bone goes. Pure but for the mean,
	 * for the specs. bInOutHasMean false starts the mean on the bone.
	 */
	static FVector Step(const FVector& Location, FVector& InOutMean, bool& bInOutHasMean, float DeltaSeconds,
		const FAniMantisSteadySettings& Settings, float Alpha);

	/** The last move applied, cm (debug and specs). */
	FVector LastOffset = FVector::ZeroVector;

private:
	FCompactPoseBoneIndex Bone = FCompactPoseBoneIndex(INDEX_NONE);
	FVector Mean = FVector::ZeroVector;
	bool bHasMean = false;
	float PendingDeltaSeconds = 0.f;
	bool bLodEnabled = true;
};

/**
 * A pose more than one parent uses (the stock save/use cached pose pair in one node). As the stock node: parents only
 * record their update contexts; after the graph's update (FAniMantisGraphInstance::UpdateCaches) the source is updated
 * once, with the highest-weighted caller's context (sync group leadership and notify thresholds follow that weight).
 * The first parent to evaluate it evaluates and keeps the pose, later parents get the copy.
 */
struct FAniMantisNode_Cache : public FAnimNode_Base
{
	FPoseLink Source;

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
	virtual void GatherDebugData(FNodeDebugData& DebugData) override;

	/** Some parent updated it this update and the source has not been updated yet. */
	bool HasPendingUpdate() const { return !Calls.IsEmpty(); }
	/** After the graph's update: updates the source with the highest-weighted recorded context. */
	void PostGraphUpdate();

private:
	struct FCall
	{
		FAnimationUpdateContext Context;
		/** A copy of the caller's shared context (its graph messages, e.g. the inertialization requester above). */
		TUniquePtr<FAnimationUpdateSharedContext> Shared;
	};
	TArray<FCall, TInlineAllocator<2>> Calls;
	FGraphTraversalCounter UpdateCounter;
	FGraphTraversalCounter InitializationCounter;
	FGraphTraversalCounter CachedBonesCounter;
	FGraphTraversalCounter EvaluationCounter;
	FCompactHeapPose CachedPose;
	FBlendedHeapCurve CachedCurve;
	UE::Anim::FHeapAttributeContainer CachedAttributes;
};
/**
 * A stock component-space skeletal control (stride / orientation warping) in the local-space graph: local to component
 * space, the control, back to local space - the three stock nodes an AnimBlueprint inserts around such a node.
 */
struct FAniMantisNode_SpaceWrap : public FAnimNode_Base
{
	FAnimNode_ConvertLocalToComponentSpace ToComponent;
	FAnimNode_ConvertComponentToLocalSpace ToLocal;

	/** Links source -> ToComponent -> Control -> ToLocal; the control is owned elsewhere (the graph's aux nodes). */
	void Wire(FAnimNode_Base* Source, FAnimNode_Base* Control);

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override { ToLocal.Initialize_AnyThread(Context); }
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override { ToLocal.CacheBones_AnyThread(Context); }
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override { ToLocal.Update_AnyThread(Context); }
	virtual void Evaluate_AnyThread(FPoseContext& Output) override { ToLocal.Evaluate_AnyThread(Output); }
	virtual void GatherDebugData(FNodeDebugData& DebugData) override;
};
/**
 * A linked layer (the AniMantis form of LinkAnimClassLayers): runs the graph linked into it, whose input_pose node reads
 * Source. With no graph linked the layer passes Source through (or gives the reference pose). The game thread links a
 * new graph between updates (the proxy's PreUpdate); with BlendTime the next update asks the enclosing inertialize node
 * to hide the change. A linked graph's stock nodes are not in the proxy's custom node list, so their game-thread hooks
 * (OnInitializeAnimInstance, PreUpdate, ResetDynamics) go through this node.
 */
struct FAniMantisNode_Layer : public FAnimNode_Base
{
	FPoseLink Source;
	float BlendTime = 0.f;
	/** "Layer", or "Outer.Inner" for a layer of a linked graph. */
	FString Path;
	/** The graph this node belongs to (its definition is the linked graph's host). */
	FName PathName;
	FAniMantisGraphInstance* Owner = nullptr;
	TUniquePtr<FAniMantisGraphInstance> Linked;
	/** Graphs swapped out, with the owner's update serial at the swap: freed two updates later (GC still sees them). */
	TArray<TPair<uint64, TUniquePtr<FAniMantisGraphInstance>>> Retired;

	FAniMantisNode_Layer();
	virtual ~FAniMantisNode_Layer() override;

	/**
	 * Game thread. Makes Graph (may be null) the linked graph and frees the previous one. With a proxy the graph is
	 * live: its nodes get OnInitializeAnimInstance, then it is initialized and caches bones (a link at runtime); without
	 * one the proxy's own initialization does that later (a link at build).
	 */
	void Link(TUniquePtr<FAniMantisGraphInstance> Graph, FAnimInstanceProxy* Proxy = nullptr, const UAnimInstance* AnimInstance = nullptr);

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
	virtual void GatherDebugData(FNodeDebugData& DebugData) override;
	virtual bool NeedsOnInitializeAnimInstance() const override { return true; }
	virtual void OnInitializeAnimInstance(const FAnimInstanceProxy* InProxy, const UAnimInstance* InAnimInstance) override;
	virtual bool HasPreUpdate() const override { return true; }
	virtual void PreUpdate(const UAnimInstance* InAnimInstance) override;
	virtual bool NeedsDynamicReset() const override { return true; }
	virtual void ResetDynamics(ETeleportType InTeleportType) override;

private:
	FPoseLink GraphLink;
	/** The linked graph's nodes that need the game-thread hooks (nested layer nodes forward further). */
	TArray<FAnimNode_Base*> InitializeNodes;
	TArray<FAnimNode_Base*> PreUpdateNodes;
	TArray<FAnimNode_Base*> ResetNodes;
	bool bBlendPending = false;
	uint64 BlendSerial = 0;
	void DropRetired();
};

/**
 * The anim instance proxy's root: links the graph the proxy runs, so UseGraph and Reload can swap that graph
 * between updates without re-initializing the anim instance (its montages play on). The proxy's own node lists (the
 * game-thread hooks) hold only this node; it forwards OnInitializeAnimInstance, PreUpdate and ResetDynamics to the
 * linked graph's nodes, as a layer node does for its linked graph.
 */
struct FAniMantisNode_ProxyRoot : public FAnimNode_Base
{
	/**
	 * Game thread, no update running. Gathers the graph's hook nodes; with a proxy the graph is live (a swap): its nodes
	 * get OnInitializeAnimInstance, then it is initialized and caches bones. Without one, the proxy's initialization
	 * does that.
	 */
	void Link(FAniMantisGraphInstance* Graph, FAnimInstanceProxy* Proxy = nullptr, const UAnimInstance* AnimInstance = nullptr);

	/**
	 * Game thread between updates (a graph swap): crossfade from FromPose (the mesh's last local pose, by mesh
	 * bone index) to the new graph's output over Duration seconds, smoothstep. No-op for Duration <= 0 or no pose.
	 */
	void StartSwapBlend(TArray<FTransform>&& FromPose, float Duration);
	bool IsSwapBlending() const { return SwapDuration > 0.f; }

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override { GraphLink.Initialize(Context); }
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override { GraphLink.CacheBones(Context); }
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
	virtual void GatherDebugData(FNodeDebugData& DebugData) override { GraphLink.GatherDebugData(DebugData); }
	virtual bool NeedsOnInitializeAnimInstance() const override { return true; }
	virtual void OnInitializeAnimInstance(const FAnimInstanceProxy* InProxy, const UAnimInstance* InAnimInstance) override;
	virtual bool HasPreUpdate() const override { return true; }
	virtual void PreUpdate(const UAnimInstance* InAnimInstance) override;
	virtual bool NeedsDynamicReset() const override { return true; }
	virtual void ResetDynamics(ETeleportType InTeleportType) override;

private:
	FPoseLink GraphLink;
	TArray<FAnimNode_Base*> InitializeNodes;
	TArray<FAnimNode_Base*> PreUpdateNodes;
	TArray<FAnimNode_Base*> ResetNodes;
	/** The swap blend: the old graph's last pose (mesh bone order), its length and the time into it. */
	TArray<FTransform> SwapFrom;
	float SwapDuration = 0.f;
	float SwapElapsed = 0.f;
};

/** A layer graph's input pose: the Source of the layer node running it, or the reference pose on its own. */
/** additive_identity: the additive identity pose (the stock FAnimNode_RefPose folds its type: AnimBlueprint only). */
struct FAniMantisNode_AdditiveIdentity : public FAnimNode_Base
{
	virtual void Evaluate_AnyThread(FPoseContext& Output) override { Output.ResetToAdditiveIdentity(); }
	virtual void GatherDebugData(FNodeDebugData& DebugData) override { DebugData.AddDebugItem(DebugData.GetNodeName(this)); }
};

struct FAniMantisNode_InputPose : public FAnimNode_Base
{
	/** Set by the layer node that links this graph; it initializes and caches the link itself. */
	FPoseLink* HostSource = nullptr;

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override {}
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override {}
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
	virtual void GatherDebugData(FNodeDebugData& DebugData) override;
};

/**
 * The stock slot node, plus one thing a montage cannot ask for itself: when the slot's weight jumps (>= 0.9 in one
 * update) - a Sequencer animation section starting or ending, which sets the montage weight directly - it asks the
 * enclosing inertialize node to hide the pop. Only while a Sequencer (dynamic, transient, no blend-in) montage plays or
 * just played: a gameplay montage asset with a zero blend-in or a StopAllMontages(0) snaps as authored.
 * Without an inertialize node above, nothing is requested (no error, unlike a stock inertialized montage).
 */
struct FAniMantisNode_Slot : public FAnimNode_Slot
{
	/** Seconds of inertial blend on a jump; 0 disables. */
	float JumpBlendTime = 0.2f;
	/** Jumps seen since initialization (tests and debug). */
	int32 JumpCount = 0;
	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
#if ENGINE_MAJOR_VERSION > 5 || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 8)
	/** The stock evaluation without its Sequencer mixer hook: with the MovieSceneAnimMixer plugin enabled
	 *  the stock slot asks the anim instance for FAnimSubsystem_SequencerMixer, an AnimBlueprint class subsystem an
	 *  AniMantis instance does not have, and asserts. */
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
#endif
private:
	float LastSlotWeight = 0.f;
	bool bHasLastWeight = false;
	bool bLastSequencerMontage = false;
};
/** Distance-matching tables: (time, curve value) sampled from a clip's distance curve. */
namespace AniMantisDistance
{
	/** The first time the curve reaches Distance, interpolated; outside the curve, the end whose value is nearer. */
	float TimeAt(TConstArrayView<FVector2f> Table, float Distance);
	/** The curve's value at Time, interpolated. */
	float ValueAt(TConstArrayView<FVector2f> Table, float Time);
}

/**
 * Sequence evaluators and players as one node: one of Clips, picked by Pick when the
 * node becomes relevant (latched, from Start) or, with bRepick, every update (a change inertialized over RepickBlend).
 *  - Target >= 0 given (bTarget) and > 0: the time is where the distance curve reads -Target (DistanceMatchToTarget:
 *    stops, pivots before their turn point).
 *  - Advance given (bAdvance): otherwise the time moves on by Advance cm of the curve this update, its effective rate
 *    clamped by PlayRateClamp (AdvanceTimeByDistanceMatching: starts, pivots after the turn point).
 *  - Neither applies: plays at PlayRate, or at Speed / the clip's root motion speed with bSpeed (SetPlayrateToMatchSpeed:
 *    cycles), clamped by PlayRateClamp.
 */
struct FAniMantisNode_ClipPlayer : public FAnimNode_SequencePlayer_Standalone
{
	struct FClip
	{
		TObjectPtr<UAnimSequenceBase> Sequence;
		TSharedPtr<const TArray<FVector2f>> Distances;
		/** Root motion speed (cm/s) over the whole clip; 0 without root motion. */
		float RootSpeed = 0.f;
	};
	TArray<FClip> Clips;
	float Pick = 0.f;
	float Target = 0.f;
	float Advance = 0.f;
	float Speed = 0.f;
	float BasePlayRate = 1.f;
	float Start = 0.f;
	float RepickBlend = 0.2f;
	FVector2f PlayRateClamp = FVector2f(-1.f, -1.f);
	bool bTarget = false;
	bool bAdvance = false;
	bool bSpeed = false;
	bool bRepick = false;
	/** The picked clip (index into Clips), INDEX_NONE before the first update. */
	int32 Current = INDEX_NONE;

	/**
	 * A reload's carry-over: the first update plays Clip from Time instead of picking and starting fresh.
	 * Only in the update the carry-over is applied in (Update, the proxy's update counter then): a player not relevant
	 * then picks fresh when it is later (it played the pre-reload clip at its pre-reload time seconds on).
	 */
	void Resume(int32 Clip, float Time, int16 Update) { ResumeClip = Clip; ResumeTime = Time; ResumeUpdate = Update; }

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	virtual void UpdateAssetPlayer(const FAnimationUpdateContext& Context) override;
private:
	FGraphTraversalCounter RelevancyCounter;
	int32 ResumeClip = INDEX_NONE;
	float ResumeTime = 0.f;
	int16 ResumeUpdate = INDEX_NONE;
	float Clamped(float Rate) const;
};
