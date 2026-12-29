// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Components/ActorComponent.h"
#include "Animation/AnimationAsset.h"
#include "Compiler/AniMantisDiagnostic.h"
#include "AniMantisRuntimeSnapshot.h"
#include "Runtime/AniMantisMemberReader.h"
#include "Runtime/AniMantisPreparedGraph.h"
#include "AniMantisGraphComponent.generated.h"

class USkeletalMeshComponent;
class USkeleton;
class UAnimInstance;
class UBlendProfile;
class UAniMantisAnimInstance;
struct FAniMantisInputHistory;

/** A state machine as of the last update, in UAniMantisGraphComponent::RewindTrace. */
/** Resources a linked layer graph uses instead of its own, by resource id (LinkLayerWithResources). */
USTRUCT()
struct FAniMantisLayerResources
{
	GENERATED_BODY()
	UPROPERTY() TMap<FName, TObjectPtr<UObject>> Resources;
};

USTRUCT()
struct FAniMantisTraceMachine
{
	GENERATED_BODY()
	/** The machine node ("<layer path>.<id>" in a layer graph). */
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") FName Machine;
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") FName State;
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") float StateTime = 0.f;
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") float StateWeight = 0.f;
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") int32 Transitions = 0;
};

/** A motion_matching node as of the last update: the database searched, the clip and time it plays, the last search. */
USTRUCT()
struct FAniMantisTraceMatch
{
	GENERATED_BODY()
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") FName Node;
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") FName Database;
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") FName Clip;
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") float Time = 0.f;
	/** The last search's cost (-1: none yet). */
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") float Cost = 0.f;
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") bool bContinuing = false;
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") float PlayRate = 1.f;
};

/**
 * What the Rewind Debugger records of an AniMantis graph (M11): written after each update while the trace channel
 * ObjectProperties is on (a Rewind Debugger recording) and the component is traced (AniMantis.RewindTrace, default 1,
 * registers every AniMantis component; or "Trace Object Properties" on it). Shows in the component's Properties track.
 */
USTRUCT()
struct FAniMantisTrace
{
	GENERATED_BODY()
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") int64 UpdateSerial = 0;
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") TArray<FAniMantisTraceMachine> Machines;
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") TArray<FAniMantisTraceMatch> Matches;
	/** Input values by id (after remap, edge and smoothing as the update read them). */
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") TMap<FName, float> Inputs;
	/** Node weights by node id (top-level graph). */
	UPROPERTY(VisibleInstanceOnly, Category = "AniMantis") TMap<FName, float> NodeWeights;
};

/**
 * Runs one skeletal mesh of its actor on an AniMantis graph: swaps the mesh's anim class for UAniMantisAnimInstance and
 * restores the previous class (and animation mode) on deactivation. Set GraphPath and leave bActivateOnBeginPlay on for
 * a zero-code pawn, or drive it from code/Blueprint (UseGraph, ReloadGraph, DeactivateGraph, Set*Input).
 */
UCLASS(ClassGroup=(Animation), meta=(BlueprintSpawnableComponent))
class ANIMANTIS_API UAniMantisGraphComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UAniMantisGraphComponent();

	/** Project-relative graph file, e.g. Content/AniMantis/unarmed.xml. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AniMantis")
	FString GraphPath;

	/** The skeletal mesh component to drive, by name; None = the first skeletal mesh (ACharacter: GetMesh()). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AniMantis")
	FName MeshComponentName;

	/** Activate GraphPath in BeginPlay. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AniMantis")
	bool bActivateOnBeginPlay = true;

	/**
	 * The anim instance class the mesh runs: UAniMantisAnimInstance (None) or a C++ subclass, e.g. a host's that answers
	 * the Blueprint interface its game calls on the anim instance. Read when a graph activates.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AniMantis")
	TSubclassOf<UAniMantisAnimInstance> InstanceClass;

	/** Publish the per-update debug snapshot (inputs, node weights). Off by default: it copies arrays every update. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AniMantis|Debug")
	bool bPublishSnapshot = false;

	/**
	 * Seconds a graph swap in the running instance (UseGraph to another graph, Reload) crossfades from the last
	 * output pose of the old graph to the new one, so changing a stance graph does not pop. 0 switches at once.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AniMantis", meta = (ClampMin = "0", ClampMax = "2"))
	float GraphSwapBlendTime = 0.2f;

	/** Rewind Debugger record of the graph (machines, matchers, inputs, node weights): filled only while it is traced. */
	UPROPERTY(VisibleInstanceOnly, Transient, Category = "AniMantis|Debug")
	FAniMantisTrace RewindTrace;

	// Blueprint API.
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	bool UseGraph(const FString& ProjectRelativePath);
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	bool ReloadGraph() { return Reload(); }
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	bool DeactivateGraph();
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	bool SetFloatInput(FName Id, float Value);
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	bool SetBoolInput(FName Id, bool bValue) { return SetFloatInput(Id, bValue ? 1.f : 0.f); }
	/** A host <vector> input (its three inputs Id.x, Id.y, Id.z): all three or none. */
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	bool SetVectorInput(FName Id, FVector Value) { return SetVectorByHandle(FindHostVector(Id), Value); }
	/** Handle of a host <vector> input for SetVectorByHandle (no strings, no name lookups per call); INDEX_NONE
	 *  when unknown. Valid until the next (re)load. */
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	int32 FindHostVector(FName Id) const;
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	bool SetVectorByHandle(int32 Handle, FVector Value);
	/** Handle of a host input for SetInputByHandle (no name lookup); INDEX_NONE when unknown. Valid until the next (re)load. */
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	int32 FindHostInput(FName Id) const;
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	bool SetInputByHandle(int32 Handle, float Value);
	UFUNCTION(BlueprintPure, Category = "AniMantis")
	bool IsGraphActive() const;
	/**
	 * Active, the mesh still runs the AniMantis anim class (gameplay code may have set another class since), and that
	 * instance runs the graph (a re-initialization that could not build it, onto another skeleton or with a
	 * failed build, leaves the class with no graph and the pawn in its reference pose: HasStalledGraph).
	 */
	UFUNCTION(BlueprintPure, Category = "AniMantis")
	bool IsDrivingMesh() const;
	/** Active and the mesh still has the AniMantis class, but its instance runs no graph (InitFailed reported).
	 *  DeactivateGraph restores the mesh's prior class; UseGraph prepares again for the mesh as it is now. */
	UFUNCTION(BlueprintPure, Category = "AniMantis")
	bool HasStalledGraph() const;
	/** The mesh was given another anim class by someone else: drop the graph without restoring anything. */
	void ForgetMesh();
	UFUNCTION(BlueprintPure, Category = "AniMantis")
	int32 GetRevision() const;
	/** Current state of a state machine node as of the last finished anim update; None when unknown. */
	UFUNCTION(BlueprintPure, Category = "AniMantis")
	FName GetCurrentState(FName MachineId) const;
	/** The asset a motion_matching node plays as of the last finished update; None when unknown. */
	UFUNCTION(BlueprintPure, Category = "AniMantis")
	FName GetMatchedAsset(FName NodeId) const;
	/** A motion_matching node's offset_root (degrees the mesh's root lags the component's yaw) as of the last finished
	 *  update; 0 when the node has none or is unknown. */
	UFUNCTION(BlueprintPure, Category = "AniMantis")
	float GetOffsetRootYaw(FName NodeId) const;

	/**
	 * The path ahead for motion_matching trajectory="path" (world-space ground points, as navigation gives them; the
	 * last one is the goal): replaces the controller's path following until ClearTrajectoryPath. For movers that do not
	 * use UPathFollowingComponent (scripted walks, a game's own steering). At most FAniMantisPathMotion::MaxPoints are
	 * used. Game thread; read at the next update.
	 */
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	void SetTrajectoryPath(const TArray<FVector>& Points) { TrajectoryPath = Points; }
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	void ClearTrajectoryPath() { TrajectoryPath.Reset(); }

	/**
	 * blend_stack NodeId plays Asset from StartTime, blended in over BlendTime (with BlendProfile when given) over the clips
	 * playing, from the next update on - unless it is the clip playing already and bForce is off (the stock blend stack's
	 * rule). Game thread. False when the running graph has no such node.
	 */
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	bool PlayBlendStack(FName NodeId, UAnimationAsset* Asset, float StartTime, bool bLoop, float BlendTime, UBlendProfile* BlendProfile, bool bMirror, bool bForce);
	/** blend_stack NodeId as of the last finished update (its newest clip, time, length, looping); false when unknown. */
	bool GetBlendStackState(FName NodeId, FAniMantisRuntimeBlendStack& Out) const;

	/**
	 * The whole trajectory for motion_matching trajectory="host" (world space, the stock FTransformTrajectory: history,
	 * the sample at the update's delta time, prediction), e.g. PoseSearchGenerateTransformTrajectory followed by
	 * HandleTransformTrajectoryWorldCollisions. Game thread, before the mesh updates; every
	 * update copies the last one given into the host nodes' pose histories.
	 */
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	void SetHostTrajectory(const FTransformTrajectory& Trajectory) { HostTrajectory = Trajectory; }

	/**
	 * Links a graph (project-relative XML or graph asset path) into a layer node of the active graph - the AniMantis
	 * LinkAnimClassLayers. LayerId is the layer node's id, "Outer.Inner" for a layer of a linked graph; an empty path
	 * links nothing (the layer passes its input pose through). The graph's inputs must be inputs of the layer's host
	 * graph (same id and kind): it reads their values. Takes effect on the next update, blended by the layer's blend
	 * time; survives reloads (ResetLayer drops it).
	 */
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	bool LinkLayer(FName LayerId, const FString& LayerGraph);
	/**
	 * LinkLayer with some of the graph's resources replaced, by resource id: one graph per kind of item, the item's own
	 * clips from data (an animation sequence for a <sequence>, a blend space for a <blendspace>, on a compatible
	 * skeleton; anything else, or an id the graph lacks, fails the link). Kept with the layer's choice through reloads
	 * and re-initializations; LinkLayer and ResetLayer drop them.
	 */
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	bool LinkLayerWithResources(FName LayerId, const FString& LayerGraph, const TMap<FName, UObject*>& Resources);
	/** Links the layer's default graph (its graph attribute) again and forgets LinkLayer's choice. */
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	bool ResetLayer(FName LayerId);
	/** Source path of the graph linked into a layer (empty: none or no such layer). */
	UFUNCTION(BlueprintPure, Category = "AniMantis")
	FString GetLinkedLayer(FName LayerId) const;
	/**
	 * What LinkAnimClassLayers does on an AniMantis instance. The most derived UAniMantisSettings::LayerRules entry
	 * whose LayerClass is Class or a parent links its layer graphs, with the resources it maps read from Class's
	 * defaults. False when no rule matches or a link fails (the others still apply).
	 */
	bool LinkLayerClass(TSubclassOf<UAnimInstance> Class);
	/** UnlinkAnimClassLayers: resets the layers Class's rule linked, when they still hold its graphs. */
	bool UnlinkLayerClass(TSubclassOf<UAnimInstance> Class);
	/** The layer class linked last through LinkLayerClass and not unlinked since (null: none): its defaults are the
	 *  equipped item's settings. */
	UFUNCTION(BlueprintPure, Category = "AniMantis")
	UClass* GetLastLinkedLayerClass() const;

	bool UseGraphFile(USkeletalMeshComponent& Mesh, const FString& ProjectRelativePath);
	/** Recompiles (bForceRecompile, the default) or takes the compiled-graph cache as it is, and swaps the graph in. */
	bool Reload(bool bForceRecompile = true);
	const FString& GetSourcePath() const { return SourcePath; }
	/** The graph path the active graph was activated from, as given (a file, or a graph asset's object path). */
	const FString& GetActivePath() const { return ActivePath; }
	const FAniMantisDiagnosticList& GetLastDiagnostics() const { return LastDiagnostics; }
	const FAniMantisRuntimeSnapshot* GetPublishedSnapshot() const;
	USkeletalMeshComponent* GetTargetMesh() const { return TargetMesh.Get(); }
	const FAniMantisPreparedGraph* GetPreparedGraphForInit() const;
	/** The mesh MeshComponentName names (or the first skeletal mesh of the owner). */
	USkeletalMeshComponent* FindDefaultMesh() const;
	/** Tests only: the next Count post-initialization verifications of a reload report failure (and the reload takes the
	 *  re-initialization path instead of the swap in the running instance). */
	void SetAutomationVerifyFailures(int32 Count) { AutomationVerifyFailures = Count; }
	/** Game thread (proxy initialization): the replaced AnimBlueprint's root motion mode onto the AniMantis instance. */
	void ApplyPriorRootMotionMode(UAnimInstance& Instance) const;
protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void BeginDestroy() override;
private:
	friend struct FAniMantisAnimInstanceProxy;
	/** Game thread, from the proxy's PreUpdate. */
	void BuildInputSnapshot(const FAniMantisDefinition& Definition, const UAnimInstance* AnimInstance, float DeltaSeconds, FAniMantisInputHistory& History, TArray<float>& OutValues) const;
	/** Host input pulses by slot of From, moved to the slots of the same input ids in To. */
	static TArray<uint8> RemapHostPulses(const FAniMantisDefinition& From, const FAniMantisDefinition& To, const TArray<uint8>& Pulses);
	/** True while BuildInputSnapshot reads owner members (UseGraph / Reload / Deactivate refuse meanwhile). */
	mutable bool bReadingInputs = false;
	bool Prepare(const FString& Path, bool bForce, USkeletalMeshComponent& Mesh, FAniMantisPreparedGraph& OutPrepared, TArray<TObjectPtr<UObject>>& OutResources, TArray<float>& OutHost, TArray<FAniMantisMemberReader>& OutReaders);
	bool IsEligible(const USkeletalMeshComponent& Mesh) const;
	bool VerifyLive(USkeletalMeshComponent& Mesh) const;
	/** InstanceClass, or UAniMantisAnimInstance. */
	UClass* GetInstanceClass() const;
	/** Class is UAniMantisAnimInstance or a subclass. */
	static bool IsAniMantisClass(const UClass* Class);
	bool VerifyAfterInit(USkeletalMeshComponent& Mesh);
	bool UseGraphFileInternal(USkeletalMeshComponent& Mesh, const FString& Path, bool bForce);
	/** The graphs Definition's layer nodes link (defaults or LayerOverrides), prepared recursively; Stack holds the
	 *  source paths of the hosts above (cycle and depth check). */
	bool PrepareLayers(const FAniMantisDefinition& Definition, const FString& Prefix, bool bForce, USkeletalMeshComponent& Mesh, TArray<FString>& Stack,
		TMap<FName, FAniMantisPreparedGraphPtr>& OutLayers, TArray<TObjectPtr<UObject>>& OutResources, FAniMantisDiagnosticList& Diagnostics);
	bool PrepareLayerGraph(const FString& LayerGraph, const FAniMantisDefinition& Host, const FString& LayerPath, bool bForce, USkeletalMeshComponent& Mesh,
		TArray<FString>& Stack, FAniMantisPreparedGraphPtr& OutGraph, TArray<TObjectPtr<UObject>>& OutResources, FAniMantisDiagnosticList& Diagnostics);
	/** copy_pose component names against the owner. */
	void CheckComponents(const FAniMantisDefinition& Definition, FAniMantisDiagnosticList& Diagnostics) const;
	bool LinkLayerInternal(FName LayerId, const FString* LayerGraph, const TMap<FName, UObject*>* Resources = nullptr);
	/** Puts LayerResourceOverrides[LayerPath] into Objects (Definition's resolved resources); false with diagnostics. */
	bool ApplyResourceOverrides(const FAniMantisDefinition& Definition, const FString& LayerPath, const USkeleton& Skeleton, TArray<UObject*>& Objects,
		FAniMantisDiagnosticList& Diagnostics) const;
	static void CollectResources(const FAniMantisPreparedGraph& Graph, TArray<TObjectPtr<UObject>>& OutResources);
	/** The graph path the active graph was activated from (as given; Reload keeps it). */
	FString ActivePath;
	/** By layer path: the graph LinkLayer chose (empty: none). */
	TMap<FString, FString> LayerOverrides;
	/** Layer classes linked through LinkLayerClass, in order (re-applied when adoption replaces an AnimBlueprint). */
	TArray<TWeakObjectPtr<UClass>> LinkedLayerClasses;
	/** By layer id, the layer class whose LinkLayerClass linked it last; UnlinkLayerClass resets only its own. Any
	 *  other link of the layer clears the entry. */
	TMap<FName, TWeakObjectPtr<UClass>> LayerClassOwners;
	/** By layer path: resources LinkLayerWithResources replaced in the graph linked there. */
	UPROPERTY(Transient) TMap<FString, FAniMantisLayerResources> LayerResourceOverrides;
	int32 AutomationVerifyFailures = 0;
	void Report(EAniMantisDiagnosticCode Code, const FString& Message);
	/** Active and the mesh has the AniMantis class (with or without a graph running): "still ours". */
	bool OwnsMeshClass() const;
	/** HostInputRejected: the diagnostic every time, the log line once per component (a host writing an input the graph
	 *  lacks, or writing while no graph is active, does it every frame). */
	void RejectHostInput();
	void Release(bool bRestore);
	TWeakObjectPtr<USkeletalMeshComponent> TargetMesh;
	UPROPERTY(Transient) TSubclassOf<UAnimInstance> PriorClass;
	/** EAnimationMode::Type of the mesh before activation (kept as a byte: the enum lives in SkeletalMeshComponent.h). */
	uint8 PriorMode = 0;
	/** ERootMotionMode::Type of the replaced anim instance, when there was one. */
	uint8 PriorRootMotionMode = 0;
	bool bHasPriorRootMotion = false;
	bool bLoggedHostInputRejected = false;
	/** The mesh asset's skeleton, or null (no asset). */
	static USkeleton* MeshSkeleton(const USkeletalMeshComponent& Mesh);
	UPROPERTY(Transient) TArray<TObjectPtr<UObject>> ActiveResources;
	UPROPERTY(Transient) TArray<TObjectPtr<UObject>> PendingResources;
	UPROPERTY(Transient) TArray<TObjectPtr<UObject>> RetiredResources;
	TOptional<FAniMantisPreparedGraph> Active;
	TOptional<FAniMantisPreparedGraph> Pending;
	TArray<float> HostValues;
	/** Per host slot, since the last input snapshot: bit 1 set true, bit 2 set false (edge inputs; the proxy clears it). */
	mutable TArray<uint8> HostPulses;
	/** Game thread, after an update: copies the published snapshot into RewindTrace (only while traced). */
	void RecordTrace(const FAniMantisRuntimeSnapshot& Snapshot);
	/** Registered for object property tracing by AniMantis.RewindTrace (once). */
	bool bRewindRegistered = false;
	/** SetTrajectoryPath's points (empty: the controller's path following). */
	TArray<FVector> TrajectoryPath;
	/** SetHostTrajectory's trajectory (empty: none given yet). */
	FTransformTrajectory HostTrajectory;
	/** Input index of each host value slot, for FindHostInput. */
	TArray<int32> HostInputIndices;
	TArray<FAniMantisMemberReader> MemberReaders;
	FString SourcePath;
	FAniMantisDiagnosticList LastDiagnostics;
};
