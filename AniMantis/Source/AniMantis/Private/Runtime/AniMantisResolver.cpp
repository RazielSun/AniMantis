// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Runtime/AniMantisResolver.h"

#include "AniMantisLog.h"
#include "HAL/PlatformTime.h"

#include "Animation/AnimSequence.h"
#include "Animation/BlendProfile.h"
#include "Animation/BlendSpace.h"
#include "Animation/Skeleton.h"
#include "ControlRig.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "Retargeter/IKRetargeter.h"
#include "Animation/MirrorDataTable.h"
#include "Engine/BlueprintCore.h"
#include "PoseSearch/PoseSearchDatabase.h"
#include "PoseSearch/PoseSearchSchema.h"
#include "Misc/Crc.h"
#include "Misc/SecureHash.h"
#include "UObject/ObjectKey.h"
#include "UObject/StrongObjectPtr.h"
#if WITH_EDITOR
#include "PoseSearch/PoseSearchDerivedData.h"
#endif

namespace AniMantisResolverPrivate
{
	bool SameOrCompatible(const USkeleton& A, const USkeleton& B)
	{
		if (&A == &B || A.GetPathName() == B.GetPathName()) return true;
		const FSoftObjectPath APath(&A), BPath(&B);
		return A.GetCompatibleSkeletons().ContainsByPredicate([&](const TSoftObjectPtr<USkeleton>& Item){ return Item.ToSoftObjectPath() == BPath; })
			|| B.GetCompatibleSkeletons().ContainsByPredicate([&](const TSoftObjectPtr<USkeleton>& Item){ return Item.ToSoftObjectPath() == APath; });
	}

	void Add(FAniMantisDiagnosticList& List, EAniMantisDiagnosticCode Code, const FString& Source, int32 Line, FName Id, const FString& Text)
	{
		FAniMantisDiagnostic D;
		D.SourcePath = Source;
		D.Line = Line;
		D.NodeId = Id;
		D.Code = Code;
		D.Message = Text;
		List.Add(MoveTemp(D));
	}

	void Add(FAniMantisDiagnosticList& List, EAniMantisDiagnosticCode Code, const FAniMantisResourceDesc& Resource, const TCHAR* Text)
	{
		Add(List, Code, Resource.Path.ToString(), Resource.Line, Resource.Id, Text);
	}

	/**
	 * Resolve's successful results by source text (its SHA: the same text names the same resources) and skeleton (game
	 * thread). a binary key (no strings per activation); the most recently resolved MaxStrongEntries keep their
	 * objects loaded (a spawn wave after every NPC died and GC ran does not load them again); older ones are weak.
	 */
	struct FCacheEntry
	{
		TArray<TWeakObjectPtr<UObject>> Resources;
		TArray<TStrongObjectPtr<UObject>> Strong;
		uint64 LastUse = 0;
	};
	struct FCacheKey
	{
		FSHAHash Source;
		FObjectKey Skeleton;
		FCacheKey(const FSHAHash& InSource, const FObjectKey InSkeleton) : Source(InSource), Skeleton(InSkeleton) {}
		bool operator==(const FCacheKey& Other) const { return Source == Other.Source && Skeleton == Other.Skeleton; }
		friend uint32 GetTypeHash(const FCacheKey& Key) { return HashCombineFast(FCrc::MemCrc32(Key.Source.Hash, sizeof(Key.Source.Hash)), GetTypeHash(Key.Skeleton)); }
	};
	TMap<FCacheKey, FCacheEntry> GCache;
	int32 GCacheHits = 0;
	uint64 GUseCounter = 0;
	constexpr int32 MaxStrongEntries = 16;

	FCacheKey CacheKey(const FAniMantisDefinition& Definition, const USkeleton& Target)
	{
		return FCacheKey(Definition.SourceHash, FObjectKey(&Target));
	}

	/** Drops entries whose objects are gone and the strong references of all but the most recent ones. */
	void TrimCache()
	{
		for (auto It = GCache.CreateIterator(); It; ++It)
		{
			if (It->Value.Strong.IsEmpty() && !It->Key.Skeleton.ResolveObjectPtr())
			{
				It.RemoveCurrent();
			}
		}
		TArray<FCacheEntry*> Held;
		for (TPair<FCacheKey, FCacheEntry>& Pair : GCache)
		{
			if (!Pair.Value.Strong.IsEmpty())
			{
				Held.Add(&Pair.Value);
			}
		}
		if (Held.Num() > MaxStrongEntries)
		{
			Held.Sort([](const FCacheEntry& A, const FCacheEntry& B) { return A.LastUse > B.LastUse; });
			for (int32 Index = MaxStrongEntries; Index < Held.Num(); ++Index)
			{
				Held[Index]->Strong.Reset();
			}
		}
	}

	/** A control rig resource may name the generated class (..._C) or, in the editor, the rig asset itself. */
	UClass* AsControlRigClass(UObject* Object)
	{
		UClass* Class = Cast<UClass>(Object);
		if (!Class)
		{
			if (const UBlueprintCore* Blueprint = Cast<UBlueprintCore>(Object))
			{
				Class = Blueprint->GeneratedClass;
			}
		}
		return Class && Class->IsChildOf(UControlRig::StaticClass()) ? Class : nullptr;
	}
}

bool AniMantisResolver::Compatible(const USkeleton& A, const USkeleton& B)
{
	return AniMantisResolverPrivate::SameOrCompatible(A, B);
}

void AniMantisResolver::ClearCache()
{
	AniMantisResolverPrivate::GCache.Reset();
}

int32 AniMantisResolver::GetCacheHits()
{
	return AniMantisResolverPrivate::GCacheHits;
}

void AniMantisResolver::WaitForPoseIndexes(TConstArrayView<UObject*> Resources)
{
#if WITH_EDITOR
	using namespace UE::PoseSearch;
	check(IsInGameThread());
	for (UObject* Object : Resources)
	{
		const UPoseSearchDatabase* Database = Cast<UPoseSearchDatabase>(Object);
		if (!Database || FAsyncPoseSearchDatabasesManagement::RequestAsyncBuildIndex(Database, ERequestAsyncBuildFlag::ContinueRequest)
			!= EAsyncBuildIndexResult::InProgress)
		{
			continue;
		}
		// NewRequest, as AniMantisPoseSearch::BuildIndexNow does: ContinueRequest | WaitForCompletion asserts in
		// PoseSearchDerivedData.cpp on a task still "delaying DDC until dependents are fully loaded".
		const double Start = FPlatformTime::Seconds();
		FAsyncPoseSearchDatabasesManagement::RequestAsyncBuildIndex(Database,
			ERequestAsyncBuildFlag::NewRequest | ERequestAsyncBuildFlag::WaitForCompletion);
		UE_LOG(LogAniMantis, Log, TEXT("Waited %.2f s for the pose search index of %s."), FPlatformTime::Seconds() - Start,
			*Database->GetName());
	}
#endif
}

bool AniMantisResolver::CheckResourceUse(const FAniMantisDefinition& Definition, TConstArrayView<UObject*> OutResources, FAniMantisDiagnosticList& OutDiagnostics)
{
	using namespace AniMantisResolverPrivate;
	// Every entry this adds is an error.
	const int32 Before = OutDiagnostics.Items.Num();
	for (const FAniMantisNodeDesc& Node : Definition.Nodes)
	{
		switch (Node.Kind)
		{
		case EAniMantisNodeKind::Sequence:
			if (const UAnimSequenceBase* Sequence = Node.bDistanceMatched && OutResources.IsValidIndex(Node.ResourceIndex) ? Cast<UAnimSequenceBase>(OutResources[Node.ResourceIndex]) : nullptr;
				Sequence && !Sequence->HasCurveData(Node.Name, false))
			{
				Add(OutDiagnostics, EAniMantisDiagnosticCode::CurveNotFound, Definition.SourcePath, Node.Line, Node.Id,
					FString::Printf(TEXT("%s has no curve '%s' to distance-match on"), *Sequence->GetName(), *Node.Name.ToString()));
			}
			break;
		case EAniMantisNodeKind::ClipPlayer:
			for (const int32 Clip : Node.ExtraResources)
			{
				const UAnimSequenceBase* Sequence = (Node.bClipTarget || Node.bClipAdvance) && OutResources.IsValidIndex(Clip)
					? Cast<UAnimSequenceBase>(OutResources[Clip]) : nullptr;
				if (Sequence && !Sequence->HasCurveData(Node.Name, false))
				{
					Add(OutDiagnostics, EAniMantisDiagnosticCode::CurveNotFound, Definition.SourcePath, Node.Line, Node.Id,
						FString::Printf(TEXT("%s has no curve '%s' to distance-match on"), *Sequence->GetName(), *Node.Name.ToString()));
				}
			}
			break;
		case EAniMantisNodeKind::AimOffset:
			if (const UBlendSpace* Space = OutResources.IsValidIndex(Node.ResourceIndex) ? Cast<UBlendSpace>(OutResources[Node.ResourceIndex]) : nullptr;
				Space && !Space->IsValidAdditive())
			{
				Add(OutDiagnostics, EAniMantisDiagnosticCode::NotAdditive, Definition.SourcePath, Node.Line, Node.Id,
					FString::Printf(TEXT("blend space %s is not additive (an aim offset needs mesh-space additive samples)"), *Space->GetName()));
			}
			break;
		default:
			break;
		}
	}
	return OutDiagnostics.Items.Num() == Before;
}

bool AniMantisResolver::Resolve(const FAniMantisDefinition& Definition, const USkeleton& Target, TArray<UObject*>& OutResources, FAniMantisDiagnosticList& OutDiagnostics)
{
	using namespace AniMantisResolverPrivate;
	check(IsInGameThread());
	OutResources.Reset();
	const FCacheKey Key = CacheKey(Definition, Target);
	if (FCacheEntry* Entry = GCache.Find(Key); Entry && Entry->Resources.Num() == Definition.Resources.Num())
	{
		Entry->LastUse = ++GUseCounter;
		bool bAlive = true;
		for (int32 Index = 0; Index < Entry->Resources.Num() && bAlive; ++Index)
		{
			// Layer graph entries are null on purpose; any other entry must still be loaded.
			UObject* Object = Entry->Resources[Index].Get();
			bAlive = Object != nullptr || Definition.Resources[Index].Kind == EAniMantisResourceKind::Graph;
			OutResources.Add(Object);
		}
		if (bAlive)
		{
			++GCacheHits;
			return true;
		}
		OutResources.Reset();
	}
	for (const FAniMantisResourceDesc& Resource : Definition.Resources)
	{
		if (Resource.Kind == EAniMantisResourceKind::Graph)
		{
			// A layer graph is compiled and resolved on its own when the component links it.
			OutResources.Add(nullptr);
			continue;
		}
		UObject* Object = LoadObject<UObject>(nullptr, *Resource.Path.ToString());
		if (!Object)
		{
			Add(OutDiagnostics, EAniMantisDiagnosticCode::ResourceNotFound, Resource, TEXT("resource not found"));
			continue;
		}
		if (Resource.Kind == EAniMantisResourceKind::PoseDatabase)
		{
			const UPoseSearchDatabase* Database = Cast<UPoseSearchDatabase>(Object);
			const UPoseSearchSchema* Schema = Database ? Database->Schema.Get() : nullptr;
			if (!Schema || Schema->GetRoledSkeletons().IsEmpty() || !Schema->GetRoledSkeletons()[0].Skeleton)
			{
				Add(OutDiagnostics, EAniMantisDiagnosticCode::ResourceWrongClass, Resource, TEXT("resource is not a pose search database with a schema and a skeleton"));
				continue;
			}
			if (!Compatible(*Schema->GetRoledSkeletons()[0].Skeleton, Target))
			{
				Add(OutDiagnostics, EAniMantisDiagnosticCode::SkeletonMismatch, Resource, TEXT("pose database schema skeleton mismatches mesh"));
				continue;
			}
#if WITH_EDITOR
			// Start indexing now; motion matching skips its search until the index is ready (see WaitForPoseIndexes).
			UE::PoseSearch::FAsyncPoseSearchDatabasesManagement::RequestAsyncBuildIndex(Database, UE::PoseSearch::ERequestAsyncBuildFlag::ContinueRequest);
#endif
			OutResources.Add(Object);
			continue;
		}
		if (Resource.Kind == EAniMantisResourceKind::MirrorTable)
		{
			if (Object->IsA<UMirrorDataTable>())
			{
				OutResources.Add(Object);
			}
			else
			{
				Add(OutDiagnostics, EAniMantisDiagnosticCode::ResourceWrongClass, Resource, TEXT("resource is not a mirror data table"));
			}
			continue;
		}
		if (Resource.Kind == EAniMantisResourceKind::PhysicsAsset)
		{
			if (Object->IsA<UPhysicsAsset>())
			{
				OutResources.Add(Object);
			}
			else
			{
				Add(OutDiagnostics, EAniMantisDiagnosticCode::ResourceWrongClass, Resource, TEXT("resource is not a physics asset"));
			}
			continue;
		}
		if (Resource.Kind == EAniMantisResourceKind::Retargeter)
		{
			// The retargeter's target skeleton is the mesh this graph runs on; its source is another mesh, so the
			// skeleton check of animation resources does not apply.
			if (Object->IsA<UIKRetargeter>())
			{
				OutResources.Add(Object);
			}
			else
			{
				Add(OutDiagnostics, EAniMantisDiagnosticCode::ResourceWrongClass, Resource, TEXT("resource is not an IK Retargeter"));
			}
			continue;
		}
		if (Resource.Kind == EAniMantisResourceKind::ControlRig)
		{
			if (UClass* RigClass = AsControlRigClass(Object))
			{
				OutResources.Add(RigClass);
			}
			else
			{
				Add(OutDiagnostics, EAniMantisDiagnosticCode::ResourceWrongClass, Resource, TEXT("resource is not a Control Rig class"));
			}
			continue;
		}
		if ((Resource.Kind == EAniMantisResourceKind::Sequence && !Object->IsA<UAnimSequence>()) || (Resource.Kind == EAniMantisResourceKind::BlendSpace && !Object->IsA<UBlendSpace>()))
		{
			Add(OutDiagnostics, EAniMantisDiagnosticCode::ResourceWrongClass, Resource, TEXT("resource has wrong class"));
			continue;
		}
		// A resource kind not handled above is no animation asset: a diagnostic, not a CastChecked.
		const UAnimationAsset* Asset = Cast<UAnimationAsset>(Object);
		if (!Asset)
		{
			Add(OutDiagnostics, EAniMantisDiagnosticCode::ResourceWrongClass, Resource, TEXT("resource kind is not supported here"));
			continue;
		}
		if (!Asset->GetSkeleton() || !Compatible(*Asset->GetSkeleton(), Target))
		{
			Add(OutDiagnostics, EAniMantisDiagnosticCode::SkeletonMismatch, Resource, TEXT("resource skeleton mismatches mesh"));
			continue;
		}
		OutResources.Add(Object);
	}
	if (OutDiagnostics.HasErrors())
	{
		return false;
	}

	// Blend profiles of inertialized transitions live on the skeleton.
	for (const FAniMantisMachineDesc& Machine : Definition.Machines)
	{
		for (const FAniMantisTransitionDesc& Transition : Machine.Transitions)
		{
			if (!Transition.BlendProfile.IsNone() && !const_cast<USkeleton&>(Target).GetBlendProfile(Transition.BlendProfile))
			{
				Add(OutDiagnostics, EAniMantisDiagnosticCode::BlendProfileNotFound, Definition.SourcePath, Transition.Line, Definition.Nodes[Machine.Node].Id,
					FString::Printf(TEXT("blend profile '%s' is not on skeleton %s"), *Transition.BlendProfile.ToString(), *Target.GetName()));
			}
		}
	}

	// Node checks that need the skeleton or the loaded assets.
	const FReferenceSkeleton& Bones = Target.GetReferenceSkeleton();
	for (const FAniMantisNodeDesc& Node : Definition.Nodes)
	{
		switch (Node.Kind)
		{
		case EAniMantisNodeKind::Slot:
			if (!Target.ContainsSlotName(Node.Name))
			{
				Add(OutDiagnostics, EAniMantisDiagnosticCode::SlotNotInSkeleton, Definition.SourcePath, Node.Line, Node.Id,
					FString::Printf(TEXT("slot '%s' is not in skeleton %s"), *Node.Name.ToString(), *Target.GetName()));
			}
			break;
		case EAniMantisNodeKind::StrideWarp:
		case EAniMantisNodeKind::OrientationWarp:
		case EAniMantisNodeKind::HandIKRetarget:
			for (const FName Bone : Node.Bones)
			{
				if (Bones.FindBoneIndex(Bone) == INDEX_NONE)
				{
					Add(OutDiagnostics, EAniMantisDiagnosticCode::BoneNotFound, Definition.SourcePath, Node.Line, Node.Id,
						FString::Printf(TEXT("bone '%s' is not in skeleton %s"), *Bone.ToString(), *Target.GetName()));
				}
			}
			for (const FName Bone : Node.SecondaryBones)
			{
				if (Bones.FindBoneIndex(Bone) == INDEX_NONE)
				{
					Add(OutDiagnostics, EAniMantisDiagnosticCode::BoneNotFound, Definition.SourcePath, Node.Line, Node.Id,
						FString::Printf(TEXT("bone '%s' is not in skeleton %s"), *Bone.ToString(), *Target.GetName()));
				}
			}
			break;
		case EAniMantisNodeKind::LegIK:
		case EAniMantisNodeKind::FootPlacement:
			for (const FName Bone : Node.SecondaryBones)
			{
				if (Bones.FindBoneIndex(Bone) == INDEX_NONE)
				{
					Add(OutDiagnostics, EAniMantisDiagnosticCode::BoneNotFound, Definition.SourcePath, Node.Line, Node.Id,
						FString::Printf(TEXT("bone '%s' is not in skeleton %s"), *Bone.ToString(), *Target.GetName()));
				}
			}
			if (Node.Kind != EAniMantisNodeKind::LegIK && Bones.FindBoneIndex(Node.Name) == INDEX_NONE)
			{
				Add(OutDiagnostics, EAniMantisDiagnosticCode::BoneNotFound, Definition.SourcePath, Node.Line, Node.Id,
					FString::Printf(TEXT("bone '%s' is not in skeleton %s"), *Node.Name.ToString(), *Target.GetName()));
			}
			[[fallthrough]];
		case EAniMantisNodeKind::TwoBoneIK:
		case EAniMantisNodeKind::ModifyBone:
		case EAniMantisNodeKind::CopyBone:
			if (Node.Kind == EAniMantisNodeKind::TwoBoneIK || Node.Kind == EAniMantisNodeKind::ModifyBone || Node.Kind == EAniMantisNodeKind::CopyBone)
			{
				for (const FName Bone : {Node.Name, Node.EffectorBone, Node.JointBone})
				{
					if (!Bone.IsNone() && Bones.FindBoneIndex(Bone) == INDEX_NONE)
					{
						Add(OutDiagnostics, EAniMantisDiagnosticCode::BoneNotFound, Definition.SourcePath, Node.Line, Node.Id,
							FString::Printf(TEXT("bone '%s' is not in skeleton %s"), *Bone.ToString(), *Target.GetName()));
					}
				}
				break;
			}
			[[fallthrough]];
		case EAniMantisNodeKind::AimWeapon:
		case EAniMantisNodeKind::SteadyBone:
			if ((Node.Kind == EAniMantisNodeKind::AimWeapon || Node.Kind == EAniMantisNodeKind::SteadyBone)
				&& Bones.FindBoneIndex(Node.Name) == INDEX_NONE)
			{
				Add(OutDiagnostics, EAniMantisDiagnosticCode::BoneNotFound, Definition.SourcePath, Node.Line, Node.Id,
					FString::Printf(TEXT("bone '%s' is not in skeleton %s"), *Node.Name.ToString(), *Target.GetName()));
			}
			[[fallthrough]];
		case EAniMantisNodeKind::Layered:
		case EAniMantisNodeKind::LookAt:
			if (Node.Kind == EAniMantisNodeKind::Layered && !Node.BlendMask.IsNone())
			{
				const UBlendProfile* Mask = const_cast<USkeleton&>(Target).GetBlendProfile(Node.BlendMask);
				if (!Mask || Mask->GetMode() != EBlendProfileMode::BlendMask)
				{
					Add(OutDiagnostics, EAniMantisDiagnosticCode::BlendProfileNotFound, Definition.SourcePath, Node.Line, Node.Id,
						FString::Printf(TEXT("blend mask '%s' is not a blend-mask profile on skeleton %s"), *Node.BlendMask.ToString(), *Target.GetName()));
				}
			}
			for (const FName Bone : Node.Bones)
			{
				if (Bones.FindBoneIndex(Bone) == INDEX_NONE)
				{
					Add(OutDiagnostics, EAniMantisDiagnosticCode::BoneNotFound, Definition.SourcePath, Node.Line, Node.Id,
						FString::Printf(TEXT("bone '%s' is not in skeleton %s"), *Bone.ToString(), *Target.GetName()));
				}
			}
			break;
		case EAniMantisNodeKind::MotionMatching:
			if (!Node.MatchBlendProfile.IsNone() && !const_cast<USkeleton&>(Target).GetBlendProfile(Node.MatchBlendProfile))
			{
				Add(OutDiagnostics, EAniMantisDiagnosticCode::BlendProfileNotFound, Definition.SourcePath, Node.Line, Node.Id,
					FString::Printf(TEXT("blend profile '%s' is not on skeleton %s"), *Node.MatchBlendProfile.ToString(), *Target.GetName()));
			}
			break;
		default:
			break;
		}
		// The clip graph's orientation warp bones (it warped nothing, silently, on a skeleton without them).
		if (!Node.ClipWarpCurve.IsNone())
		{
			TArray<FName, TInlineAllocator<8>> WarpBones(Node.ClipWarpSpine);
			WarpBones.Add(Node.ClipWarpFootRoot);
			WarpBones.Append(Node.ClipWarpFeet);
			for (const FName Bone : WarpBones)
			{
				if (!Bone.IsNone() && Bones.FindBoneIndex(Bone) == INDEX_NONE)
				{
					Add(OutDiagnostics, EAniMantisDiagnosticCode::BoneNotFound, Definition.SourcePath, Node.Line, Node.Id,
						FString::Printf(TEXT("clip warp bone '%s' is not in skeleton %s"), *Bone.ToString(), *Target.GetName()));
				}
			}
		}
	}
	// The checks that read the loaded assets (shared with a layer's resource overrides).
	CheckResourceUse(Definition, OutResources, OutDiagnostics);
	if (OutDiagnostics.HasErrors())
	{
		return false;
	}
	FCacheEntry& Entry = GCache.FindOrAdd(Key);
	Entry.Resources.Reset(OutResources.Num());
	Entry.Strong.Reset();
	for (UObject* Object : OutResources)
	{
		Entry.Resources.Add(Object);
		if (Object)
		{
			Entry.Strong.Emplace(Object);
		}
	}
	Entry.LastUse = ++GUseCounter;
	TrimCache();
	return true;
}
