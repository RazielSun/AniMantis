// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Animation/AnimInstance.h"
#include "AniMantisRuntimeSnapshot.h"
#include "AniMantisAnimInstance.generated.h"

class UAniMantisGraphComponent;

/** Hosts may subclass it in C++ (UAniMantisGraphComponent::InstanceClass), never in Blueprint. */
UCLASS(Transient, NotBlueprintable)
class ANIMANTIS_API UAniMantisAnimInstance : public UAnimInstance
{
	GENERATED_BODY()
public:
	const FAniMantisRuntimeSnapshot& GetPublishedSnapshot() const { return Published; }
	bool HasCompleteGraph() const { return bCompleteGraph; }

	/**
	 * Host inputs for other plugins (dialogue performers, gameplay systems): set a `host` input of the running graph by
	 * id. They need no AniMantis types beyond this anim instance - and none at all when called by name through
	 * reflection (FindFunction("SetHostFloat") + ProcessEvent), so a plugin can drive AniMantis graphs without a module
	 * dependency on AniMantis. False when the graph has no such host input (nothing is changed, nothing is logged).
	 * Game thread; the value is read at the next update. A vector is the <vector id source="host"> input Id (its Id.x,
	 * Id.y, Id.z), set as a whole or not at all.
	 */
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	bool SetHostFloat(FName Id, float Value);
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	bool SetHostBool(FName Id, bool bValue);
	UFUNCTION(BlueprintCallable, Category = "AniMantis")
	bool SetHostVector(FName Id, FVector Value);
	/** The running graph has a host input Id (a float / bool, or a vector's Id.x). */
	UFUNCTION(BlueprintPure, Category = "AniMantis")
	bool HasHostInput(FName Id) const;
	/** The component whose graph this instance runs (null before initialization or without a graph). */
	UFUNCTION(BlueprintPure, Category = "AniMantis")
	UAniMantisGraphComponent* GetGraphComponent() const;

	/**
	 * Game thread: the pose history of the motion_matching node NodeId of the running graph (its stock
	 * FAnimNode_PoseSearchHistoryCollector, as AnimBlueprints reach it through a tagged node reference); null when the
	 * graph has no such node. For a host subclass that hands the history to its game (FPoseHistoryReference).
	 * NodeId may name a node of a linked layer graph, "Layer.Node". The pointer belongs to the running graph:
	 * a graph switch, reload or layer link frees it within two updates, so ask again each update, never keep it.
	 */
	FAnimNode_Base* FindMatchHistory(FName NodeId);

	/** Game thread: the blend_stack node NodeId of the running graph plays Request from the next update on (replaces a
	 *  request not yet taken). */
	void QueueBlendStack(FName NodeId, const struct FAniMantisBlendStackRequest& Request);

	/** Game thread: current asset player times and machine states, for a reload that keeps playback. */
	void CaptureCarryOver(struct FAniMantisCarryOver& Out);
	/**
	 * Game thread: run Graph (built for this instance's mesh) instead of the current graph from the next update on - the
	 * swap UseGraph and Reload make without re-initializing the instance, so montages play on. Playback carries
	 * over by node id. Replaces a graph queued earlier and not yet running.
	 */
	void QueueGraph(TSharedPtr<struct FAniMantisPendingGraph> Graph);
	/**
	 * Game thread: link Graph (null: none) into the layer node LayerId ("Outer.Inner" for a layer of a linked graph) on
	 * the next update. The proxy builds and initializes it in PreUpdate, between updates.
	 */
	void QueueLayer(FName LayerId, TSharedPtr<const struct FAniMantisPreparedGraph, ESPMode::ThreadSafe> Graph);
	/**
	 * The graph's stock nodes live outside reflection (plain heap structs), so their object references - above all the
	 * UControlRig a Control Rig node creates - are handed to the garbage collector here; an AnimBlueprint gets this from
	 * its node UPROPERTYs.
	 */
	static void AddReferencedObjects(UObject* InThis, FReferenceCollector& Collector);
	/**
	 * An AniMantis instance has no AnimBlueprint layer nodes, so the stock link does nothing; the graph component
	 * links the layer graphs UAniMantisSettings::LayerRules names for InClass instead.
	 */
	virtual void LinkAnimClassLayers(TSubclassOf<UAnimInstance> InClass) override;
	virtual void UnlinkAnimClassLayers(TSubclassOf<UAnimInstance> InClass) override;
protected:
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
	virtual void DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy) override;
private:
	friend struct FAniMantisAnimInstanceProxy;
	FAniMantisRuntimeSnapshot Published;
	bool bCompleteGraph = false;
	/** Set by the proxy's initialization (game thread): the component that prepared the running graph. */
	TWeakObjectPtr<UAniMantisGraphComponent> GraphComponent;
	TArray<TPair<FName, TSharedPtr<const struct FAniMantisPreparedGraph, ESPMode::ThreadSafe>>> PendingLayers;
	/** QueueBlendStack's requests until the proxy's next PreUpdate. */
	TArray<TPair<FName, struct FAniMantisBlendStackRequest>> PendingBlendStacks;
	/** QueueGraph's graph until the proxy's next PreUpdate. */
	TSharedPtr<struct FAniMantisPendingGraph> PendingGraph;
};
