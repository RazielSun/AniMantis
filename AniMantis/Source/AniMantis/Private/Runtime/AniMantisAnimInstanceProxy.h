// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Animation/AnimInstanceProxy.h"
#include "Runtime/AniMantisGraphInstance.h"
#include "Runtime/AniMantisInputs.h"
#include "Runtime/AniMantisNodes.h"

class UAniMantisGraphComponent;
struct FAniMantisDefinition;

struct FAniMantisAnimInstanceProxy : FAnimInstanceProxy
{
	virtual ~FAniMantisAnimInstanceProxy() override;
	virtual void Initialize(UAnimInstance* InAnimInstance) override;
	virtual void PreUpdate(UAnimInstance* InAnimInstance, float DeltaSeconds) override;
	virtual void PostUpdate(UAnimInstance* InAnimInstance) const override;
	virtual FAnimNode_Base* GetCustomRootNode() override;
	virtual void GetCustomNodes(TArray<FAnimNode_Base*>& OutNodes) override;
	/** The montages this update evaluates (worker-safe copy the base class makes in PreUpdate). */
	const TArray<FMontageEvaluationState>& GetMontageStates() const { return GetMontageEvaluationData(); }
	TUniquePtr<FAniMantisGraphInstance> Graph;
	TSharedPtr<const FAniMantisDefinition, ESPMode::ThreadSafe> Definition;
	TWeakObjectPtr<UAniMantisGraphComponent> Component;
	FAniMantisInputHistory History;
	int32 Revision = 0;
	/** Graphs swapped out by UseGraph / Reload, with the PreUpdate count at the swap: freed two updates later (the last
	 *  update's sync records still point into their asset players; GC still sees them). */
	TArray<TPair<uint64, TUniquePtr<FAniMantisGraphInstance>>> RetiredGraphs;
private:
	/** Game thread, start of PreUpdate: builds and links the layer graphs the anim instance queued. */
	void LinkPendingLayers(UAnimInstance* InAnimInstance);
	/** Game thread, start of PreUpdate: runs the graph UseGraph / Reload queued instead of the current one. */
	void SwapPendingGraph(UAnimInstance* InAnimInstance);
	/** Game thread: one warning per montage slot the graph cannot show (no slot, no SlotAliases entry). */
	void WarnUnplayedMontageSlots(const UAnimInstance* InAnimInstance);
	TSet<FName> WarnedSlots;
	/** Set in PreUpdate: the component's RewindTrace is written after this update (Rewind Debugger recording). */
	bool bTraceThisUpdate = false;
	/** The proxy's root: links Graph (stable across swaps; the proxy keeps a raw pointer to its root). */
	FAniMantisNode_ProxyRoot TopRoot;
	uint64 PreUpdateCount = 0;
};
