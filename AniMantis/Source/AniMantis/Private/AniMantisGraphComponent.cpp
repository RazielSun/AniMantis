// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "AniMantisGraphComponent.h"

#include "AniMantisGraphAsset.h"

#include "AniMantisAnimInstance.h"
#include "AniMantisLog.h"
#include "Compiler/AniMantisCompiler.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "Runtime/AniMantisGraphInstance.h"
#include "Runtime/AniMantisInputs.h"
#include "Runtime/AniMantisNodes.h"
#include "Runtime/AniMantisPoseSource.h"
#include "Runtime/AniMantisPreparedGraph.h"
#include "Runtime/AniMantisResolver.h"
#include "Animation/AnimSequence.h"
#include "Animation/BlendSpace.h"

UAniMantisGraphComponent::UAniMantisGraphComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

namespace AniMantisGraphComponentPrivate
{
	/**
	 * copy_pose / retarget read their source's pose of this frame: the driven mesh ticks after each source mesh
	 * (the stock nodes assume it; an AnimBlueprint gets the same from the editor's attach-parent ordering).
	 */
	void TickAfterPoseSources(USkeletalMeshComponent& Mesh, const FAniMantisDefinition& Definition)
	{
		for (const FAniMantisNodeDesc& Node : Definition.Nodes)
		{
			if (Node.Kind != EAniMantisNodeKind::CopyPose && Node.Kind != EAniMantisNodeKind::Retarget)
			{
				continue;
			}
			USkeletalMeshComponent* Source = AniMantisPoseSource::Find(Mesh, Node.Name);
			if (Source && Source != &Mesh)
			{
				Mesh.PrimaryComponentTick.AddPrerequisite(Source, Source->PrimaryComponentTick);
			}
		}
	}

	/** The graph and every graph linked into its layers (a layer's copy_pose / retarget had no prerequisite). */
	void TickAfterPoseSources(USkeletalMeshComponent& Mesh, const FAniMantisPreparedGraph& Graph)
	{
		TickAfterPoseSources(Mesh, *Graph.Definition);
		for (const TPair<FName, FAniMantisPreparedGraphPtr>& Layer : Graph.Layers)
		{
			if (Layer.Value)
			{
				TickAfterPoseSources(Mesh, *Layer.Value);
			}
		}
	}
}

USkeletalMeshComponent* UAniMantisGraphComponent::FindDefaultMesh() const
{
	const AActor* Owner = GetOwner();
	if (!Owner)
	{
		return nullptr;
	}
	if (MeshComponentName.IsNone())
	{
		if (const ACharacter* Character = Cast<ACharacter>(Owner); Character && Character->GetMesh())
		{
			return Character->GetMesh();
		}
	}
	TInlineComponentArray<USkeletalMeshComponent*> Meshes(Owner);
	for (USkeletalMeshComponent* Mesh : Meshes)
	{
		if (Mesh && (MeshComponentName.IsNone() || Mesh->GetFName() == MeshComponentName))
		{
			return Mesh;
		}
	}
	return nullptr;
}

bool UAniMantisGraphComponent::IsEligible(const USkeletalMeshComponent& Mesh) const
{
	// Any animation mode is fine: the prior class and mode are restored on release.
	return Mesh.GetOwner() == GetOwner() && Mesh.IsRegistered() && Mesh.GetSkeletalMeshAsset() && Mesh.GetSkeletalMeshAsset()->GetSkeleton();
}

void UAniMantisGraphComponent::Report(const EAniMantisDiagnosticCode Code, const FString& Message)
{
	LastDiagnostics.Reset(32);
	FAniMantisDiagnostic D;
	D.Code = Code;
	D.Message = Message;
	D.SourcePath = SourcePath;
	LastDiagnostics.Add(MoveTemp(D));
	UE_LOG(LogAniMantis, Warning, TEXT("%s: %s"), *GetNameSafe(GetOwner()), *Message);
}

void UAniMantisGraphComponent::RejectHostInput()
{
	LastDiagnostics.Reset(32);
	FAniMantisDiagnostic D;
	D.Code = EAniMantisDiagnosticCode::HostInputRejected;
	D.Message = TEXT("AniMantis host input rejected");
	D.SourcePath = SourcePath;
	LastDiagnostics.Add(MoveTemp(D));
	if (!bLoggedHostInputRejected)
	{
		bLoggedHostInputRejected = true;
		UE_LOG(LogAniMantis, Warning, TEXT("%s: AniMantis host input rejected (no active graph, or the graph lacks the input; logged once)"),
			*GetNameSafe(GetOwner()));
	}
}

bool UAniMantisGraphComponent::Prepare(const FString& Path, const bool bForce, USkeletalMeshComponent& Mesh, FAniMantisPreparedGraph& OutPrepared,
	TArray<TObjectPtr<UObject>>& OutResources, TArray<float>& OutHost, TArray<FAniMantisMemberReader>& OutReaders)
{
	FAniMantisDiagnosticList Diagnostics;
	// A graph asset (cooked builds) or a project-relative XML file.
	FAniMantisDefinitionPtr Definition = UAniMantisGraphAsset::IsAssetPath(Path) ? UAniMantisGraphAsset::CompileCached(Path, Diagnostics, bForce)
		: AniMantisCompiler::CompileFileCached(Path, Diagnostics, bForce);
	if (!Definition || Diagnostics.HasErrors())
	{
		LastDiagnostics = MoveTemp(Diagnostics);
		return false;
	}
	// A mesh can lose its asset (SetSkeletalMesh(nullptr)) while a graph is active: fail, never dereference.
	USkeleton* Skeleton = MeshSkeleton(Mesh);
	if (!Skeleton)
	{
		FAniMantisDiagnostic D;
		D.SourcePath = Definition->SourcePath;
		D.Code = EAniMantisDiagnosticCode::MeshNotEligible;
		D.Message = FString::Printf(TEXT("%s has no skeletal mesh asset with a skeleton"), *Mesh.GetName());
		Diagnostics.Add(MoveTemp(D));
		LastDiagnostics = MoveTemp(Diagnostics);
		return false;
	}
	TArray<UObject*> Objects;
	if (!AniMantisResolver::Resolve(*Definition, *Skeleton, Objects, Diagnostics))
	{
		LastDiagnostics = MoveTemp(Diagnostics);
		return false;
	}
	if (const UWorld* World = GetWorld(); World && World->IsGameWorld())
	{
		AniMantisResolver::WaitForPoseIndexes(Objects);
	}

	// owner.<Member> inputs bind against the owning actor's class; copy_pose names a component of the owner.
	OutReaders.Reset();
	OutReaders.SetNum(Definition->Inputs.Num());
	const AActor* Owner = GetOwner();
	for (int32 Index = 0; Index < Definition->Inputs.Num(); ++Index)
	{
		const FAniMantisInputDesc& Input = Definition->Inputs[Index];
		if (Input.Source != EAniMantisInputSource::OwnerMember)
		{
			continue;
		}
		FString Why;
		if (!Owner || !FAniMantisMemberReader::Bind(*Owner->GetClass(), Input.OwnerMember, OutReaders[Index], Why))
		{
			FAniMantisDiagnostic D;
			D.SourcePath = Definition->SourcePath;
			D.Line = Input.Line;
			D.Code = EAniMantisDiagnosticCode::OwnerMemberNotFound;
			D.Message = Owner ? Why : TEXT("no owner");
			Diagnostics.Add(MoveTemp(D));
		}
	}
	CheckComponents(*Definition, Diagnostics);
	if (Diagnostics.HasErrors())
	{
		LastDiagnostics = MoveTemp(Diagnostics);
		return false;
	}

	OutPrepared.Definition = Definition.ToSharedRef();
	OutPrepared.ResolvedResources = Objects;
	OutPrepared.Skeleton = Skeleton;
	OutResources.Reset();
	for (UObject* Object : Objects)
	{
		OutResources.Add(Object);
	}
	// Linked layers: each layer's graph (its default or LinkLayer's choice), prepared like this one.
	OutPrepared.Layers.Reset();
	TArray<FString> Stack{Definition->SourcePath};
	if (!PrepareLayers(*Definition, FString(), bForce, Mesh, Stack, OutPrepared.Layers, OutResources, Diagnostics))
	{
		LastDiagnostics = MoveTemp(Diagnostics);
		return false;
	}
	OutHost.Reset();
	for (const FAniMantisInputDesc& Input : Definition->Inputs)
	{
		if (Input.Source != EAniMantisInputSource::Host)
		{
			continue;
		}
		float Value = Input.Default;
		if (Active.IsSet())
		{
			int32 OldHost = 0;
			for (const FAniMantisInputDesc& Old : Active->Definition->Inputs)
			{
				if (Old.Source != EAniMantisInputSource::Host)
				{
					continue;
				}
				if (Old.Id == Input.Id && HostValues.IsValidIndex(OldHost))
				{
					Value = HostValues[OldHost];
					break;
				}
				++OldHost;
			}
		}
		OutHost.Add(Value);
	}
	LastDiagnostics.Reset(32);
	return true;
}

void UAniMantisGraphComponent::CheckComponents(const FAniMantisDefinition& Definition, FAniMantisDiagnosticList& Diagnostics) const
{
	const AActor* Owner = GetOwner();
	auto Report = [&Definition, &Diagnostics](const FAniMantisNodeDesc& Node, EAniMantisDiagnosticCode Code, EAniMantisSeverity Severity, const FString& Message)
	{
		FAniMantisDiagnostic D;
		D.SourcePath = Definition.SourcePath;
		D.Line = Node.Line;
		D.NodeId = Node.Id;
		D.Code = Code;
		D.Severity = Severity;
		D.Message = Message;
		Diagnostics.Add(MoveTemp(D));
	};
	for (const FAniMantisNodeDesc& Node : Definition.Nodes)
	{
		const bool bCopy = Node.Kind == EAniMantisNodeKind::CopyPose;
		const bool bRetarget = Node.Kind == EAniMantisNodeKind::Retarget;
		if (!bCopy && !bRetarget)
		{
			continue;
		}
		const USkeletalMeshComponent* Source = nullptr;
		if (!Node.Name.IsNone())
		{
			Source = AniMantisPoseSource::FindNamed(Owner, Node.Name);
			if (!Source)
			{
				Report(Node, EAniMantisDiagnosticCode::ComponentNotFound, EAniMantisSeverity::Error,
					FString::Printf(TEXT("the owner has no skeletal mesh component '%s'"), *Node.Name.ToString()));
				continue;
			}
		}
		else if (bRetarget)
		{
			const USkeletalMeshComponent* Target = TargetMesh.IsValid() ? TargetMesh.Get() : FindDefaultMesh();
			Source = AniMantisPoseSource::FindParent(Target);
			if (!Source)
			{
				Report(Node, EAniMantisDiagnosticCode::ComponentNotFound, EAniMantisSeverity::Error,
					TEXT("retarget has no 'component' and the mesh has no skeletal mesh attach parent"));
				continue;
			}
		}
		// A hidden leader that only ticks when rendered never moves: the follower would copy a frozen pose.
		if (bRetarget && Source && (Source->bHiddenInGame || !Source->IsVisible())
			&& Source->VisibilityBasedAnimTickOption != EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones)
		{
			Report(Node, EAniMantisDiagnosticCode::SourceNotTicking, EAniMantisSeverity::Warning,
				FString::Printf(TEXT("source mesh '%s' is hidden; set its VisibilityBasedAnimTickOption to AlwaysTickPoseAndRefreshBones"),
					*Source->GetName()));
		}
	}
}

bool UAniMantisGraphComponent::PrepareLayers(const FAniMantisDefinition& Definition, const FString& Prefix, const bool bForce, USkeletalMeshComponent& Mesh,
	TArray<FString>& Stack, TMap<FName, FAniMantisPreparedGraphPtr>& OutLayers, TArray<TObjectPtr<UObject>>& OutResources, FAniMantisDiagnosticList& Diagnostics)
{
	bool bOk = true;
	for (const FAniMantisNodeDesc& Node : Definition.Nodes)
	{
		if (Node.Kind != EAniMantisNodeKind::Layer)
		{
			continue;
		}
		const FString LayerPath = Prefix.IsEmpty() ? Node.Id.ToString() : Prefix + TEXT(".") + Node.Id.ToString();
		FString LayerGraph;
		if (const FString* Override = LayerOverrides.Find(LayerPath))
		{
			LayerGraph = *Override;
		}
		else if (Definition.Resources.IsValidIndex(Node.ResourceIndex))
		{
			LayerGraph = Definition.Resources[Node.ResourceIndex].GraphPath;
		}
		if (LayerGraph.IsEmpty())
		{
			continue;
		}
		FAniMantisPreparedGraphPtr Graph;
		const bool bOverride = LayerOverrides.Contains(LayerPath);
		// A LinkLayer choice that no longer fits (the graph changed under it) falls back to the layer's default.
		FAniMantisDiagnosticList OverrideDiagnostics;
		if (PrepareLayerGraph(LayerGraph, Definition, LayerPath, bForce, Mesh, Stack, Graph, OutResources, bOverride ? OverrideDiagnostics : Diagnostics))
		{
			OutLayers.Add(Node.Id, Graph);
			continue;
		}
		if (bOverride)
		{
			for (const FAniMantisDiagnostic& Item : OverrideDiagnostics.Items)
			{
				UE_LOG(LogAniMantis, Warning, TEXT("%s (LinkLayer choice for '%s' dropped, the default graph is used)"), *Item.ToString(), *LayerPath);
			}
			// The default graph takes the layer: the override's resources go with the override, and so does the
			// layer class that linked it (it would still count as linked, and own a layer it did not choose).
			LayerOverrides.Remove(LayerPath);
			LayerResourceOverrides.Remove(LayerPath);
			if (const TWeakObjectPtr<UClass>* Owner = LayerClassOwners.Find(FName(*LayerPath)))
			{
				LinkedLayerClasses.Remove(*Owner);
				LayerClassOwners.Remove(FName(*LayerPath));
			}
			const FString Default = Definition.Resources.IsValidIndex(Node.ResourceIndex) ? Definition.Resources[Node.ResourceIndex].GraphPath : FString();
			if (Default.IsEmpty() || PrepareLayerGraph(Default, Definition, LayerPath, bForce, Mesh, Stack, Graph, OutResources, Diagnostics))
			{
				if (Graph)
				{
					OutLayers.Add(Node.Id, Graph);
				}
				continue;
			}
		}
		bOk = false;
	}
	return bOk;
}

void UAniMantisGraphComponent::CollectResources(const FAniMantisPreparedGraph& Graph, TArray<TObjectPtr<UObject>>& OutResources)
{
	for (UObject* Object : Graph.ResolvedResources)
	{
		if (Object)
		{
			OutResources.Add(Object);
		}
	}
	for (const TPair<FName, FAniMantisPreparedGraphPtr>& Layer : Graph.Layers)
	{
		if (Layer.Value)
		{
			CollectResources(*Layer.Value, OutResources);
		}
	}
}

bool UAniMantisGraphComponent::PrepareLayerGraph(const FString& LayerGraph, const FAniMantisDefinition& Host, const FString& LayerPath, const bool bForce,
	USkeletalMeshComponent& Mesh, TArray<FString>& Stack, FAniMantisPreparedGraphPtr& OutGraph, TArray<TObjectPtr<UObject>>& OutResources, FAniMantisDiagnosticList& Diagnostics)
{
	constexpr int32 MaxDepth = 8;
	// The compile entry points reset the list they fill: compile into a list of its own.
	FAniMantisDiagnosticList Compiled;
	FAniMantisDefinitionPtr Definition = UAniMantisGraphAsset::IsAssetPath(LayerGraph) ? UAniMantisGraphAsset::CompileCached(LayerGraph, Compiled, bForce)
		: AniMantisCompiler::CompileFileCached(LayerGraph, Compiled, bForce);
	for (const FAniMantisDiagnostic& Item : Compiled.Items)
	{
		Diagnostics.Add(Item);
	}
	if (!Definition || Compiled.HasErrors())
	{
		return false;
	}
	auto Fail = [&Diagnostics](const EAniMantisDiagnosticCode Code, const FString& Source, const int32 Line, const FString& Message)
	{
		FAniMantisDiagnostic D;
		D.SourcePath = Source;
		D.Line = Line;
		D.Code = Code;
		D.Message = Message;
		Diagnostics.Add(MoveTemp(D));
		return false;
	};
	if (Stack.Contains(Definition->SourcePath) || Stack.Num() >= MaxDepth)
	{
		return Fail(EAniMantisDiagnosticCode::LayerDepth, Definition->SourcePath, 0, FString::Printf(TEXT("layer '%s': %s"), *LayerPath,
			Stack.Contains(Definition->SourcePath) ? TEXT("the graph links itself through its layers") : TEXT("layer graphs nest more than 8 deep")));
	}
	TArray<int32> Map;
	int32 Missing = INDEX_NONE;
	if (!FAniMantisGraphInstance::MapLayerInputs(Host, *Definition, Map, Missing))
	{
		const FAniMantisInputDesc& Input = Definition->Inputs[Missing];
		return Fail(EAniMantisDiagnosticCode::LayerInputNotInHost, Definition->SourcePath, Input.Line, FString::Printf(
			TEXT("layer '%s': input '%s' is not a %s input of %s (a layer graph reads its host's inputs)"), *LayerPath, *Input.Id.ToString(),
			Input.bBool ? TEXT("bool") : Input.VectorComponent != INDEX_NONE ? TEXT("vector") : TEXT("float"), *Host.SourcePath));
	}
	USkeleton* Skeleton = MeshSkeleton(Mesh);
	if (!Skeleton)
	{
		return Fail(EAniMantisDiagnosticCode::MeshNotEligible, Definition->SourcePath, 0, FString::Printf(TEXT("layer '%s': %s has no skeletal mesh asset with a skeleton"), *LayerPath, *Mesh.GetName()));
	}
	TArray<UObject*> Objects;
	if (!AniMantisResolver::Resolve(*Definition, *Skeleton, Objects, Diagnostics)
		|| !ApplyResourceOverrides(*Definition, LayerPath, *Skeleton, Objects, Diagnostics))
	{
		return false;
	}
	// Resolve checked the graph's own assets; an override must meet its nodes too (an aim offset's additive
	// blend space, a distance-matched clip's curve).
	if (LayerResourceOverrides.Contains(LayerPath) && !AniMantisResolver::CheckResourceUse(*Definition, Objects, Diagnostics))
	{
		return false;
	}
	if (const UWorld* World = GetWorld(); World && World->IsGameWorld())
	{
		AniMantisResolver::WaitForPoseIndexes(Objects);
	}
	CheckComponents(*Definition, Diagnostics);
	if (Diagnostics.HasErrors())
	{
		return false;
	}
	TSharedRef<FAniMantisPreparedGraph, ESPMode::ThreadSafe> Graph = MakeShared<FAniMantisPreparedGraph, ESPMode::ThreadSafe>(FAniMantisPreparedGraph{Definition.ToSharedRef()});
	Graph->ResolvedResources = Objects;
	Graph->Skeleton = Skeleton;
	for (UObject* Object : Objects)
	{
		OutResources.Add(Object);
	}
	Stack.Push(Definition->SourcePath);
	const bool bOk = PrepareLayers(*Definition, LayerPath, bForce, Mesh, Stack, Graph->Layers, OutResources, Diagnostics);
	Stack.Pop();
	if (!bOk)
	{
		return false;
	}
	OutGraph = Graph;
	return true;
}

bool UAniMantisGraphComponent::LinkLayer(const FName LayerId, const FString& LayerGraph)
{
	return LinkLayerInternal(LayerId, &LayerGraph);
}

bool UAniMantisGraphComponent::LinkLayerWithResources(const FName LayerId, const FString& LayerGraph, const TMap<FName, UObject*>& Resources)
{
	return LinkLayerInternal(LayerId, &LayerGraph, &Resources);
}

bool UAniMantisGraphComponent::ApplyResourceOverrides(const FAniMantisDefinition& Definition, const FString& LayerPath, const USkeleton& Skeleton,
	TArray<UObject*>& Objects, FAniMantisDiagnosticList& Diagnostics) const
{
	const FAniMantisLayerResources* Overrides = LayerResourceOverrides.Find(LayerPath);
	if (!Overrides)
	{
		return true;
	}
	bool bOk = true;
	for (const TPair<FName, TObjectPtr<UObject>>& Override : Overrides->Resources)
	{
		const int32 Index = Definition.Resources.IndexOfByPredicate([&Override](const FAniMantisResourceDesc& R) { return R.Id == Override.Key; });
		const FAniMantisResourceDesc* Resource = Definition.Resources.IsValidIndex(Index) ? &Definition.Resources[Index] : nullptr;
		const UAnimationAsset* Asset = Cast<UAnimationAsset>(Override.Value.Get());
		const bool bKind = Resource && Asset && ((Resource->Kind == EAniMantisResourceKind::Sequence && Asset->IsA<UAnimSequence>())
			|| (Resource->Kind == EAniMantisResourceKind::BlendSpace && Asset->IsA<UBlendSpace>()));
		FString Problem;
		if (!Resource)
		{
			Problem = TEXT("the graph has no such resource");
		}
		else if (!bKind)
		{
			Problem = FString::Printf(TEXT("%s is not an animation sequence for a <sequence> or a blend space for a <blendspace>"), *GetNameSafe(Override.Value.Get()));
		}
		else if (!Asset->GetSkeleton() || !AniMantisResolver::Compatible(*Asset->GetSkeleton(), Skeleton))
		{
			Problem = FString::Printf(TEXT("%s's skeleton mismatches the mesh"), *Asset->GetName());
		}
		if (!Problem.IsEmpty())
		{
			FAniMantisDiagnostic D;
			D.SourcePath = Definition.SourcePath;
			D.Line = Resource ? Resource->Line : 0;
			D.Code = !Resource ? EAniMantisDiagnosticCode::ResourceNotFound : !bKind ? EAniMantisDiagnosticCode::ResourceWrongClass : EAniMantisDiagnosticCode::SkeletonMismatch;
			D.Message = FString::Printf(TEXT("layer '%s': resource override '%s': %s"), *LayerPath, *Override.Key.ToString(), *Problem);
			Diagnostics.Add(MoveTemp(D));
			bOk = false;
			continue;
		}
		Objects[Index] = Override.Value.Get();
	}
	return bOk;
}

bool UAniMantisGraphComponent::ResetLayer(const FName LayerId)
{
	return LinkLayerInternal(LayerId, nullptr);
}

bool UAniMantisGraphComponent::LinkLayerInternal(const FName LayerId, const FString* LayerGraph, const TMap<FName, UObject*>* LinkedResources)
{
	check(IsInGameThread());
	USkeletalMeshComponent* Mesh = TargetMesh.Get();
	if (!Active.IsSet() || !Mesh)
	{
		Report(EAniMantisDiagnosticCode::NotActive, TEXT("AniMantis is not active"));
		return false;
	}
	// Walk the linked graphs down to the one holding the layer node.
	TArray<FString> Segments;
	LayerId.ToString().ParseIntoArray(Segments, TEXT("."));
	TArray<FString> Stack;
	const FAniMantisPreparedGraph* Host = &Active.GetValue();
	for (int32 At = 0; At + 1 < Segments.Num() && Host; ++At)
	{
		Stack.Add(Host->Definition->SourcePath);
		const FAniMantisPreparedGraphPtr* Inner = Host->Layers.Find(FName(*Segments[At]));
		Host = Inner ? Inner->Get() : nullptr;
	}
	const int32 NodeIndex = Host && Segments.Num() > 0 ? Host->Definition->FindNode(FName(*Segments.Last())) : INDEX_NONE;
	if (NodeIndex == INDEX_NONE || Host->Definition->Nodes[NodeIndex].Kind != EAniMantisNodeKind::Layer)
	{
		Report(EAniMantisDiagnosticCode::LayerNotFound, FString::Printf(TEXT("AniMantis: '%s' is not a layer of the active graph"), *LayerId.ToString()));
		return false;
	}
	Stack.Add(Host->Definition->SourcePath);
	const FAniMantisNodeDesc& Node = Host->Definition->Nodes[NodeIndex];
	const FString LayerPath = FString::Join(Segments, TEXT("."));
	const FString Path = LayerGraph ? *LayerGraph
		: Host->Definition->Resources.IsValidIndex(Node.ResourceIndex) ? Host->Definition->Resources[Node.ResourceIndex].GraphPath : FString();

	// Choices for layers inside the graph linked here belonged to the old graph: the new one starts from its defaults
	// (put back if the link fails).
	const TMap<FString, FString> KeptOverrides = LayerOverrides;
	const TMap<FString, FAniMantisLayerResources> KeptResources = LayerResourceOverrides;
	const FString Inner = LayerPath + TEXT(".");
	for (auto It = LayerOverrides.CreateIterator(); It; ++It)
	{
		if (It.Key().StartsWith(Inner))
		{
			It.RemoveCurrent();
		}
	}
	for (auto It = LayerResourceOverrides.CreateIterator(); It; ++It)
	{
		if (It.Key().StartsWith(Inner))
		{
			It.RemoveCurrent();
		}
	}
	// This link's resources (none for LinkLayer / ResetLayer): PrepareLayerGraph applies them by layer path.
	if (LinkedResources && LinkedResources->Num() > 0)
	{
		FAniMantisLayerResources& Entry = LayerResourceOverrides.FindOrAdd(LayerPath);
		Entry.Resources.Reset();
		for (const TPair<FName, UObject*>& Pair : *LinkedResources)
		{
			Entry.Resources.Add(Pair.Key, Pair.Value);
		}
	}
	else
	{
		LayerResourceOverrides.Remove(LayerPath);
	}
	FAniMantisDiagnosticList Diagnostics;
	FAniMantisPreparedGraphPtr Graph;
	TArray<TObjectPtr<UObject>> Resources;
	if (!Path.IsEmpty() && !PrepareLayerGraph(Path, *Host->Definition, LayerPath, false, *Mesh, Stack, Graph, Resources, Diagnostics))
	{
		LayerOverrides = KeptOverrides;
		LayerResourceOverrides = KeptResources;
		LastDiagnostics = MoveTemp(Diagnostics);
		for (const FAniMantisDiagnostic& Diagnostic : LastDiagnostics.Items)
		{
			UE_LOG(LogAniMantis, Warning, TEXT("%s"), *Diagnostic.ToString());
		}
		return false;
	}
	if (LayerGraph)
	{
		LayerOverrides.Add(LayerPath, *LayerGraph);
	}
	else
	{
		LayerOverrides.Remove(LayerPath);
	}
	// Whatever linked it now, no layer class owns it any more (LinkLayerClass sets itself again after this).
	LayerClassOwners.Remove(LayerId);

	// The active prepared graph links it too (a re-initialization of the anim instance builds from it): copy the
	// shared graphs on the way down, then swap the layer's entry.
	TFunction<void(FAniMantisPreparedGraph&, int32)> Rewire = [&](FAniMantisPreparedGraph& Graphs, const int32 At)
	{
		const FName Id(*Segments[At]);
		if (At + 1 == Segments.Num())
		{
			if (Graph)
			{
				Graphs.Layers.Add(Id, Graph);
			}
			else
			{
				Graphs.Layers.Remove(Id);
			}
			return;
		}
		FAniMantisPreparedGraphPtr& Inner = Graphs.Layers.FindChecked(Id);
		TSharedRef<FAniMantisPreparedGraph, ESPMode::ThreadSafe> Copy = MakeShared<FAniMantisPreparedGraph, ESPMode::ThreadSafe>(*Inner);
		Rewire(*Copy, At + 1);
		Inner = Copy;
	};
	Rewire(Active.GetValue(), 0);
	if (Graph)
	{
		AniMantisGraphComponentPrivate::TickAfterPoseSources(*Mesh, *Graph);
	}
	// Keep exactly what the linked graphs use loaded (a swapped-out graph's players keep theirs through GC while it is
	// retired).
	ActiveResources.Reset();
	CollectResources(Active.GetValue(), ActiveResources);
	if (UAniMantisAnimInstance* Instance = Cast<UAniMantisAnimInstance>(Mesh->GetAnimInstance()))
	{
		Instance->QueueLayer(FName(*LayerPath), Graph);
	}
	LastDiagnostics.Reset(32);
	UE_LOG(LogAniMantis, Log, TEXT("%s: layer %s -> %s"), *GetNameSafe(GetOwner()), *LayerPath, Graph ? *Graph->Definition->SourcePath : TEXT("none"));
	return true;
}

FString UAniMantisGraphComponent::GetLinkedLayer(const FName LayerId) const
{
	if (!Active.IsSet())
	{
		return FString();
	}
	TArray<FString> Segments;
	LayerId.ToString().ParseIntoArray(Segments, TEXT("."));
	const FAniMantisPreparedGraph* Graph = &Active.GetValue();
	for (const FString& Segment : Segments)
	{
		const FAniMantisPreparedGraphPtr* Inner = Graph ? Graph->Layers.Find(FName(*Segment)) : nullptr;
		Graph = Inner ? Inner->Get() : nullptr;
	}
	return Graph && Segments.Num() > 0 ? Graph->Definition->SourcePath : FString();
}

bool UAniMantisGraphComponent::PlayBlendStack(const FName NodeId, UAnimationAsset* Asset, const float StartTime, const bool bLoop, const float BlendTime,
	UBlendProfile* BlendProfile, const bool bMirror, const bool bForce)
{
	const USkeletalMeshComponent* Mesh = TargetMesh.Get();
	UAniMantisAnimInstance* Instance = Mesh && IsDrivingMesh() ? Cast<UAniMantisAnimInstance>(Mesh->GetAnimInstance()) : nullptr;
	// "Node", or "Layer.Node" in the graph linked into a layer.
	const FAniMantisDefinition* Definition = Active.IsSet() ? &Active->Definition.Get() : nullptr;
	FString LayerPath;
	FString Node;
	if (Definition && NodeId.ToString().Split(TEXT("."), &LayerPath, &Node, ESearchCase::CaseSensitive, ESearchDir::FromEnd))
	{
		const FAniMantisPreparedGraph* Graph = &Active.GetValue();
		TArray<FString> Segments;
		LayerPath.ParseIntoArray(Segments, TEXT("."));
		for (const FString& Segment : Segments)
		{
			const FAniMantisPreparedGraphPtr* Inner = Graph ? Graph->Layers.Find(FName(*Segment)) : nullptr;
			Graph = Inner ? Inner->Get() : nullptr;
		}
		Definition = Graph ? &Graph->Definition.Get() : nullptr;
	}
	else
	{
		Node = NodeId.ToString();
	}
	const int32 Index = Definition ? Definition->FindNode(FName(*Node)) : INDEX_NONE;
	if (!Instance || !Asset || Index == INDEX_NONE || Definition->Nodes[Index].Kind != EAniMantisNodeKind::BlendStack)
	{
		return false;
	}
	FAniMantisBlendStackRequest Request;
	Request.Asset = Asset;
	Request.StartTime = StartTime;
	Request.bLoop = bLoop;
	Request.bMirror = bMirror;
	Request.BlendTime = BlendTime;
	Request.Profile = BlendProfile;
	Request.bForce = bForce;
	Instance->QueueBlendStack(NodeId, Request);
	return true;
}

bool UAniMantisGraphComponent::GetBlendStackState(const FName NodeId, FAniMantisRuntimeBlendStack& Out) const
{
	const FAniMantisRuntimeSnapshot* Snapshot = GetPublishedSnapshot();
	const FAniMantisRuntimeBlendStack* Found = Snapshot ? Snapshot->BlendStacks.FindByPredicate([NodeId](const FAniMantisRuntimeBlendStack& Each) { return Each.NodeId == NodeId; }) : nullptr;
	if (Found)
	{
		Out = *Found;
	}
	return Found != nullptr;
}

UClass* UAniMantisGraphComponent::GetInstanceClass() const
{
	return InstanceClass ? InstanceClass.Get() : UAniMantisAnimInstance::StaticClass();
}

bool UAniMantisGraphComponent::IsAniMantisClass(const UClass* Class)
{
	return Class && Class->IsChildOf(UAniMantisAnimInstance::StaticClass());
}

bool UAniMantisGraphComponent::VerifyLive(USkeletalMeshComponent& Mesh) const
{
	return Mesh.GetAnimClass() == GetInstanceClass() && Mesh.GetAnimInstance()
		&& Mesh.GetAnimInstance()->GetClass() == GetInstanceClass()
		&& static_cast<UAniMantisAnimInstance*>(Mesh.GetAnimInstance())->HasCompleteGraph();
}

bool UAniMantisGraphComponent::VerifyAfterInit(USkeletalMeshComponent& Mesh)
{
	const bool bLive = VerifyLive(Mesh);
	if (AutomationVerifyFailures > 0)
	{
		--AutomationVerifyFailures;
		return false;
	}
	return bLive;
}


bool UAniMantisGraphComponent::UseGraph(const FString& ProjectRelativePath)
{
	USkeletalMeshComponent* Mesh = Active.IsSet() ? TargetMesh.Get() : FindDefaultMesh();
	if (!Mesh)
	{
		Report(EAniMantisDiagnosticCode::MeshNotEligible, TEXT("AniMantis found no skeletal mesh to drive"));
		return false;
	}
	return UseGraphFile(*Mesh, ProjectRelativePath);
}

bool UAniMantisGraphComponent::UseGraphFile(USkeletalMeshComponent& Mesh, const FString& Path)
{
	// LinkLayer choices (graphs and their resources) belong to the graph they were made on; another graph starts from its
	// own defaults. They go only once the new graph is in: a switch that fails keeps the running graph and its choices,
	// which a later Reload would otherwise have dropped.
	if (!Active.IsSet() || Path == ActivePath)
	{
		return UseGraphFileInternal(Mesh, Path, false);
	}
	TMap<FString, FString> KeptOverrides = MoveTemp(LayerOverrides);
	TMap<FString, FAniMantisLayerResources> KeptResources = MoveTemp(LayerResourceOverrides);
	LayerOverrides.Reset();
	LayerResourceOverrides.Reset();
	if (UseGraphFileInternal(Mesh, Path, false))
	{
		// The new graph links none of the old choices, so no layer class is linked or owns a layer any more.
		LinkedLayerClasses.Reset();
		LayerClassOwners.Reset();
		return true;
	}
	LayerOverrides = MoveTemp(KeptOverrides);
	LayerResourceOverrides = MoveTemp(KeptResources);
	return false;
}

TArray<uint8> UAniMantisGraphComponent::RemapHostPulses(const FAniMantisDefinition& From, const FAniMantisDefinition& To, const TArray<uint8>& Pulses)
{
	TArray<FName> FromIds;
	for (const FAniMantisInputDesc& Input : From.Inputs)
	{
		if (Input.Source == EAniMantisInputSource::Host)
		{
			FromIds.Add(Input.Id);
		}
	}
	TArray<uint8> Out;
	for (const FAniMantisInputDesc& Input : To.Inputs)
	{
		if (Input.Source == EAniMantisInputSource::Host)
		{
			const int32 Old = FromIds.IndexOfByKey(Input.Id);
			Out.Add(Pulses.IsValidIndex(Old) ? Pulses[Old] : 0);
		}
	}
	return Out;
}

bool UAniMantisGraphComponent::UseGraphFileInternal(USkeletalMeshComponent& Mesh, const FString& Path, const bool bForce)
{
	check(IsInGameThread());
	if (bReadingInputs)
	{
		Report(EAniMantisDiagnosticCode::ActivationRefused, TEXT("AniMantis: UseGraph / Reload from an owner.* input function (the anim update is reading inputs) is refused"));
		return false;
	}
	// Gameplay gave the mesh another anim class (a weapon ABP): that instance is not ours to re-initialize. Let the
	// mesh go without touching it; UseGraph then takes it again as a first activation (its class is the one restored).
	if (Active.IsSet() && !OwnsMeshClass())
	{
		ForgetMesh();
	}
	if (Active.IsSet() && TargetMesh.Get() != &Mesh)
	{
		Report(EAniMantisDiagnosticCode::ComponentConflict, TEXT("AniMantis component already targets another mesh"));
		return false;
	}
	if (!Active.IsSet() && !IsEligible(Mesh))
	{
		Report(EAniMantisDiagnosticCode::MeshNotEligible, TEXT("mesh is not eligible for AniMantis"));
		return false;
	}
	TInlineComponentArray<UAniMantisGraphComponent*> Components(GetOwner());
	for (UAniMantisGraphComponent* Other : Components)
	{
		if (Other != this && Other->GetTargetMesh() == &Mesh && (Other->Active.IsSet() || Other->Pending.IsSet()))
		{
			Report(EAniMantisDiagnosticCode::ComponentConflict, TEXT("another AniMantis component owns mesh"));
			return false;
		}
	}
	FAniMantisPreparedGraph Candidate{MakeShared<FAniMantisDefinition, ESPMode::ThreadSafe>()};
	TArray<TObjectPtr<UObject>> Resources;
	TArray<float> Hosts;
	TArray<FAniMantisMemberReader> Readers;
	if (!Prepare(Path, bForce, Mesh, Candidate, Resources, Hosts, Readers))
	{
		for (const FAniMantisDiagnostic& Diagnostic : LastDiagnostics.Items)
		{
			UE_LOG(LogAniMantis, Warning, TEXT("%s"), *Diagnostic.ToString());
		}
		return false;
	}
	Candidate.Revision = Active.IsSet() ? Active->Revision + 1 : 1;
	auto HostIndicesOf = [](const FAniMantisDefinition& Definition)
	{
		TArray<int32> Indices;
		for (int32 Index = 0; Index < Definition.Inputs.Num(); ++Index)
		{
			if (Definition.Inputs[Index].Source == EAniMantisInputSource::Host)
			{
				Indices.Add(Index);
			}
		}
		return Indices;
	};
	if (!Active.IsSet())
	{
		// A mesh still on the AniMantis class (a component that let it go without restoring) is no prior class to
		// restore, and setting the same class again would not re-initialize it.
		const bool bAlreadyAniMantis = Mesh.GetAnimClass() == GetInstanceClass();
		PriorClass = bAlreadyAniMantis ? nullptr : Mesh.GetAnimClass();
		PriorMode = static_cast<uint8>(Mesh.GetAnimationMode());
		// The replaced AnimBlueprint's root motion mode (the live instance's, else its class default).
		bHasPriorRootMotion = false;
		if (const UAnimInstance* Prior = Mesh.GetAnimInstance(); Prior && PriorClass && Prior->GetClass() == PriorClass)
		{
			PriorRootMotionMode = static_cast<uint8>(Prior->RootMotionMode.GetValue());
			bHasPriorRootMotion = true;
		}
		else if (PriorClass)
		{
			PriorRootMotionMode = static_cast<uint8>(PriorClass->GetDefaultObject<UAnimInstance>()->RootMotionMode.GetValue());
			bHasPriorRootMotion = true;
		}
		// Layer classes gameplay linked into the AnimBlueprint being replaced,
		// re-linked as layer graphs once the graph runs.
		TArray<TSubclassOf<UAnimInstance>> PriorLayerClasses;
		if (PriorClass)
		{
			for (const UAnimInstance* Linked : static_cast<const USkeletalMeshComponent&>(Mesh).GetLinkedAnimInstances())
			{
				if (Linked)
				{
					PriorLayerClasses.AddUnique(Linked->GetClass());
				}
			}
		}
		TargetMesh = &Mesh;
		HostInputIndices = HostIndicesOf(Candidate.Definition.Get());
		Pending = MoveTemp(Candidate);
		PendingResources = MoveTemp(Resources);
		HostValues = MoveTemp(Hosts);
		MemberReaders = MoveTemp(Readers);
		Mesh.SetAnimInstanceClass(GetInstanceClass());
		if (bAlreadyAniMantis)
		{
			Mesh.InitializeAnimScriptInstance(true);
		}
		if (VerifyLive(Mesh))
		{
			Active = MoveTemp(Pending);
			Pending.Reset(); // a moved-from TOptional stays set: GetPreparedGraphForInit would return its empty value
			ActiveResources = MoveTemp(PendingResources);
			SourcePath = Active->Definition->SourcePath;
			ActivePath = Path;
			AniMantisGraphComponentPrivate::TickAfterPoseSources(Mesh, Active.GetValue());
			for (const TSubclassOf<UAnimInstance>& LayerClass : PriorLayerClasses)
			{
				LinkLayerClass(LayerClass);
			}
			return true;
		}
		Release(true);
		Report(EAniMantisDiagnosticCode::ActivationRefused, TEXT("AniMantis activation refused"));
		return false;
	}
	// The running instance swaps graphs at its next update (no re-initialization: montages play on). Built here
	// so a graph that cannot run on this mesh fails now, with the old one still running.
	if (UAniMantisAnimInstance* Current = Cast<UAniMantisAnimInstance>(Mesh.GetAnimInstance());
		Current && Current->HasCompleteGraph() && Current->GetGraphComponent() == this && AutomationVerifyFailures == 0)
	{
		TSharedRef<FAniMantisPendingGraph> Next = MakeShared<FAniMantisPendingGraph>();
		Next->Graph = MakeUnique<FAniMantisGraphInstance>();
		Next->Revision = Candidate.Revision;
		Next->BlendTime = FMath::Clamp(GraphSwapBlendTime, 0.f, 2.f);
		if (!Next->Graph->Build(Candidate, &Mesh))
		{
			Report(EAniMantisDiagnosticCode::ReloadFailed, FString::Printf(TEXT("AniMantis reload failed: %s does not build on %s"), *Candidate.Definition->SourcePath, *Mesh.GetName()));
			return false;
		}
		Current->QueueGraph(Next);
		HostInputIndices = HostIndicesOf(Candidate.Definition.Get());
		HostValues = MoveTemp(Hosts);
		// Pulses are by host slot of the old graph; the new graph's slots may be ordered otherwise: by input id.
		HostPulses = RemapHostPulses(*Active->Definition, *Candidate.Definition, HostPulses);
		MemberReaders = MoveTemp(Readers);
		Active = MoveTemp(Candidate);
		// The swapped-out graph's stock nodes keep their own resources referenced until it is freed (GC through the instance).
		ActiveResources = MoveTemp(Resources);
		RetiredResources.Reset();
		SourcePath = Active->Definition->SourcePath;
		ActivePath = Path;
		UE_LOG(LogAniMantis, Log, TEXT("AniMantis reload: graph swapped in the running instance, playback carried over by node id"));
		return true;
	}
	// The instance runs no graph of ours (re-initialized meanwhile): initialize it again. Playback carries over by node id.
	if (UAniMantisAnimInstance* Current = Cast<UAniMantisAnimInstance>(Mesh.GetAnimInstance()))
	{
		TSharedRef<FAniMantisCarryOver, ESPMode::ThreadSafe> Carry = MakeShared<FAniMantisCarryOver, ESPMode::ThreadSafe>();
		Current->CaptureCarryOver(*Carry);
		Candidate.CarryOver = Carry;
	}
	RetiredResources = MoveTemp(ActiveResources);
	TArray<int32> OldHostIndices = HostInputIndices;
	TArray<FAniMantisMemberReader> OldReaders = MemberReaders;
	HostInputIndices = HostIndicesOf(Candidate.Definition.Get());
	Pending = MoveTemp(Candidate);
	PendingResources = MoveTemp(Resources);
	TArray<float> OldHosts = MoveTemp(HostValues);
	HostValues = MoveTemp(Hosts);
	TArray<uint8> OldPulses = HostPulses;
	HostPulses = RemapHostPulses(*Active->Definition, *Pending->Definition, HostPulses);
	MemberReaders = MoveTemp(Readers);
	Mesh.InitializeAnimScriptInstance(true);
	if (VerifyAfterInit(Mesh))
	{
		Active = MoveTemp(Pending);
		Pending.Reset(); // a moved-from TOptional stays set: GetPreparedGraphForInit would return its empty value
		// The new graph instance holds the carry-over until its first update; a later re-initialization (mesh swap,
		// animation mode change) must start fresh, not jump back to the reload's states.
		Active->CarryOver.Reset();
		ActiveResources = MoveTemp(PendingResources);
		RetiredResources.Reset();
		SourcePath = Active->Definition->SourcePath;
		ActivePath = Path;
		UE_LOG(LogAniMantis, Log, TEXT("AniMantis reload: playback carried over by node id"));
		return true;
	}
	Pending.Reset();
	PendingResources.Reset();
	ActiveResources = MoveTemp(RetiredResources);
	HostValues = MoveTemp(OldHosts);
	HostPulses = MoveTemp(OldPulses);
	HostInputIndices = MoveTemp(OldHostIndices);
	MemberReaders = MoveTemp(OldReaders);
	Mesh.InitializeAnimScriptInstance(true);
	if (VerifyAfterInit(Mesh))
	{
		Report(EAniMantisDiagnosticCode::ReloadFailed, TEXT("AniMantis reload failed"));
		return false;
	}
	Release(true);
	Report(EAniMantisDiagnosticCode::ReloadRecoveryFailed, TEXT("AniMantis reload recovery failed"));
	return false;
}

bool UAniMantisGraphComponent::Reload(const bool bForceRecompile)
{
	check(IsInGameThread());
	if (bReadingInputs)
	{
		Report(EAniMantisDiagnosticCode::ActivationRefused, TEXT("AniMantis: Reload from an owner.* input function is refused"));
		return false;
	}
	if (Active.IsSet() && !OwnsMeshClass())
	{
		// A reload never takes a mesh back from the class gameplay gave it.
		ForgetMesh();
	}
	if (!Active.IsSet() || !TargetMesh.IsValid())
	{
		Report(EAniMantisDiagnosticCode::NotActive, TEXT("AniMantis is not active"));
		return false;
	}
	return UseGraphFileInternal(*TargetMesh, ActivePath.IsEmpty() ? SourcePath : ActivePath, bForceRecompile);
}

bool UAniMantisGraphComponent::DeactivateGraph()
{
	check(IsInGameThread());
	if (bReadingInputs)
	{
		Report(EAniMantisDiagnosticCode::ActivationRefused, TEXT("AniMantis: DeactivateGraph from an owner.* input function is refused"));
		return false;
	}
	if (!Active.IsSet())
	{
		return true;
	}
	Release(true);
	return !Active.IsSet();
}

void UAniMantisGraphComponent::Release(const bool bRestore)
{
	UE_LOG(LogAniMantis, Verbose, TEXT("Release %s restore=%d active=%d"), *GetPathName(), bRestore, Active.IsSet());
	USkeletalMeshComponent* Mesh = TargetMesh.Get();
	if (bRestore && Mesh && IsAniMantisClass(Mesh->GetAnimClass()))
	{
		// Pending must be gone before the class swap re-initializes the instance, or the proxy would find it again.
		const TOptional<FAniMantisPreparedGraph> KeepActive = Active;
		Active.Reset();
		Pending.Reset();
		Mesh->SetAnimInstanceClass(PriorClass);
		if (PriorMode != static_cast<uint8>(EAnimationMode::AnimationBlueprint))
		{
			Mesh->SetAnimationMode(static_cast<EAnimationMode::Type>(PriorMode));
		}
		if (IsAniMantisClass(Mesh->GetAnimClass()))
		{
			Active = KeepActive;
			Report(EAniMantisDiagnosticCode::ActivationRefused, TEXT("AniMantis class restoration refused"));
			return;
		}
	}
	Active.Reset();
	Pending.Reset();
	ActiveResources.Reset();
	PendingResources.Reset();
	RetiredResources.Reset();
	HostValues.Reset();
	HostPulses.Reset();
	HostInputIndices.Reset();
	MemberReaders.Reset();
	LayerOverrides.Reset();
	LayerResourceOverrides.Reset();
	LinkedLayerClasses.Reset();
	LayerClassOwners.Reset();
	SourcePath.Reset();
	ActivePath.Reset();
	TargetMesh.Reset();
	PriorClass = nullptr;
	bHasPriorRootMotion = false;
}

void UAniMantisGraphComponent::ApplyPriorRootMotionMode(UAnimInstance& Instance) const
{
	if (bHasPriorRootMotion)
	{
		Instance.RootMotionMode = static_cast<ERootMotionMode::Type>(PriorRootMotionMode);
	}
}

USkeleton* UAniMantisGraphComponent::MeshSkeleton(const USkeletalMeshComponent& Mesh)
{
	USkeletalMesh* Asset = Mesh.GetSkeletalMeshAsset();
	return Asset ? Asset->GetSkeleton() : nullptr;
}

bool UAniMantisGraphComponent::SetFloatInput(const FName Id, const float Value)
{
	check(IsInGameThread());
	if (!Active.IsSet() || !FMath::IsFinite(Value))
	{
		RejectHostInput();
		return false;
	}
	const int32 Handle = FindHostInput(Id);
	if (Handle == INDEX_NONE)
	{
		RejectHostInput();
		return false;
	}
	return SetInputByHandle(Handle, Value);
}

int32 UAniMantisGraphComponent::FindHostInput(const FName Id) const
{
	if (!Active.IsSet())
	{
		return INDEX_NONE;
	}
	const TArray<FAniMantisInputDesc>& Inputs = Active->Definition->Inputs;
	for (int32 Handle = 0; Handle < HostInputIndices.Num(); ++Handle)
	{
		if (Inputs[HostInputIndices[Handle]].Id == Id)
		{
			return Handle;
		}
	}
	return INDEX_NONE;
}

int32 UAniMantisGraphComponent::FindHostVector(const FName Id) const
{
	if (!Active.IsSet())
	{
		return INDEX_NONE;
	}
	for (const FAniMantisVectorDesc& Vector : Active->Definition->Vectors)
	{
		if (Vector.Id == Id)
		{
			// The three components are consecutive inputs, so consecutive host slots.
			const int32 Handle = HostInputIndices.IndexOfByKey(Vector.FirstInput);
			return Handle != INDEX_NONE && HostInputIndices.IsValidIndex(Handle + 2) && HostInputIndices[Handle + 2] == Vector.FirstInput + 2 ? Handle : INDEX_NONE;
		}
	}
	return INDEX_NONE;
}

bool UAniMantisGraphComponent::SetVectorByHandle(const int32 Handle, const FVector Value)
{
	if (Handle == INDEX_NONE || !HostValues.IsValidIndex(Handle + 2) || Value.ContainsNaN())
	{
		RejectHostInput();
		return false;
	}
	return SetInputByHandle(Handle, static_cast<float>(Value.X)) && SetInputByHandle(Handle + 1, static_cast<float>(Value.Y))
		&& SetInputByHandle(Handle + 2, static_cast<float>(Value.Z));
}

bool UAniMantisGraphComponent::SetInputByHandle(const int32 Handle, const float Value)
{
	if (!HostValues.IsValidIndex(Handle) || !FMath::IsFinite(Value))
	{
		return false;
	}
	HostValues[Handle] = Value;
	// Edge inputs see a value that came and went before the next update (bit 1: set true, bit 2: set false).
	if (HostPulses.Num() != HostValues.Num())
	{
		HostPulses.SetNumZeroed(HostValues.Num());
	}
	HostPulses[Handle] |= Value > 0.5f ? 1 : 2;
	return true;
}

void UAniMantisGraphComponent::BuildInputSnapshot(const FAniMantisDefinition& Definition, const UAnimInstance* AnimInstance, const float DeltaSeconds,
	FAniMantisInputHistory& History, TArray<float>& OutValues) const
{
	// An owner.* function that calls back into this component (UseGraph, Reload) is refused while this runs.
	TGuardValue<bool> Reading(bReadingInputs, true);
	AActor* Owner = GetOwner();
	FAniMantisPawnSample Pawn;
	AniMantisInputs::SamplePawn(Owner, AnimInstance, DeltaSeconds, History, Pawn, Definition.SourceMask);
	// The proxy may run a definition other than Active for one update during a reload; readers then do not line up.
	const bool bReadersMatch = Active.IsSet() && &Active->Definition.Get() == &Definition && MemberReaders.Num() == Definition.Inputs.Num();
	const bool bHostMatch = Active.IsSet() && &Active->Definition.Get() == &Definition;
	AniMantisInputs::BuildSnapshot(Definition, Pawn, bHostMatch ? TConstArrayView<float>(HostValues) : TConstArrayView<float>(),
		bReadersMatch ? TConstArrayView<FAniMantisMemberReader>(MemberReaders) : TConstArrayView<FAniMantisMemberReader>(), Owner, OutValues, &History,
		bHostMatch ? TConstArrayView<uint8>(HostPulses) : TConstArrayView<uint8>());
	if (bHostMatch)
	{
		HostPulses.Init(0, HostValues.Num());
	}
}

bool UAniMantisGraphComponent::IsGraphActive() const
{
	return Active.IsSet();
}

bool UAniMantisGraphComponent::OwnsMeshClass() const
{
	USkeletalMeshComponent* Mesh = TargetMesh.Get();
	return Active.IsSet() && Mesh && IsAniMantisClass(Mesh->GetAnimClass());
}

bool UAniMantisGraphComponent::IsDrivingMesh() const
{
	const USkeletalMeshComponent* Mesh = TargetMesh.Get();
	const UAniMantisAnimInstance* Instance = OwnsMeshClass() ? Cast<UAniMantisAnimInstance>(Mesh->GetAnimInstance()) : nullptr;
	return Instance && Instance->HasCompleteGraph();
}

bool UAniMantisGraphComponent::HasStalledGraph() const
{
	return OwnsMeshClass() && !IsDrivingMesh();
}

void UAniMantisGraphComponent::ForgetMesh()
{
	UE_LOG(LogAniMantis, Log, TEXT("%s: %s got another anim class; AniMantis lets it go"), *GetNameSafe(GetOwner()), *GetNameSafe(TargetMesh.Get()));
	Release(false);
}

int32 UAniMantisGraphComponent::GetRevision() const
{
	return Active.IsSet() ? Active->Revision : 0;
}

FName UAniMantisGraphComponent::GetCurrentState(const FName MachineId) const
{
	if (const FAniMantisRuntimeSnapshot* Snapshot = GetPublishedSnapshot())
	{
		for (const FAniMantisRuntimeMachine& Machine : Snapshot->Machines)
		{
			if (Machine.NodeId == MachineId)
			{
				return Machine.State;
			}
		}
	}
	return NAME_None;
}

void UAniMantisGraphComponent::RecordTrace(const FAniMantisRuntimeSnapshot& Snapshot)
{
	RewindTrace.UpdateSerial = static_cast<int64>(Snapshot.UpdateSerial);
	RewindTrace.Machines.SetNum(Snapshot.Machines.Num());
	for (int32 Index = 0; Index < Snapshot.Machines.Num(); ++Index)
	{
		const FAniMantisRuntimeMachine& From = Snapshot.Machines[Index];
		FAniMantisTraceMachine& To = RewindTrace.Machines[Index];
		To.Machine = From.NodeId;
		To.State = From.State;
		To.StateTime = From.StateTime;
		To.StateWeight = From.StateWeight;
		To.Transitions = From.TransitionCount;
	}
	RewindTrace.Matches.SetNum(Snapshot.Matches.Num());
	for (int32 Index = 0; Index < Snapshot.Matches.Num(); ++Index)
	{
		const FAniMantisRuntimeMatch& From = Snapshot.Matches[Index];
		FAniMantisTraceMatch& To = RewindTrace.Matches[Index];
		To.Node = From.NodeId;
		To.Database = From.DatabaseName;
		To.Clip = From.Asset;
		To.Time = From.Time;
		To.Cost = From.Cost;
		To.bContinuing = From.bContinuing;
		To.PlayRate = From.PlayRate;
	}
	RewindTrace.Inputs.Reset();
	for (const FAniMantisRuntimeInput& Input : Snapshot.Inputs)
	{
		RewindTrace.Inputs.Add(Input.Id, Input.Value);
	}
	RewindTrace.NodeWeights.Reset();
	for (const FAniMantisRuntimeNode& Node : Snapshot.Nodes)
	{
		RewindTrace.NodeWeights.Add(Node.Id, Node.Weight);
	}
}

FName UAniMantisGraphComponent::GetMatchedAsset(const FName NodeId) const
{
	if (const FAniMantisRuntimeSnapshot* Snapshot = GetPublishedSnapshot())
	{
		for (const FAniMantisRuntimeMatch& Match : Snapshot->Matches)
		{
			if (Match.NodeId == NodeId)
			{
				return Match.Asset;
			}
		}
	}
	return NAME_None;
}

float UAniMantisGraphComponent::GetOffsetRootYaw(const FName NodeId) const
{
	if (const FAniMantisRuntimeSnapshot* Snapshot = GetPublishedSnapshot())
	{
		for (const FAniMantisRuntimeMatch& Match : Snapshot->Matches)
		{
			if (Match.NodeId == NodeId)
			{
				return Match.OffsetRootYaw;
			}
		}
	}
	return 0.f;
}

const FAniMantisRuntimeSnapshot* UAniMantisGraphComponent::GetPublishedSnapshot() const
{
	const USkeletalMeshComponent* Mesh = TargetMesh.Get();
	const UAniMantisAnimInstance* Instance = Mesh ? Cast<UAniMantisAnimInstance>(Mesh->GetAnimInstance()) : nullptr;
	return Instance ? &Instance->GetPublishedSnapshot() : nullptr;
}

const FAniMantisPreparedGraph* UAniMantisGraphComponent::GetPreparedGraphForInit() const
{
	return Pending.IsSet() ? &Pending.GetValue() : Active.IsSet() ? &Active.GetValue() : nullptr;
}

void UAniMantisGraphComponent::BeginPlay()
{
	Super::BeginPlay();
	if (bActivateOnBeginPlay && !GraphPath.IsEmpty() && !Active.IsSet())
	{
		if (USkeletalMeshComponent* Mesh = FindDefaultMesh())
		{
			UseGraphFile(*Mesh, GraphPath);
		}
		else
		{
			Report(EAniMantisDiagnosticCode::MeshNotEligible, TEXT("AniMantis found no skeletal mesh to drive"));
		}
	}
}

void UAniMantisGraphComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	UE_LOG(LogAniMantis, Verbose, TEXT("EndPlay %s reason=%d"), *GetPathName(), static_cast<int32>(Reason));
	// The component alone going away (DestroyComponent) hands the mesh back; a whole actor or world ending does not.
	const AActor* Owner = GetOwner();
	Release(Reason == EEndPlayReason::Destroyed && Owner && !Owner->IsActorBeingDestroyed());
	Super::EndPlay(Reason);
}

void UAniMantisGraphComponent::BeginDestroy()
{
	UE_LOG(LogAniMantis, Verbose, TEXT("BeginDestroy %s"), *GetPathName());
	Release(false);
	Super::BeginDestroy();
}
