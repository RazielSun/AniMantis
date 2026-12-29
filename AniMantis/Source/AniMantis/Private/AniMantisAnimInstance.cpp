// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "AniMantisAnimInstance.h"

#include "AniMantisGraphComponent.h"
#include "Animation/AnimNode_AssetPlayerBase.h"
#include "Runtime/AniMantisAnimInstanceProxy.h"
#include "Runtime/AniMantisNodes.h"
#include "Runtime/AniMantisPreparedGraph.h"

namespace AniMantisAnimInstancePrivate
{
	void AddPreparedReferences(const FAniMantisPreparedGraph* Prepared, FReferenceCollector& Collector, const UObject* Referencer)
	{
		if (!Prepared)
		{
			return;
		}
		for (UObject* Resource : Prepared->ResolvedResources)
		{
			Collector.AddReferencedObject(Resource, Referencer);
		}
		for (const TPair<FName, TSharedPtr<const FAniMantisPreparedGraph, ESPMode::ThreadSafe>>& Layer : Prepared->Layers)
		{
			AddPreparedReferences(Layer.Value.Get(), Collector, Referencer);
		}
	}
}

FAnimInstanceProxy* UAniMantisAnimInstance::CreateAnimInstanceProxy()
{
	return new FAniMantisAnimInstanceProxy();
}

void UAniMantisAnimInstance::DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy)
{
	delete static_cast<FAniMantisAnimInstanceProxy*>(InProxy);
}

void UAniMantisAnimInstance::AddReferencedObjects(UObject* InThis, FReferenceCollector& Collector)
{
	Super::AddReferencedObjects(InThis, Collector);
	UAniMantisAnimInstance* This = static_cast<UAniMantisAnimInstance*>(InThis);
	// The raw member, not GetProxyOnAnyThread: that would create a proxy or wait on parallel work from the collector.
	const FAniMantisAnimInstanceProxy* Proxy = static_cast<const FAniMantisAnimInstanceProxy*>(This->AnimInstanceProxy);
	if (Proxy && Proxy->Graph)
	{
		// The graph and every graph linked into its layers.
		Proxy->Graph->AddReferencedObjects(Collector, This);
	}
	if (Proxy)
	{
		for (const TPair<uint64, TUniquePtr<FAniMantisGraphInstance>>& Retired : Proxy->RetiredGraphs)
		{
			Retired.Value->AddReferencedObjects(Collector, This);
		}
	}
	if (This->PendingGraph.IsValid() && This->PendingGraph->Graph)
	{
		This->PendingGraph->Graph->AddReferencedObjects(Collector, This);
	}
	// Queued layer graphs are not built yet: their resolved resources are plain pointers until LinkPendingLayers.
	for (const TPair<FName, TSharedPtr<const FAniMantisPreparedGraph, ESPMode::ThreadSafe>>& Pending : This->PendingLayers)
	{
		AniMantisAnimInstancePrivate::AddPreparedReferences(Pending.Value.Get(), Collector, This);
	}
}

void UAniMantisAnimInstance::QueueGraph(TSharedPtr<FAniMantisPendingGraph> Graph)
{
	check(IsInGameThread());
	PendingGraph = MoveTemp(Graph);
	// Layer links queued before were made on the old graph: the new one was prepared with the component's current
	// choices. Links queued after this call target the new graph (applied right after the swap).
	PendingLayers.Reset();
}

void UAniMantisAnimInstance::QueueLayer(const FName LayerId, TSharedPtr<const FAniMantisPreparedGraph, ESPMode::ThreadSafe> Graph)
{
	check(IsInGameThread());
	// A new graph in LayerId replaces every layer inside the old one: links queued for those inner layers are stale.
	const FString Inner = LayerId.ToString() + TEXT(".");
	PendingLayers.RemoveAll([LayerId, &Inner](const TPair<FName, TSharedPtr<const FAniMantisPreparedGraph, ESPMode::ThreadSafe>>& Item)
	{
		return Item.Key == LayerId || Item.Key.ToString().StartsWith(Inner);
	});
	PendingLayers.Add({LayerId, MoveTemp(Graph)});
}

void UAniMantisAnimInstance::CaptureCarryOver(FAniMantisCarryOver& Out)
{
	// Waits for any in-flight parallel work on this instance before reading the proxy.
	FAniMantisAnimInstanceProxy& Proxy = GetProxyOnGameThread<FAniMantisAnimInstanceProxy>();
	if (Proxy.Graph && Proxy.Definition)
	{
		Proxy.Graph->CaptureCarryOver(Out);
		AniMantisInputs::CaptureEdgeHistory(*Proxy.Definition, Proxy.History, Out.EdgeInputs);
	}
}

void UAniMantisAnimInstance::QueueBlendStack(const FName NodeId, const FAniMantisBlendStackRequest& Request)
{
	check(IsInGameThread());
	PendingBlendStacks.RemoveAll([NodeId](const TPair<FName, FAniMantisBlendStackRequest>& Item) { return Item.Key == NodeId; });
	PendingBlendStacks.Add({NodeId, Request});
}

FAnimNode_Base* UAniMantisAnimInstance::FindMatchHistory(const FName NodeId)
{
	check(IsInGameThread());
	FAniMantisAnimInstanceProxy& Proxy = GetProxyOnGameThread<FAniMantisAnimInstanceProxy>();
	int32 Index = INDEX_NONE;
	const FAniMantisGraphInstance* Graph = Proxy.Graph ? Proxy.Graph->FindNodeGraph(NodeId, Index) : nullptr;
	return Graph && Graph->Collectors.IsValidIndex(Index) ? Graph->Collectors[Index] : nullptr;
}

UAniMantisGraphComponent* UAniMantisAnimInstance::GetGraphComponent() const
{
	return GraphComponent.Get();
}

void UAniMantisAnimInstance::LinkAnimClassLayers(const TSubclassOf<UAnimInstance> InClass)
{
	Super::LinkAnimClassLayers(InClass);
	if (UAniMantisGraphComponent* Component = GraphComponent.Get())
	{
		Component->LinkLayerClass(InClass);
	}
}

void UAniMantisAnimInstance::UnlinkAnimClassLayers(const TSubclassOf<UAnimInstance> InClass)
{
	Super::UnlinkAnimClassLayers(InClass);
	if (UAniMantisGraphComponent* Component = GraphComponent.Get())
	{
		Component->UnlinkLayerClass(InClass);
	}
}

bool UAniMantisAnimInstance::SetHostFloat(const FName Id, const float Value)
{
	// By handle: an id the graph lacks is a quiet false (no HostInputRejected diagnostic on the component).
	UAniMantisGraphComponent* Component = GraphComponent.Get();
	const int32 Handle = Component ? Component->FindHostInput(Id) : INDEX_NONE;
	return Handle != INDEX_NONE && Component->SetInputByHandle(Handle, Value);
}

bool UAniMantisAnimInstance::SetHostBool(const FName Id, const bool bValue)
{
	return SetHostFloat(Id, bValue ? 1.f : 0.f);
}

bool UAniMantisAnimInstance::SetHostVector(const FName Id, const FVector Value)
{
	UAniMantisGraphComponent* Component = GraphComponent.Get();
	if (!Component)
	{
		return false;
	}
	// All three components or none: a graph without this vector is left untouched (one lookup, no strings).
	const int32 Handle = Component->FindHostVector(Id);
	return Handle != INDEX_NONE && !Value.ContainsNaN() && Component->SetVectorByHandle(Handle, Value);
}

bool UAniMantisAnimInstance::HasHostInput(const FName Id) const
{
	const UAniMantisGraphComponent* Component = GraphComponent.Get();
	return Component && (Component->FindHostInput(Id) != INDEX_NONE || Component->FindHostVector(Id) != INDEX_NONE);
}