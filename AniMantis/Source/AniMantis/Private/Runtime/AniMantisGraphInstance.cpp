// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Runtime/AniMantisGraphInstance.h"

#include "Compiler/AniMantisNodeKinds.h"

#include "Algo/StableSort.h"

#include "AnimNode_ControlRig.h"
#include "BoneControllers/AnimNode_LegIK.h"
#include "BoneControllers/AnimNode_OrientationWarping.h"
#include "BoneControllers/AnimNode_StrideWarping.h"
#include "BoneControllers/AnimNode_FootPlacement.h"
#include "Animation/AnimNode_Inertialization.h"
#include "BoneControllers/AnimNode_RigidBody.h"
#include "BoneControllers/AnimNode_CopyBone.h"
#include "BoneControllers/AnimNode_HandIKRetargeting.h"
#include "BoneControllers/AnimNode_ModifyBone.h"
#include "BoneControllers/AnimNode_TwoBoneIK.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PoseSearch/AnimNode_MotionMatching.h"
#include "PoseSearch/AnimNode_PoseSearchHistoryCollector.h"
#include "PoseSearch/PoseSearchDatabase.h"
#include "PoseSearch/PoseSearchTrajectoryLibrary.h"
#include "AIController.h"
#include "AITypes.h"
#include "Navigation/PathFollowingComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "Runtime/AniMantisPathTrajectory.h"
#include "Runtime/AniMantisPoseSource.h"
#include "Animation/AnimNode_AssetPlayerBase.h"
#include "Animation/AnimNode_SequencePlayer.h"
#include "Animation/AnimNodeFunctionRef.h"
#include "Misc/ScopeLock.h"
#include "UObject/UnrealType.h"
#include "UObject/ObjectKey.h"
#include "UObject/Package.h"
#include "Animation/AnimSequence.h"
#if WITH_EDITOR
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Animation/AnimData/CurveIdentifier.h"
#endif
#include "Animation/BlendProfile.h"
#include "HAL/IConsoleManager.h"
#include "Animation/BlendSpace.h"
#include "Animation/Skeleton.h"
#include "AnimNodes/AnimNode_ApplyAdditive.h"
#include "AnimNodes/AnimNode_BlendSpacePlayer.h"
#include "AnimNodes/AnimNode_CopyPoseFromMesh.h"
#include "AnimNodes/AnimNode_RetargetPoseFromMesh.h"
#include "Retargeter/IKRetargeter.h"
#include "AnimNodes/AnimNode_LayeredBoneBlend.h"
#include "AnimNodes/AnimNode_Mirror.h"
#include "AnimNodes/AnimNode_RotateRootBone.h"
#include "Animation/MirrorDataTable.h"
#include "AnimNodes/AnimNode_Slot.h"
#include "AnimNodes/AnimNode_TwoWayBlend.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "ControlRig.h"
#include "GameFramework/Actor.h"
#include "AniMantisLog.h"
#include "AniMantisSettings.h"
#include "Runtime/AniMantisFoldedData.h"
#include "Runtime/AniMantisNodes.h"
#include "Runtime/AniMantisPreparedGraph.h"
#include "Runtime/Launch/Resources/Version.h"

namespace AniMantisGraphPrivate
{
	/** Chained skeletal controls share component space (A/B: 0 wraps every control on its own). Read at build. */
	TAutoConsoleVariable<int32> CVarFuseControls(TEXT("AniMantis.FuseControls"), 1,
		TEXT("1: skeletal controls in a row stay in component space between them (as an AnimBlueprint). 0: each converts to local space and back (A/B). Graphs built after the change."));

	/** The databases of motion_matching set Choice: a DatabaseSetEnds range, or the single database Choice. */
	TArray<UPoseSearchDatabase*> DatabaseSet(const FAniMantisNodeDesc& Desc, const TArray<UPoseSearchDatabase*>& All, int32 Choice)
	{
		TArray<UPoseSearchDatabase*> Out;
		if (Desc.DatabaseSetEnds.IsEmpty())
		{
			if (All.IsValidIndex(Choice))
			{
				Out.Add(All[Choice]);
			}
			return Out;
		}
		const int32 Begin = Choice > 0 ? Desc.DatabaseSetEnds[Choice - 1] : 0;
		const int32 End = FMath::Min(Desc.DatabaseSetEnds[Choice], All.Num());
		for (int32 At = Begin; At < End; ++At)
		{
			Out.Add(All[At]);
		}
		return Out;
	}

	float Value(const FAniMantisFloatBinding& Binding, const TConstArrayView<float> Snapshot)
	{
		return Binding.InputIndex == INDEX_NONE ? Binding.Literal : Snapshot.IsValidIndex(Binding.InputIndex) ? Snapshot[Binding.InputIndex] : Binding.Literal;
	}

	/** The first time a sampled (time, value) curve reaches Distance, interpolated (rising, falling or neither). */
	float DistanceTime(const TConstArrayView<FVector2f> Table, const float Distance)
	{
		return AniMantisDistance::TimeAt(Table, Distance);
	}

	FVector VectorValue(const FAniMantisVectorBinding& Binding, const TConstArrayView<float> Snapshot)
	{
		return Binding.FirstInput != INDEX_NONE && Snapshot.IsValidIndex(Binding.FirstInput + 2)
			? FVector(Snapshot[Binding.FirstInput], Snapshot[Binding.FirstInput + 1], Snapshot[Binding.FirstInput + 2])
			: FVector(Binding.Literal);
	}

	bool ValidBinding(const FAniMantisFloatBinding& Binding, const int32 Inputs)
	{
		return Binding.InputIndex == INDEX_NONE || (Binding.InputIndex >= 0 && Binding.InputIndex < Inputs);
	}

	/** A reflection struct by path, looked up once per process (FindObject per node and instance adds up for crowds). */
	/** Callers pass string literals: the lookup is keyed by the literal's address (no FString per node built). */
	const UScriptStruct* FindStruct(const TCHAR* Path)
	{
		static FCriticalSection Lock;
		static TMap<UPTRINT, TWeakObjectPtr<const UScriptStruct>> Found;
		FScopeLock Scope(&Lock);
		TWeakObjectPtr<const UScriptStruct>& Entry = Found.FindOrAdd(reinterpret_cast<UPTRINT>(Path));
		if (!Entry.IsValid())
		{
			Entry = FindObject<UScriptStruct>(nullptr, Path);
		}
		return Entry.Get();
	}

	/** A stamp of the curve's keys (editor: a reimport or edit changes the clip in place); 0 in game builds. */
	uint32 CurveStamp(const UAnimSequence& Asset, const FName Curve)
	{
#if WITH_EDITOR
		const IAnimationDataModel* Model = Asset.GetDataModel();
		const FFloatCurve* Found = Model ? Model->FindFloatCurve(FAnimationCurveIdentifier(Curve, ERawCurveTrackTypes::RCT_Float)) : nullptr;
		if (!Found)
		{
			return 0;
		}
		uint32 Stamp = GetTypeHash(Found->FloatCurve.GetNumKeys());
		for (const FRichCurveKey& Key : Found->FloatCurve.GetConstRefOfKeys())
		{
			Stamp = HashCombineFast(Stamp, HashCombineFast(GetTypeHash(Key.Time), GetTypeHash(Key.Value)));
		}
		return Stamp == 0 ? 1 : Stamp;
#else
		return 0;
#endif
	}

	/** Distance-matching tables are the same for every instance: sampled once per (sequence, curve) and shared, sampled
	 *  again when the curve's keys changed (editor). */
	TSharedPtr<const TArray<FVector2f>> DistanceTable(const UAnimSequence& Asset, const FName Curve)
	{
		static FCriticalSection Lock;
		struct FEntry
		{
			uint32 Stamp = 0;
			TSharedPtr<const TArray<FVector2f>> Table;
		};
		static TMap<TPair<FObjectKey, FName>, FEntry> Tables;
		const uint32 Stamp = CurveStamp(Asset, Curve);
		const TPair<FObjectKey, FName> Key(FObjectKey(&Asset), Curve);
		FScopeLock Scope(&Lock);
		if (const FEntry* Found = Tables.Find(Key); Found && Found->Stamp == Stamp && Found->Table)
		{
			return Found->Table;
		}
		// A new table is the moment to drop the tables of clips unloaded since (no growth over a long editor
		// session or level streaming). Build runs on the game thread, where FObjectKey resolves.
		for (auto It = Tables.CreateIterator(); It; ++It)
		{
			if (It->Key != Key && !It->Key.Key.ResolveObjectPtr())
			{
				It.RemoveCurrent();
			}
		}
		// The clip's curve sampled at 60 Hz; updates look the time up by distance.
		TSharedRef<TArray<FVector2f>> Table = MakeShared<TArray<FVector2f>>();
		const float Length = Asset.GetPlayLength();
		const int32 Samples = FMath::Clamp(FMath::CeilToInt(Length * 60.f), 1, 4096);
		for (int32 Sample = 0; Sample <= Samples; ++Sample)
		{
			const float Time = Length * Sample / Samples;
			Table->Add(FVector2f(Time, Asset.EvaluateCurveData(Curve, FAnimExtractContext(static_cast<double>(Time)))));
		}
		FEntry& Entry = Tables.FindOrAdd(Key);
		Entry.Stamp = Stamp;
		Entry.Table = Table;
		return Entry.Table;
	}

	/** Whether a reflected member really holds a T: its type, not only its size (an engine that retyped the member must not
	 *  get a reinterpreted value). */
	template <typename T>
	bool HoldsType(const FProperty& Property)
	{
		if (Property.GetElementSize() != sizeof(T) || Property.ArrayDim != 1)
		{
			return false;
		}
		if constexpr (std::is_same_v<T, float>)
		{
			return Property.IsA<FFloatProperty>();
		}
		else if constexpr (std::is_same_v<T, int32>)
		{
			return Property.IsA<FIntProperty>();
		}
		else if constexpr (std::is_same_v<T, FFloatInterval>)
		{
			const FStructProperty* StructProperty = CastField<FStructProperty>(&Property);
			return StructProperty && StructProperty->Struct == TBaseStructure<FFloatInterval>::Get();
		}
		else if constexpr (std::is_same_v<T, FPoseLink>)
		{
			const FStructProperty* StructProperty = CastField<FStructProperty>(&Property);
			return StructProperty && StructProperty->Struct == FPoseLink::StaticStruct();
		}
		else if constexpr (std::is_same_v<T, EAlphaBlendOption>)
		{
			const FEnumProperty* EnumProperty = CastField<FEnumProperty>(&Property);
			const FByteProperty* ByteProperty = CastField<FByteProperty>(&Property);
			return (EnumProperty && EnumProperty->GetEnum() == StaticEnum<EAlphaBlendOption>())
				|| (ByteProperty && ByteProperty->Enum == StaticEnum<EAlphaBlendOption>());
		}
		else if constexpr (std::is_same_v<T, TObjectPtr<UBlendProfile>>)
		{
			const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(&Property);
			return ObjectProperty && ObjectProperty->PropertyClass && UBlendProfile::StaticClass()->IsChildOf(ObjectProperty->PropertyClass);
		}
		else
		{
			static_assert(sizeof(T) == 0, "HoldsType: add this type");
			return false;
		}
	}

	template <typename T>
	T* TypedMember(void* Node, const UScriptStruct* Struct, const TCHAR* Name)
	{
		const FProperty* Property = Struct ? Struct->FindPropertyByName(Name) : nullptr;
		if (!Property)
		{
			return nullptr;
		}
		if (!HoldsType<T>(*Property))
		{
			UE_LOG(LogAniMantis, Error, TEXT("%s.%s is a %s in this engine, not what AniMantis sets"), *Struct->GetName(), Name, *Property->GetCPPType());
			return nullptr;
		}
		return Property->ContainerPtrToValuePtr<T>(Node);
	}

	/** FAnimNode_ControlRig keeps Alpha and LODThreshold private and Source protected; the anim graph reaches them through reflection, and so do we (game thread, at build). */
	template <typename T>
	T* ControlRigMember(FAnimNode_ControlRig& Node, const TCHAR* Name)
	{
		static const UScriptStruct* Struct = FindObject<UScriptStruct>(nullptr, TEXT("/Script/ControlRig.AnimNode_ControlRig"));
		return TypedMember<T>(&Node, Struct, Name);
	}

	/** A reflected member of a stock node by struct path and name (game thread, at build); null when absent, e.g. folded
	 *  AnimBlueprint-only data in a cooked build. */
	template <typename T>
	T* ReflectedMember(void* Node, const TCHAR* StructPath, const TCHAR* Name)
	{
		return TypedMember<T>(Node, FindStruct(StructPath), Name);
	}

	/** The blend curve and the blend stack's override / depth settings (motion_matching, blend_stack; protected stock
	 *  members, set by reflection at build). The matcher's curve is its own BlendOption; the stand-alone stack's is passed
	 *  to BlendTo (FAniMantisNode_BlendStack::BlendOption). */
	bool ApplyBlendSettings(FAnimNode_Base* Node, const FAniMantisNodeDesc& Desc)
	{
		float* Override = ReflectedMember<float>(Node, TEXT("/Script/BlendStack.AnimNode_BlendStack_Standalone"), TEXT("MaxBlendInTimeToOverrideAnimation"));
		float* Depth = ReflectedMember<float>(Node, TEXT("/Script/BlendStack.AnimNode_BlendStack_Standalone"), TEXT("PlayerDepthBlendInTimeMultiplier"));
		if (!Override || !Depth)
		{
			return false;
		}
		*Override = Desc.BlendOverrideTime;
		*Depth = Desc.BlendDepthMultiplier;
		if (Desc.Kind == EAniMantisNodeKind::MotionMatching)
		{
			EAlphaBlendOption* Option = ReflectedMember<EAlphaBlendOption>(Node, TEXT("/Script/PoseSearch.AnimNode_MotionMatching"), TEXT("BlendOption"));
			if (!Option)
			{
				return false;
			}
			*Option = static_cast<EAlphaBlendOption>(Desc.BlendStackOption);
		}
		return true;
	}

	/** Sets a reflected member of the matcher (private in the stock node) of type T: a numeric property of T's size or a
	 *  struct property of T's layout. False when the engine has no such member (game thread, at build). */
	template <typename T>
	bool SetMatcherMember(void* Node, const TCHAR* Name, const T& Value)
	{
		T* Member = TypedMember<T>(Node, FindStruct(TEXT("/Script/PoseSearch.AnimNode_MotionMatching")), Name);
		if (Member)
		{
			*Member = Value;
		}
		return Member != nullptr;
	}

	/** A bool member of the matcher (bit field or native), with the memory it lives in; null when absent. */
	TPair<const FBoolProperty*, void*> MatcherBool(void* Node, const TCHAR* Name)
	{
		const UScriptStruct* Struct = FindStruct(TEXT("/Script/PoseSearch.AnimNode_MotionMatching"));
		const FBoolProperty* Property = Struct ? CastField<FBoolProperty>(Struct->FindPropertyByName(Name)) : nullptr;
		return {Property, Property ? Property->ContainerPtrToValuePtr<void>(Node) : nullptr};
	}

	bool SetMatcherBool(void* Node, const TCHAR* Name, const bool bValue)
	{
		const TPair<const FBoolProperty*, void*> Member = MatcherBool(Node, Name);
		if (!Member.Key)
		{
			return false;
		}
		Member.Key->SetPropertyValue(Member.Value, bValue);
		return true;
	}

	/** Reflection struct of the stock node a kind builds (AimOffset derives from the stand-alone blend space player). */
	/** The stock struct of a kind's node (GC registration): one row of AniMantisNodeKinds. */
	const UScriptStruct* StructOf(const EAniMantisNodeKind Kind)
	{
		const TCHAR* Path = AniMantisNodeKinds::Of(Kind).StockStruct;
		return Path ? FindStruct(Path) : nullptr;
	}

	bool ValidDesc(const FAniMantisDefinition& Def, const FAniMantisNodeDesc& Desc, const int32 ResolvedNum)
	{
		const int32 Inputs = Def.Inputs.Num();
		if (!ValidBinding(Desc.PlayRate, Inputs) || !ValidBinding(Desc.X, Inputs) || !ValidBinding(Desc.Y, Inputs) || !ValidBinding(Desc.Alpha, Inputs)
			|| !ValidBinding(Desc.Search, Inputs))
		{
			return false;
		}
		for (const FAniMantisRigVariable& Variable : Desc.RigVariables)
		{
			if (!ValidBinding(Variable.Value, Inputs) || (Variable.VectorInput != INDEX_NONE && (Variable.VectorInput < 0 || Variable.VectorInput + 2 >= Inputs)))
			{
				return false;
			}
		}
		for (const FAniMantisVectorBinding* Vector : {&Desc.Effector, &Desc.JointTarget})
		{
			if (Vector->FirstInput != INDEX_NONE && (Vector->FirstInput < 0 || Vector->FirstInput + 2 >= Inputs))
			{
				return false;
			}
		}
		const bool bNeedsResource = Desc.Kind == EAniMantisNodeKind::Sequence || Desc.Kind == EAniMantisNodeKind::BlendSpace
			|| Desc.Kind == EAniMantisNodeKind::AimOffset || Desc.Kind == EAniMantisNodeKind::ControlRig || Desc.Kind == EAniMantisNodeKind::MotionMatching
			|| Desc.Kind == EAniMantisNodeKind::Mirror || Desc.Kind == EAniMantisNodeKind::Retarget;
		for (const int32 Extra : Desc.ExtraResources)
		{
			if (!Def.Resources.IsValidIndex(Extra) || Extra >= ResolvedNum)
			{
				return false;
			}
		}
		if (bNeedsResource && (!Def.Resources.IsValidIndex(Desc.ResourceIndex) || Desc.ResourceIndex >= ResolvedNum))
		{
			return false;
		}
		if (Desc.ChildA != INDEX_NONE && !Def.Nodes.IsValidIndex(Desc.ChildA))
		{
			return false;
		}
		if (Desc.ChildB != INDEX_NONE && !Def.Nodes.IsValidIndex(Desc.ChildB))
		{
			return false;
		}
		if (Desc.Kind == EAniMantisNodeKind::StateMachine)
		{
			if (!Def.Machines.IsValidIndex(Desc.MachineIndex) || Def.Machines[Desc.MachineIndex].States.IsEmpty())
			{
				return false;
			}
			for (const FAniMantisStateDesc& State : Def.Machines[Desc.MachineIndex].States)
			{
				if (!Def.Nodes.IsValidIndex(State.PoseNode))
				{
					return false;
				}
			}
		}
		return true;
	}
}

/** The matcher's folded settings (the stock defaults; no sync group, no blend space parameters, no update function). */
struct FAniMantisMatcherFolded
{
	FVector BlendParameters = FVector::ZeroVector;
	float BlendParametersDeltaThreshold = 0.f;
	FName GroupName = NAME_None;
	TEnumAsByte<EAnimGroupRole::Type> GroupRole = EAnimGroupRole::ExclusiveAlwaysLeader;
	bool bOverridePositionWhenJoiningSyncGroupAsLeader = true;
	EBlendStack_BlendspaceUpdateMode BlendspaceUpdateMode = EBlendStack_BlendspaceUpdateMode::InitialOnly;
	EAnimSyncMethod Method = EAnimSyncMethod::DoNotSync;
	bool bIgnoreForRelevancyTest = false;
	FAnimNodeFunctionRef OnMotionMatchingStateUpdated;
};

/** trajectory="path" (M3): the path nodes of a graph and what the game thread copied for them this update. */
struct FAniMantisPathState
{
	struct FEntry
	{
		FAnimNode_PoseSearchHistoryCollector* Collector = nullptr;
		FPoseSearchTrajectoryData::FSampling Sampling;
	};
	TArray<FEntry> Entries;
	/** The stock trajectory tuning (the collector's default TrajectoryData), its state, and the character movement it
	 *  derives (also the fallback prediction without a path). */
	FPoseSearchTrajectoryData Data;
	FPoseSearchTrajectoryData::FState DataState;
	FPoseSearchTrajectoryData::FDerived Derived;
	FAniMantisPathMotion Motion;
	/** Derived holds a character's movement this update. */
	bool bValid = false;
};

namespace AniMantisGraphPrivate
{
	bool AttachMatcherFolded(FAnimNode_MotionMatching& Matcher, TObjectPtr<UAniMantisFoldedData>& Folded, TArray<TUniquePtr<FAniMantisMatcherFolded>>& Values)
	{
		if (!Folded)
		{
			Folded = NewObject<UAniMantisFoldedData>(GetTransientPackage());
		}
		const FAniMantisMatcherFolded& V = *Values.Add_GetRef(MakeUnique<FAniMantisMatcherFolded>());
		UAniMantisFoldedData::FValues Fields;
		Fields.Add({TEXT("BlendParameters"), &V.BlendParameters});
		Fields.Add({TEXT("BlendParametersDeltaThreshold"), &V.BlendParametersDeltaThreshold});
		Fields.Add({TEXT("GroupName"), &V.GroupName});
		Fields.Add({TEXT("GroupRole"), &V.GroupRole});
		Fields.Add({TEXT("bOverridePositionWhenJoiningSyncGroupAsLeader"), &V.bOverridePositionWhenJoiningSyncGroupAsLeader});
		Fields.Add({TEXT("BlendspaceUpdateMode"), &V.BlendspaceUpdateMode});
		Fields.Add({TEXT("Method"), &V.Method});
		Fields.Add({TEXT("bIgnoreForRelevancyTest"), &V.bIgnoreForRelevancyTest});
		Fields.Add({TEXT("OnMotionMatchingStateUpdated"), &V.OnMotionMatchingStateUpdated});
		FString Why;
		if (!Folded->Attach(Matcher, *FAnimNode_MotionMatching::StaticStruct(), Fields, Why))
		{
			UE_LOG(LogAniMantis, Error, TEXT("motion_matching: %s"), *Why);
			return false;
		}
		return true;
	}
}

namespace AniMantisGraphPrivate
{
	/** Build refuses: say where (a refused build otherwise only shows as "no complete prepared graph"). */
	bool BuildFailed(const FAniMantisDefinition& Def, const int32 Line)
	{
		UE_LOG(LogAniMantis, Warning, TEXT("AniMantis: %s does not build on this mesh (AniMantisGraphInstance.cpp:%d)"), *Def.SourcePath, Line);
		return false;
	}
}

FAniMantisGraphInstance::FAniMantisGraphInstance()
{
	Root.Owner = this;
}

FAniMantisGraphInstance::~FAniMantisGraphInstance() = default;

bool FAniMantisGraphInstance::MapLayerInputs(const FAniMantisDefinition& Host, const FAniMantisDefinition& Layer, TArray<int32>& OutMap, int32& OutMissing)
{
	OutMap.Reset(Layer.Inputs.Num());
	OutMissing = INDEX_NONE;
	for (int32 Index = 0; Index < Layer.Inputs.Num(); ++Index)
	{
		const FAniMantisInputDesc& Input = Layer.Inputs[Index];
		const int32 Found = Host.FindInput(Input.Id);
		if (Found == INDEX_NONE || Host.Inputs[Found].bBool != Input.bBool || Host.Inputs[Found].VectorComponent != Input.VectorComponent)
		{
			OutMissing = Index;
			return false;
		}
		OutMap.Add(Found);
	}
	return true;
}

namespace AniMantisGraphPrivate
{
	TUniquePtr<FAnimNode_Base> MakeStrideWarp(const FAniMantisNodeDesc& Desc, const FAniMantisPreparedGraph& Prepared, const USkeletalMeshComponent* Mesh)
	{
		auto Control = MakeUnique<FAnimNode_StrideWarping>();
		Control->Mode = Desc.bGraphMode ? EWarpingEvaluationMode::Graph : EWarpingEvaluationMode::Manual;
		(Desc.bGraphMode ? Control->LocomotionSpeed : Control->StrideScale) = Desc.X.Literal;
		static const FVector StrideAxes[] = {FVector(0.0, 1.0, 0.0), FVector(1.0, 0.0, 0.0), FVector(0.0, -1.0, 0.0), FVector(-1.0, 0.0, 0.0)};
		Control->StrideDirection = StrideAxes[FMath::Min<int32>(Desc.ForwardAxis, 3)];
		Control->PelvisBone.BoneName = Desc.Bones[0];
		Control->IKFootRootBone.BoneName = Desc.Name;
		for (int32 At = 0; At + 2 < Desc.SecondaryBones.Num(); At += 3)
		{
			FStrideWarpingFootDefinition& Foot = Control->FootDefinitions.AddDefaulted_GetRef();
			Foot.IKFootBone.BoneName = Desc.SecondaryBones[At];
			Foot.FKFootBone.BoneName = Desc.SecondaryBones[At + 1];
			Foot.ThighBone.BoneName = Desc.SecondaryBones[At + 2];
		}
		if (Desc.StrideScaleMax > 0.f)
		{
			Control->StrideScaleModifier.bClampResult = true;
			Control->StrideScaleModifier.ClampMin = Desc.StrideScaleMin;
			Control->StrideScaleModifier.ClampMax = Desc.StrideScaleMax;
		}
		if (Desc.StrideScaleInterp > 0.f)
		{
			Control->StrideScaleModifier.bInterpResult = true;
			Control->StrideScaleModifier.InterpSpeedIncreasing = Desc.StrideScaleInterp;
			Control->StrideScaleModifier.InterpSpeedDecreasing = Desc.StrideScaleInterp;
		}
		Control->Alpha = Desc.Alpha.Literal;
		Control->LODThreshold = Desc.LodThreshold;
		return MoveTemp(Control);
	}

	/** foot_placement: the stock node, plus contact curves turned into foot speed before it and a switch
	 *  of plant and interpolation settings. */
	struct FAniMantisNode_FootPlacement : public FAnimNode_FootPlacement
	{
		TArray<FName> ContactCurves;
		FFootPlacementPlantSettings DefaultPlant;
		FFootPlacementPlantSettings StopPlant;
		FFootPlacementInterpolationSettings DefaultInterpolation;
		FFootPlacementInterpolationSettings StopInterpolation;
		bool bStops = false;

		virtual void EvaluateSkeletalControl_AnyThread(FComponentSpacePoseContext& Output, TArray<FBoneTransform>& OutBoneTransforms) override
		{
			for (const FName Curve : ContactCurves)
			{
				// contact = (1 - contact) * 100: a foot on the ground is still. Absent: unplanted.
				bool bValid = false;
				const float Contact = Output.Curve.Get(Curve, bValid);
				if (bValid)
				{
					Output.Curve.Set(Curve, (1.f - Contact) * 100.f);
				}
			}
			PlantSettings = bStops ? StopPlant : DefaultPlant;
			InterpolationSettings = bStops ? StopInterpolation : DefaultInterpolation;
			FAnimNode_FootPlacement::EvaluateSkeletalControl_AnyThread(Output, OutBoneTransforms);
		}
	};

	TUniquePtr<FAnimNode_Base> MakeFootPlacement(const FAniMantisNodeDesc& Desc, const FAniMantisPreparedGraph& Prepared, const USkeletalMeshComponent* Mesh)
	{
		// Foot locking: plant settings from the node, the rest the stock defaults (pelvis and floor interpolation).
		// Graph plant speed (the foot's speed from the pose and its root motion), or contact curves.
		auto Control = MakeUnique<FAniMantisNode_FootPlacement>();
		const bool bCurves = !Desc.FootContactCurves.IsEmpty();
		Control->PlantSpeedMode = bCurves ? EWarpingEvaluationMode::Manual : EWarpingEvaluationMode::Graph;
		Control->ContactCurves = Desc.FootContactCurves;
		Control->PelvisBone.BoneName = Desc.Bones[0];
		Control->IKFootRootBone.BoneName = Desc.Name;
		for (int32 At = 0; At + 2 < Desc.SecondaryBones.Num(); At += 3)
		{
			FFootPlacemenLegDefinition& Leg = Control->LegDefinitions.AddDefaulted_GetRef();
			Leg.FKFootBone.BoneName = Desc.SecondaryBones[At];
			Leg.BallBone.BoneName = Desc.SecondaryBones[At + 1];
			Leg.IKFootBone.BoneName = Desc.SecondaryBones[At + 2];
			if (bCurves && Desc.FootContactCurves.IsValidIndex(At / 3))
			{
				Leg.SpeedCurveName = Desc.FootContactCurves[At / 3];
			}
		}
		FFootPlacementPlantSettings& Plant = Control->DefaultPlant;
		Plant.SpeedThreshold = Desc.FootSpeedThreshold;
		Plant.UnplantRadius = Desc.FootUnplantRadius;
		Plant.UnplantAngle = Desc.FootUnplantAngle;
		Plant.ReplantRadiusRatio = Desc.FootReplantRadius;
		Plant.ReplantAngleRatio = Desc.FootReplantAngle;
		Plant.UnalignmentSpeedThreshold = Desc.FootUnalignSpeed;
		Control->DefaultInterpolation.UnplantLinearStiffness = Desc.FootUnplantStiffness;
		Control->StopPlant = Plant;
		Control->StopInterpolation = Control->DefaultInterpolation;
		if (Desc.FootStopUnplantRadius >= 0.f)
		{
			Control->StopPlant.UnplantRadius = Desc.FootStopUnplantRadius;
		}
		if (Desc.FootStopReplantRadius >= 0.f)
		{
			Control->StopPlant.ReplantRadiusRatio = Desc.FootStopReplantRadius;
		}
		if (Desc.FootStopUnplantStiffness >= 0.f)
		{
			Control->StopInterpolation.UnplantLinearStiffness = Desc.FootStopUnplantStiffness;
		}
		Control->bStops = Desc.FootStops.InputIndex == INDEX_NONE && Desc.FootStops.Literal > 0.5f;
		Control->PlantSettings = Control->bStops ? Control->StopPlant : Plant;
		Control->InterpolationSettings = Control->bStops ? Control->StopInterpolation : Control->DefaultInterpolation;
		if (Desc.FootPelvisMaxOffset >= 0.f)
		{
			Control->PelvisSettings.MaxOffset = Desc.FootPelvisMaxOffset;
		}
		if (Desc.FootPelvisStiffness >= 0.f)
		{
			Control->PelvisSettings.LinearStiffness = Desc.FootPelvisStiffness;
		}
		if (Desc.FootMaxPenetration >= 0.f)
		{
			Control->TraceSettings.MaxGroundPenetration = Desc.FootMaxPenetration;
		}
		Control->TraceSettings.bEnabled = Desc.bWorldGeometry;
		Control->Alpha = Desc.Alpha.Literal;
		Control->LODThreshold = Desc.LodThreshold;
		return MoveTemp(Control);
	}

	TUniquePtr<FAnimNode_Base> MakeLegIK(const FAniMantisNodeDesc& Desc, const FAniMantisPreparedGraph& Prepared, const USkeletalMeshComponent* Mesh)
	{
		auto Control = MakeUnique<FAnimNode_LegIK>();
		for (int32 At = 0; At + 1 < Desc.SecondaryBones.Num(); At += 2)
		{
			FAnimLegIKDefinition& Leg = Control->LegsDefinition.AddDefaulted_GetRef();
			Leg.IKFootBone.BoneName = Desc.SecondaryBones[At];
			Leg.FKFootBone.BoneName = Desc.SecondaryBones[At + 1];
			Leg.NumBonesInLimb = 2;
		}
		Control->LODThreshold = Desc.LodThreshold;
		return MoveTemp(Control);
	}

	TUniquePtr<FAnimNode_Base> MakeRigidBody(const FAniMantisNodeDesc& Desc, const FAniMantisPreparedGraph& Prepared, const USkeletalMeshComponent* Mesh)
	{
		// The stock anim-graph physics (immediate mode, the physics asset's simulated bodies): secondary motion and,
		// with a force input and an alpha blended in by gameplay, hit reactions on top of the animation.
		auto Control = MakeUnique<FAnimNode_RigidBody>();
		Control->SimulationSpace = Desc.EffectorSpace == EAniMantisSpace::World ? ESimulationSpace::WorldSpace
			: Desc.EffectorSpace == EAniMantisSpace::Bone ? ESimulationSpace::BaseBoneSpace : ESimulationSpace::ComponentSpace;
		Control->BaseBoneRef.BoneName = Desc.EffectorBone;
		Control->bEnableWorldGeometry = Desc.bWorldGeometry;
#if ENGINE_MAJOR_VERSION > 5 || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 7)
		Control->bUseDefaultAsSimulated = Desc.bSimulateAll;
#else
		if (Desc.bSimulateAll)
		{
			UE_LOG(LogAniMantis, Warning, TEXT("rigid_body simulate_all needs UE 5.7+; only the physics asset's Simulated bodies simulate"));
		}
#endif
		Control->ExternalForce = FVector(Desc.Effector.Literal);
		if (Desc.ResourceIndex != INDEX_NONE && Prepared.ResolvedResources.IsValidIndex(Desc.ResourceIndex))
		{
			Control->OverridePhysicsAsset = Cast<UPhysicsAsset>(Prepared.ResolvedResources[Desc.ResourceIndex]);
		}
		Control->Alpha = Desc.Alpha.Literal;
		Control->LODThreshold = Desc.LodThreshold;
		return MoveTemp(Control);
	}

	TUniquePtr<FAnimNode_Base> MakeTwoBoneIK(const FAniMantisNodeDesc& Desc, const FAniMantisPreparedGraph& Prepared, const USkeletalMeshComponent* Mesh)
	{
		auto Control = MakeUnique<FAnimNode_TwoBoneIK>();
		auto Space = [](const EAniMantisSpace In)
		{
			return In == EAniMantisSpace::World ? BCS_WorldSpace : In == EAniMantisSpace::Component ? BCS_ComponentSpace : BCS_BoneSpace;
		};
		Control->IKBone.BoneName = Desc.Name;
		Control->EffectorLocationSpace = Space(Desc.EffectorSpace);
		Control->EffectorTarget = FBoneSocketTarget(Desc.EffectorBone);
		Control->EffectorLocation = FVector(Desc.Effector.Literal);
		// Without a joint bone the pole is the middle joint itself (bone space, zero offset): the limb keeps bending
		// the way the incoming pose bends it.
		FName JointBone = Desc.JointBone;
		if (JointBone.IsNone() && Mesh && Mesh->GetSkeletalMeshAsset())
		{
			const FReferenceSkeleton& Skeleton = Mesh->GetSkeletalMeshAsset()->GetRefSkeleton();
			const int32 Bone = Skeleton.FindBoneIndex(Desc.Name);
			const int32 Parent = Bone == INDEX_NONE ? INDEX_NONE : Skeleton.GetParentIndex(Bone);
			JointBone = Parent == INDEX_NONE ? NAME_None : Skeleton.GetBoneName(Parent);
		}
		Control->JointTargetLocationSpace = Space(Desc.JointSpace);
		Control->JointTarget = FBoneSocketTarget(JointBone);
		Control->JointTargetLocation = FVector(Desc.JointTarget.Literal);
		Control->bAllowStretching = Desc.bAllowStretch;
		Control->bTakeRotationFromEffectorSpace = Desc.bTakeRotation;
		Control->Alpha = Desc.Alpha.Literal;
		Control->LODThreshold = Desc.LodThreshold;
		return MoveTemp(Control);
	}

	TUniquePtr<FAnimNode_Base> MakeModifyBone(const FAniMantisNodeDesc& Desc, const FAniMantisPreparedGraph& Prepared, const USkeletalMeshComponent* Mesh)
	{
		auto Control = MakeUnique<FAnimNode_ModifyBone>();
		Control->BoneToModify.BoneName = Desc.Name;
		const EBoneModificationMode Mode = Desc.bReplace ? BMM_Replace : BMM_Additive;
		// An absent (or literal zero) channel is left alone: modify_bone touches only what the graph names.
		Control->TranslationMode = Desc.Effector.IsSet() ? Mode : BMM_Ignore;
		Control->RotationMode = Desc.JointTarget.IsSet() ? Mode : BMM_Ignore;
		Control->ScaleMode = Desc.bScale ? Mode : BMM_Ignore;
		const EBoneControlSpace Space = Desc.EffectorSpace == EAniMantisSpace::World ? BCS_WorldSpace
			: Desc.EffectorSpace == EAniMantisSpace::Component ? BCS_ComponentSpace : BCS_BoneSpace;
		Control->ScaleSpace = Space;
		Control->Scale = FVector(Desc.Scale);
		Control->TranslationSpace = Space;
		Control->RotationSpace = Space;
		Control->Translation = FVector(Desc.Effector.Literal);
		Control->Rotation = FRotator(Desc.JointTarget.Literal.X, Desc.JointTarget.Literal.Y, Desc.JointTarget.Literal.Z);
		Control->Alpha = Desc.Alpha.Literal;
		Control->LODThreshold = Desc.LodThreshold;
		return MoveTemp(Control);
	}

	TUniquePtr<FAnimNode_Base> MakeHandIKRetarget(const FAniMantisNodeDesc& Desc, const FAniMantisPreparedGraph& Prepared, const USkeletalMeshComponent* Mesh)
	{
		auto Control = MakeUnique<FAnimNode_HandIKRetargeting>();
		if (Desc.SecondaryBones.Num() == 4)
		{
			Control->RightHandFK.BoneName = Desc.SecondaryBones[0];
			Control->LeftHandFK.BoneName = Desc.SecondaryBones[1];
			Control->RightHandIK.BoneName = Desc.SecondaryBones[2];
			Control->LeftHandIK.BoneName = Desc.SecondaryBones[3];
		}
		for (const FName Bone : Desc.Bones)
		{
			Control->IKBonesToMove.AddDefaulted_GetRef().BoneName = Bone;
		}
		Control->HandFKWeight = Desc.X.Literal;
		Control->Alpha = Desc.Alpha.Literal;
		Control->LODThreshold = Desc.LodThreshold;
		return MoveTemp(Control);
	}

	TUniquePtr<FAnimNode_Base> MakeCopyBone(const FAniMantisNodeDesc& Desc, const FAniMantisPreparedGraph& Prepared, const USkeletalMeshComponent* Mesh)
	{
		auto Control = MakeUnique<FAnimNode_CopyBone>();
		Control->SourceBone.BoneName = Desc.EffectorBone;
		Control->TargetBone.BoneName = Desc.Name;
		Control->bCopyTranslation = true;
		Control->bCopyRotation = true;
		Control->bCopyScale = false;
		Control->ControlSpace = BCS_ComponentSpace;
		Control->Alpha = Desc.Alpha.Literal;
		Control->LODThreshold = Desc.LodThreshold;
		return MoveTemp(Control);
	}

	TUniquePtr<FAnimNode_Base> MakeOrientationWarp(const FAniMantisNodeDesc& Desc, const FAniMantisPreparedGraph& Prepared, const USkeletalMeshComponent* Mesh)
	{
		auto Control = MakeUnique<FAnimNode_OrientationWarping>();
		Control->Mode = Desc.bGraphMode ? EWarpingEvaluationMode::Graph : EWarpingEvaluationMode::Manual;
		(Desc.bGraphMode ? Control->LocomotionAngle : Control->OrientationAngle) = Desc.X.Literal;
		for (const FName Bone : Desc.Bones)
		{
			Control->SpineBones.AddDefaulted_GetRef().BoneName = Bone;
		}
		Control->IKFootRootBone.BoneName = Desc.Name;
		for (const FName Bone : Desc.SecondaryBones)
		{
			Control->IKFootBones.AddDefaulted_GetRef().BoneName = Bone;
		}
		if (Desc.WarpMinSpeed >= 0.f)
		{
			Control->MinRootMotionSpeedThreshold = Desc.WarpMinSpeed;
		}
		if (Desc.WarpDistributedAlpha >= 0.f)
		{
			Control->DistributedBoneOrientationAlpha = Desc.WarpDistributedAlpha;
		}
		if (Desc.WarpInterp >= 0.f)
		{
			Control->RotationInterpSpeed = Desc.WarpInterp;
		}
		Control->Alpha = Desc.Alpha.Literal;
		Control->LODThreshold = Desc.LodThreshold;
		return MoveTemp(Control);
	}

	TUniquePtr<FAnimNode_Base> MakeWrappedControl(const FAniMantisNodeDesc& Desc, const FAniMantisPreparedGraph& Prepared, const USkeletalMeshComponent* Mesh,
		const TCHAR*& OutStruct)
	{
		switch (Desc.Kind)
		{
		case EAniMantisNodeKind::StrideWarp: OutStruct = TEXT("/Script/AnimationWarpingRuntime.AnimNode_StrideWarping"); return MakeStrideWarp(Desc, Prepared, Mesh);
		case EAniMantisNodeKind::LegIK: OutStruct = TEXT("/Script/AnimGraphRuntime.AnimNode_LegIK"); return MakeLegIK(Desc, Prepared, Mesh);
		case EAniMantisNodeKind::FootPlacement: OutStruct = TEXT("/Script/AnimationWarpingRuntime.AnimNode_FootPlacement"); return MakeFootPlacement(Desc, Prepared, Mesh);
		case EAniMantisNodeKind::RigidBody: OutStruct = TEXT("/Script/AnimGraphRuntime.AnimNode_RigidBody"); return MakeRigidBody(Desc, Prepared, Mesh);
		case EAniMantisNodeKind::TwoBoneIK: OutStruct = TEXT("/Script/AnimGraphRuntime.AnimNode_TwoBoneIK"); return MakeTwoBoneIK(Desc, Prepared, Mesh);
		case EAniMantisNodeKind::ModifyBone: OutStruct = TEXT("/Script/AnimGraphRuntime.AnimNode_ModifyBone"); return MakeModifyBone(Desc, Prepared, Mesh);
		case EAniMantisNodeKind::CopyBone: OutStruct = TEXT("/Script/AnimGraphRuntime.AnimNode_CopyBone"); return MakeCopyBone(Desc, Prepared, Mesh);
		case EAniMantisNodeKind::HandIKRetarget: OutStruct = TEXT("/Script/AnimGraphRuntime.AnimNode_HandIKRetargeting"); return MakeHandIKRetarget(Desc, Prepared, Mesh);
		case EAniMantisNodeKind::OrientationWarp: OutStruct = TEXT("/Script/AnimationWarpingRuntime.AnimNode_OrientationWarping"); return MakeOrientationWarp(Desc, Prepared, Mesh);
		default: OutStruct = nullptr; return nullptr;
		}
	}
}

bool FAniMantisGraphInstance::Build(const FAniMantisPreparedGraph& Prepared, USkeletalMeshComponent* Mesh, const FAniMantisDefinition* Host, const FString& InCarryPrefix)
{
	using namespace AniMantisGraphPrivate;
	const FAniMantisDefinition& Def = Prepared.Definition.Get();
	if (!Def.Nodes.IsValidIndex(Def.OutputNode) || Prepared.ResolvedResources.Num() != Def.Resources.Num())
	{
		return BuildFailed(Def, __LINE__);
	}
	BuiltResources = Prepared.ResolvedResources;
	// A layer graph reads its host's inputs by id.
	TArray<int32> BuiltHostInputMap;
	if (Host)
	{
		int32 Missing = INDEX_NONE;
		if (!MapLayerInputs(*Host, Def, BuiltHostInputMap, Missing))
		{
			UE_LOG(LogAniMantis, Error, TEXT("layer graph %s: input '%s' is not an input of %s"), *Def.SourcePath, *Def.Inputs[Missing].Id.ToString(), *Host->SourcePath);
			return BuildFailed(Def, __LINE__);
		}
	}
	for (const FAniMantisNodeDesc& Desc : Def.Nodes)
	{
		if (!ValidDesc(Def, Desc, Prepared.ResolvedResources.Num()))
		{
			return BuildFailed(Def, __LINE__);
		}
	}

	TArray<TUniquePtr<FAnimNode_Base>> Built;
	Built.Reserve(Def.Nodes.Num());
	TArray<FAniMantisNode_StateMachine*> BuiltMachines;
	BuiltMachines.SetNumZeroed(Def.Machines.Num());
	TArray<int32> BuiltRigs;
	TArray<TUniquePtr<FAnimNode_Base>> BuiltAux;
	TArray<TPair<FAniMantisNode_SpaceWrap*, FAnimNode_Base*>> WrapControls;
	TArray<TPair<int32, FAnimNode_Base*>> BuiltMatchers;
	TArray<TPair<int32, FAniMantisNode_OffsetRoot*>> BuiltOffsetRoots;
	TArray<TPair<int32, FAniMantisNode_BlendStack*>> BuiltBlendStacks;
	TMap<int32, float*> BuiltMatchBlendTimes;
	TMap<int32, TArray<UPoseSearchDatabase*>> BuiltMatchDatabases;
	TMap<int32, FAniMantisMatchSearch> BuiltMatchSearch;
	TObjectPtr<UAniMantisFoldedData> BuiltFolded;
	TMap<int32, TSharedPtr<const TArray<FVector2f>>> BuiltDistanceTables;
	TArray<int32> BuiltTurnCurveNodes;
	// Slot names this graph plays montages in (its slots and their SlotAliases), and node index -> alias slot node.
	TArray<FName> BuiltSlotNames;
	TMap<int32, TArray<FAniMantisNode_Slot*>> BuiltSlotAliases;
	// Every heap node that is not a Nodes entry, with the struct that reports its object references to GC.
	TArray<TPair<const UScriptStruct*, FAnimNode_Base*>> BuiltReflectedAux;
	auto AddAux = [&BuiltAux, &BuiltReflectedAux](TUniquePtr<FAnimNode_Base> Node, const TCHAR* StructPath)
	{
		const UScriptStruct* Struct = FindStruct(StructPath);
		BuiltReflectedAux.Add({Struct, Node.Get()});
		BuiltAux.Add(MoveTemp(Node));
		return Struct != nullptr;
	};
	TArray<TUniquePtr<FAniMantisMatcherFolded>> BuiltFoldedValues;
	TArray<float*> BuiltRigAlphas;
	// clip_* attributes: one clip graph per sample graph of the stack (the stock count: max blends + 1, the stored pose's).
	TMap<int32, TUniquePtr<FAniMantisClipGraphParams>> BuiltClipParams;
	auto BuildClipGraphs = [&BuiltAux, &BuiltClipParams](const FAniMantisNodeDesc& Desc, const int32 NodeIndex, FAnimNode_BlendStack_Standalone& Stack)
	{
		if (!Desc.HasClipGraph())
		{
			return;
		}
		TUniquePtr<FAniMantisClipGraphParams> Params = MakeUnique<FAniMantisClipGraphParams>();
		const int32 Count = Stack.GetMaxActiveBlends() + 1;
		Stack.PerSampleGraphPoseLinks.SetNum(Count);
		for (int32 Sample = 0; Sample < Count; ++Sample)
		{
			auto Graph = MakeUnique<FAniMantisNode_ClipGraph>();
			Graph->Setup(Desc, &Stack, Sample, Params.Get());
			Stack.PerSampleGraphPoseLinks[Sample].SetLinkNode(Graph.Get());
			// The steering and warping nodes' asset pointers are the players' clips (reported through the stack).
			BuiltAux.Add(MoveTemp(Graph));
		}
		BuiltClipParams.Add(NodeIndex, MoveTemp(Params));
	};
	for (int32 Index = 0; Index < Def.Nodes.Num(); ++Index)
	{
		const FAniMantisNodeDesc& Desc = Def.Nodes[Index];
		UObject* Resource = Def.Resources.IsValidIndex(Desc.ResourceIndex) ? Prepared.ResolvedResources[Desc.ResourceIndex] : nullptr;
		switch (Desc.Kind)
		{
		case EAniMantisNodeKind::ClipPlayer:
		{
			auto Node = MakeUnique<FAniMantisNode_ClipPlayer>();
			for (const int32 ClipIndex : Desc.ExtraResources)
			{
				UAnimSequence* Clip = Def.Resources.IsValidIndex(ClipIndex) ? Cast<UAnimSequence>(Prepared.ResolvedResources[ClipIndex]) : nullptr;
				if (!Clip)
				{
					return BuildFailed(Def, __LINE__);
				}
				FAniMantisNode_ClipPlayer::FClip& Entry = Node->Clips.AddDefaulted_GetRef();
				Entry.Sequence = Clip;
				if (Desc.bClipTarget || Desc.bClipAdvance)
				{
					Entry.Distances = DistanceTable(*Clip, Desc.Name);
				}
				const float Length = Clip->GetPlayLength();
				if (Desc.bClipSpeed && Length > KINDA_SMALL_NUMBER)
				{
					Entry.RootSpeed = Clip->ExtractRootMotionFromRange(0.f, Length, FAnimExtractContext()).GetTranslation().Size2D() / Length;
				}
			}
			if (Node->Clips.IsEmpty() || !Node->SetSequence(Node->Clips[0].Sequence) || !Node->SetLoopAnimation(Desc.bLoop)
				|| !Node->SetPlayRate(Desc.PlayRate.Literal) || !Node->SetStartPosition(FMath::Max(0.f, Desc.StartAt.Literal)))
			{
				return BuildFailed(Def, __LINE__);
			}
			if (!Desc.SyncGroup.IsNone())
			{
				Node->SetGroupName(Desc.SyncGroup);
				Node->SetGroupMethod(EAnimSyncMethod::SyncGroup);
				Node->SetGroupRole(static_cast<EAnimGroupRole::Type>(Desc.SyncRole));
			}
			Node->Pick = Desc.X.Literal;
			Node->Target = Desc.Y.Literal;
			Node->Advance = Desc.Alpha.Literal;
			Node->Speed = Desc.Speed.Literal;
			Node->BasePlayRate = Desc.PlayRate.Literal;
			Node->Start = Desc.StartAt.Literal;
			Node->RepickBlend = Desc.RepickBlend;
			Node->PlayRateClamp = Desc.PlayRateClamp;
			Node->bTarget = Desc.bClipTarget;
			Node->bAdvance = Desc.bClipAdvance;
			Node->bSpeed = Desc.bClipSpeed;
			Node->bRepick = Desc.bRepick;
			// Turn in place picks its turn clip like any other: its curves consume the root yaw offset.
			for (const FAniMantisNode_ClipPlayer::FClip& Clip : Node->Clips)
			{
				if (Clip.Sequence->HasCurveData(FName(TEXT("TurnYawWeight")), false) || Clip.Sequence->HasCurveData(FName(TEXT("RemainingTurnYaw")), false))
				{
					BuiltTurnCurveNodes.Add(Index);
					break;
				}
			}
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::Sequence:
		{
			UAnimSequence* Asset = Cast<UAnimSequence>(Resource);
			if (!Asset)
			{
				return BuildFailed(Def, __LINE__);
			}
			auto Node = MakeUnique<FAnimNode_SequencePlayer_Standalone>();
			if (!Node->SetSequence(Asset) || !Node->SetLoopAnimation(Desc.bLoop) || !Node->SetPlayRate(Desc.PlayRate.Literal)
				|| !Node->SetStartPosition(Desc.StartPosition))
			{
				return BuildFailed(Def, __LINE__);
			}
			if (!Desc.SyncGroup.IsNone())
			{
				Node->SetGroupName(Desc.SyncGroup);
				Node->SetGroupMethod(EAnimSyncMethod::SyncGroup);
				Node->SetGroupRole(static_cast<EAnimGroupRole::Type>(Desc.SyncRole));
			}
			if (Desc.bDistanceMatched)
			{
				// Distance matching: the time follows the distance input through the clip's curve.
				Node->SetPlayRate(0.f);
				BuiltDistanceTables.Add(Index, DistanceTable(*Asset, Desc.Name));
			}
			// Turn in place reads only the clips that carry the turn curves.
			static const FName TurnYawWeightCurve(TEXT("TurnYawWeight"));
			static const FName RemainingTurnYawCurve(TEXT("RemainingTurnYaw"));
			if (Asset->HasCurveData(TurnYawWeightCurve, false) || Asset->HasCurveData(RemainingTurnYawCurve, false))
			{
				BuiltTurnCurveNodes.Add(Index);
			}
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::BlendSpace:
		{
			UBlendSpace* Asset = Cast<UBlendSpace>(Resource);
			if (!Asset)
			{
				return BuildFailed(Def, __LINE__);
			}
			auto Node = MakeUnique<FAnimNode_BlendSpacePlayer_Standalone>();
			if (!Node->SetBlendSpace(Asset) || !Node->SetLoop(Desc.bLoop) || !Node->SetPlayRate(Desc.PlayRate.Literal) || !Node->SetPosition(FVector(Desc.X.Literal, Desc.Y.Literal, 0.f)))
			{
				return BuildFailed(Def, __LINE__);
			}
			if (!Desc.SyncGroup.IsNone())
			{
				Node->SetGroupName(Desc.SyncGroup);
				Node->SetGroupMethod(EAnimSyncMethod::SyncGroup);
				Node->SetGroupRole(static_cast<EAnimGroupRole::Type>(Desc.SyncRole));
			}
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::Blend2:
			Built.Add(MakeUnique<FAnimNode_TwoWayBlend>());
			break;
		case EAniMantisNodeKind::StateMachine:
		{
			auto Node = MakeUnique<FAniMantisNode_StateMachine>();
			BuiltMachines[Desc.MachineIndex] = Node.Get();
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::Slot:
		{
			auto Node = MakeUnique<FAniMantisNode_Slot>();
			Node->SlotName = Desc.Name;
			BuiltSlotNames.AddUnique(Desc.Name);
			// SlotAliases (project settings): montage slots this graph lacks play in this slot. Each alias is another stock
			// slot chained right under this one (by alias name, for a stable order), so montages in any of them show here
			// (this slot's own on top).
			TArray<FName> AliasNames;
			for (const TPair<FName, FName>& Alias : GetDefault<UAniMantisSettings>()->SlotAliases)
			{
				const bool bGraphHasIt = Def.Nodes.ContainsByPredicate([&Alias](const FAniMantisNodeDesc& Other)
				{
					return Other.Kind == EAniMantisNodeKind::Slot && Other.Name == Alias.Key;
				});
				if (Alias.Value == Desc.Name && !Alias.Key.IsNone() && !bGraphHasIt && !BuiltSlotNames.Contains(Alias.Key))
				{
					AliasNames.AddUnique(Alias.Key);
				}
			}
			AliasNames.Sort(FNameLexicalLess());
			for (const FName AliasName : AliasNames)
			{
				auto AliasNode = MakeUnique<FAniMantisNode_Slot>();
				AliasNode->SlotName = AliasName;
				BuiltSlotAliases.FindOrAdd(Built.Num()).Add(AliasNode.Get());
				BuiltSlotNames.Add(AliasName);
				AddAux(MoveTemp(AliasNode), TEXT("/Script/AnimGraphRuntime.AnimNode_Slot"));
			}
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::Layered:
		{
			auto Node = MakeUnique<FAnimNode_LayeredBoneBlend>();
			Node->BlendPoses.AddDefaulted(1);
			Node->BlendWeights.Add(Desc.Alpha.Literal);
			if (!Desc.BlendMask.IsNone())
			{
				USkeleton* Skeleton = Mesh && Mesh->GetSkeletalMeshAsset() ? Mesh->GetSkeletalMeshAsset()->GetSkeleton() : nullptr;
				UBlendProfile* Mask = Skeleton ? Skeleton->GetBlendProfile(Desc.BlendMask) : nullptr;
				if (!Mask)
				{
					UE_LOG(LogAniMantis, Error, TEXT("layered %s: no blend mask '%s' on the mesh's skeleton"), *Desc.Id.ToString(), *Desc.BlendMask.ToString());
					return BuildFailed(Def, __LINE__);
				}
				Node->BlendMode = ELayeredBoneBlendMode::BlendMask;
				Node->BlendMasks.Add(Mask);
			}
			else
			{
				FInputBlendPose& Layer = Node->LayerSetup.AddDefaulted_GetRef();
				for (const FName Bone : Desc.Bones)
				{
					FBranchFilter& Filter = Layer.BranchFilters.AddDefaulted_GetRef();
					Filter.BoneName = Bone;
					Filter.BlendDepth = Desc.BlendDepth;
				}
			}
			Node->bMeshSpaceRotationBlend = Desc.bMeshSpaceRotation;
			Node->LODThreshold = Desc.LodThreshold;
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::Additive:
		{
			auto Node = MakeUnique<FAnimNode_ApplyAdditive>();
			Node->Alpha = Desc.Alpha.Literal;
			Node->LODThreshold = Desc.LodThreshold;
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::AimOffset:
		{
			UBlendSpace* Asset = Cast<UBlendSpace>(Resource);
			if (!Asset)
			{
				return BuildFailed(Def, __LINE__);
			}
			auto Node = MakeUnique<FAniMantisNode_AimOffset>();
			Node->SetBlendSpace(Asset);
			Node->SetLoop(true);
			Node->SetPosition(FVector(Desc.X.Literal, Desc.Y.Literal, 0.f));
			Node->Alpha = Desc.Alpha.Literal;
			Node->LodThreshold = Desc.LodThreshold;
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::Inertialize:
		{
			if (Desc.InertialKind == EAniMantisInertialKind::Stock)
			{
				// The stock node (an AnimBlueprint's Inertialization: quintic decay of the pose difference).
				// It reads its node index for tracing: give it folded node data, as the matcher.
				auto Stock = MakeUnique<FAnimNode_Inertialization>();
				if (!BuiltFolded)
				{
					BuiltFolded = NewObject<UAniMantisFoldedData>(GetTransientPackage());
				}
				FString Why;
				if (!BuiltFolded->Attach(*Stock, *FAnimNode_Inertialization::StaticStruct(), UAniMantisFoldedData::FValues(), Why))
				{
					UE_LOG(LogAniMantis, Error, TEXT("inertialize %s: %s"), *Desc.Id.ToString(), *Why);
					return BuildFailed(Def, __LINE__);
				}
				Built.Add(MoveTemp(Stock));
				break;
			}
			auto Node = MakeUnique<FAniMantisNode_Inertialize>();
			Node->bExtrapolate = Desc.InertialKind == EAniMantisInertialKind::Dead;
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::ControlRig:
		{
			UClass* RigClass = Cast<UClass>(Resource);
			if (!RigClass || !RigClass->IsChildOf(UControlRig::StaticClass()))
			{
				return BuildFailed(Def, __LINE__);
			}
			auto Node = MakeUnique<FAnimNode_ControlRig>();
#if ENGINE_MAJOR_VERSION > 5 || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 9)
			Node->SetControlRigAssetReference(FControlRigAssetStrongReference(TSubclassOf<UControlRig>(RigClass)));
#else
			Node->SetControlRigClass(RigClass);
#endif
			float* AlphaPtr = ControlRigMember<float>(*Node, TEXT("Alpha"));
			int32* LodPtr = ControlRigMember<int32>(*Node, TEXT("LODThreshold"));
			if (!AlphaPtr || !LodPtr || !ControlRigMember<FPoseLink>(*Node, TEXT("Source")))
			{
				return BuildFailed(Def, __LINE__);
			}
			*AlphaPtr = Desc.Alpha.Literal;
			*LodPtr = Desc.LodThreshold;
			BuiltRigs.Add(Index);
			BuiltRigAlphas.Add(AlphaPtr);
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::LookAt:
		{
			auto Node = MakeUnique<FAniMantisNode_LookAt>();
			Node->BoneNames = Desc.Bones;
			Node->Alpha = Desc.Alpha.Literal;
			Node->BlendSeconds = Desc.LookAtBlend;
			Node->Yaw = Desc.X.Literal;
			Node->Pitch = Desc.Y.Literal;
			Node->Limit = Desc.Limit;
			Node->LodThreshold = Desc.LodThreshold;
			static const FVector Axes[] = {FVector(0.0, 1.0, 0.0), FVector(1.0, 0.0, 0.0), FVector(0.0, -1.0, 0.0), FVector(-1.0, 0.0, 0.0)};
			Node->Forward = Axes[FMath::Min<int32>(Desc.ForwardAxis, 3)];
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::AimWeapon:
		{
			auto Node = MakeUnique<FAniMantisNode_AimWeapon>();
			Node->BoneName = Desc.Name;
			Node->ChainNames = Desc.Bones;
			Node->Limit = Desc.Limit;
			Node->bTargetInWorld = Desc.EffectorSpace != EAniMantisSpace::Component;
			Node->Alpha = Desc.Alpha.Literal;
			Node->LodThreshold = Desc.LodThreshold;
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::SteadyBone:
		{
			auto Node = MakeUnique<FAniMantisNode_SteadyBone>();
			Node->BoneName = Desc.Name;
			Node->Settings.HalfLife = Desc.SteadyHalfLife;
			Node->Settings.Range = Desc.SteadyRange;
			Node->Settings.Amount = Desc.SteadyAmount.Literal;
			Node->Settings.SideAmount = Desc.SteadySide.Literal;
			Node->Settings.Height = Desc.SteadyHeight.Literal;
			Node->Settings.HeightAlpha = Desc.SteadyHeightAlpha.Literal;
			Node->Alpha = Desc.Alpha.Literal;
			Node->LodThreshold = Desc.LodThreshold;
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::Cache:
			Built.Add(MakeUnique<FAniMantisNode_Cache>());
			break;
		case EAniMantisNodeKind::Layer:
		{
			auto Node = MakeUnique<FAniMantisNode_Layer>();
			Node->BlendTime = Desc.BlendTime;
			Node->Path = InCarryPrefix.IsEmpty() ? Desc.Id.ToString() : InCarryPrefix + TEXT(".") + Desc.Id.ToString();
			Node->PathName = FName(*Node->Path);
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::InputPose:
			Built.Add(MakeUnique<FAniMantisNode_InputPose>());
			break;
		case EAniMantisNodeKind::Mirror:
		{
			auto Node = MakeUnique<FAnimNode_Mirror_Standalone>();
			Node->SetMirrorDataTable(Cast<UMirrorDataTable>(Resource));
			Node->SetMirror(Desc.X.Literal > 0.5f);
			Node->SetBlendTimeOnMirrorStateChange(Desc.BlendTime);
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::RotateRoot:
		{
			auto Node = MakeUnique<FAnimNode_RotateRootBone>();
			Node->Yaw = Desc.X.Literal;
			Node->Pitch = Desc.Y.Literal;
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::StrideWarp:
		case EAniMantisNodeKind::LegIK:
		case EAniMantisNodeKind::FootPlacement:
		case EAniMantisNodeKind::RigidBody:
		case EAniMantisNodeKind::TwoBoneIK:
		case EAniMantisNodeKind::ModifyBone:
		case EAniMantisNodeKind::CopyBone:
		case EAniMantisNodeKind::HandIKRetarget:
		case EAniMantisNodeKind::OrientationWarp:
		{
			// A stock component-space control in a local->component->local wrap (one Make<Kind> function per kind).
			const TCHAR* ControlStruct = nullptr;
			TUniquePtr<FAnimNode_Base> Control = MakeWrappedControl(Desc, Prepared, Mesh, ControlStruct);
			if (!Control)
			{
				return BuildFailed(Def, __LINE__);
			}
			if (!Desc.AlphaCurve.IsNone())
			{
				// Every wrapped kind is a stock skeletal control: its own curve alpha (read from the anim instance's curves).
				FAnimNode_SkeletalControlBase* Skeletal = static_cast<FAnimNode_SkeletalControlBase*>(Control.Get());
				Skeletal->AlphaInputType = EAnimAlphaInputType::Curve;
				Skeletal->AlphaCurveName = Desc.AlphaCurve;
				Skeletal->AlphaScaleBiasClamp.Scale = Desc.AlphaScaleBias.X;
				Skeletal->AlphaScaleBiasClamp.Bias = Desc.AlphaScaleBias.Y;
				// Clamped to 0..1: a curve with a large scale works as a switch.
				Skeletal->AlphaScaleBiasClamp.bClampResult = true;
			}
			auto Wrap = MakeUnique<FAniMantisNode_SpaceWrap>();
			WrapControls.Add({Wrap.Get(), Control.Get()});
			if (!AddAux(MoveTemp(Control), ControlStruct))
			{
				return BuildFailed(Def, __LINE__);
			}
			Built.Add(MoveTemp(Wrap));
			break;
		}
		case EAniMantisNodeKind::MotionMatching:
		{
			// History collector (generates the trajectory from the pawn's movement) over the matcher, as in the
			// tutorial AnimBlueprints: Pose History -> Motion Matching.
			TArray<UPoseSearchDatabase*> Databases;
			Databases.Add(Cast<UPoseSearchDatabase>(Resource));
			for (const int32 Extra : Desc.ExtraResources)
			{
				Databases.Add(Cast<UPoseSearchDatabase>(Prepared.ResolvedResources[Extra]));
			}
			if (Databases.Contains(nullptr))
			{
				return BuildFailed(Def, __LINE__);
			}
			auto Matcher = MakeUnique<FAnimNode_MotionMatching>();
			// With database_input one database (or one set) is searched at a time (the input picks it); with
			// database_mask none until the first update sets the mask; else all of them.
			if (!Desc.DatabaseMask.IsEmpty())
			{
				Matcher->SetDatabasesToSearch(TArray<UPoseSearchDatabase*>(), EPoseSearchInterruptMode::DoNotInterrupt);
			}
			else if (Desc.X.InputIndex != INDEX_NONE)
			{
				Matcher->SetDatabasesToSearch(AniMantisGraphPrivate::DatabaseSet(Desc, Databases, 0), EPoseSearchInterruptMode::DoNotInterrupt);
			}
			else
			{
				Matcher->SetDatabasesToSearch(Databases, EPoseSearchInterruptMode::DoNotInterrupt);
			}
			BuiltMatchers.Add({Index, Matcher.Get()});
			BuiltMatchDatabases.Add(Index, Databases);
			// BlendTime is a reflected member in every build (private in some engine versions).
			float* BlendTime = ReflectedMember<float>(Matcher.Get(), TEXT("/Script/PoseSearch.AnimNode_MotionMatching"), TEXT("BlendTime"));
			if (!BlendTime)
			{
				return BuildFailed(Def, __LINE__);
			}
			*BlendTime = Desc.BlendTime;
			BuiltMatchBlendTimes.Add(Index, BlendTime);
			// The rest of the stock settings (M2), private too: set through reflection here, never per update. None of
			// them is folded AnimBlueprint data (FoldProperty), so the folded layout below does not change.
			UBlendProfile* MatchProfile = nullptr;
			if (!Desc.MatchBlendProfile.IsNone())
			{
				USkeleton* Skeleton = Mesh && Mesh->GetSkeletalMeshAsset() ? Mesh->GetSkeletalMeshAsset()->GetSkeleton() : nullptr;
				MatchProfile = Skeleton ? Skeleton->GetBlendProfile(Desc.MatchBlendProfile) : nullptr;
				if (!MatchProfile)
				{
					UE_LOG(LogAniMantis, Error, TEXT("motion_matching %s: no blend profile '%s' on the mesh's skeleton"), *Desc.Id.ToString(), *Desc.MatchBlendProfile.ToString());
					return BuildFailed(Def, __LINE__);
				}
			}
			const bool bSettings = SetMatcherMember(Matcher.Get(), TEXT("PoseJumpThresholdTime"), FFloatInterval(Desc.PoseJumpWindow.X, Desc.PoseJumpWindow.Y))
				&& SetMatcherMember(Matcher.Get(), TEXT("PoseReselectHistory"), Desc.ReselectHistory)
				&& SetMatcherMember(Matcher.Get(), TEXT("SearchThrottleTime"), Desc.SearchThrottle)
				&& SetMatcherMember(Matcher.Get(), TEXT("PlayRate"), FFloatInterval(Desc.PlayRateRange.X, Desc.PlayRateRange.Y))
				&& SetMatcherMember(Matcher.Get(), TEXT("BlendProfile"), TObjectPtr<UBlendProfile>(MatchProfile))
				&& SetMatcherBool(Matcher.Get(), TEXT("bUseInertialBlend"), Desc.bInertialBlend)
				&& SetMatcherBool(Matcher.Get(), TEXT("bResetOnBecomingRelevant"), Desc.bResetOnRelevant)
				&& SetMatcherBool(Matcher.Get(), TEXT("bShouldSearch"), Desc.Search.Literal > 0.5f);
			if (!bSettings)
			{
				UE_LOG(LogAniMantis, Error, TEXT("motion_matching %s: the stock matcher lacks a setting AniMantis sets (engine %d.%d)"), *Desc.Id.ToString(), ENGINE_MAJOR_VERSION, ENGINE_MINOR_VERSION);
				return BuildFailed(Def, __LINE__);
			}
			if (!ApplyBlendSettings(Matcher.Get(), Desc))
			{
				return BuildFailed(Def, __LINE__);
			}
			FAniMantisMatchSearch Search;
			const TPair<const FBoolProperty*, void*> Flag = MatcherBool(Matcher.Get(), TEXT("bShouldSearch"));
			Search.Property = Flag.Key;
			Search.Flag = Flag.Value;
			if (Desc.Search.InputIndex != INDEX_NONE)
			{
				BuiltMatchSearch.Add(Index, Search);
			}
#if ENGINE_MAJOR_VERSION > 5 || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 8)
			// Interaction warping (5.8; the compiler refuses warp attributes on older engines).
			if (Desc.bWarp && !(SetMatcherBool(Matcher.Get(), TEXT("bEnableWarp"), true)
				&& SetMatcherMember(Matcher.Get(), TEXT("WarpingTranslationRatio"), Desc.WarpTranslation)
				&& SetMatcherMember(Matcher.Get(), TEXT("WarpingRotationRatio"), Desc.WarpRotation)))
			{
				return BuildFailed(Def, __LINE__);
			}
#endif
			// The matcher reads sync and blend space settings as folded AnimBlueprint data (GET_ANIM_NODE_DATA), which a
			// cooked build has only inside an AnimBlueprint: give it folded data of its own.
			if (!AttachMatcherFolded(*Matcher, BuiltFolded, BuiltFoldedValues))
			{
				return BuildFailed(Def, __LINE__);
			}
			BuildClipGraphs(Desc, Index, *Matcher);
			auto Collector = MakeUnique<FAnimNode_PoseSearchHistoryCollector>();
			// trajectory="path": AniMantis writes the trajectory (Trajectory pin) every update instead (M3).
			Collector->bGenerateTrajectory = Desc.Trajectory == EAniMantisTrajectorySource::Movement;
			Collector->TrajectoryPredictionCount = Desc.PredictionSamples;
			Collector->PredictionSamplingInterval = Desc.PredictionInterval;
			Collector->TrajectoryData.MaxControllerYawRate = Desc.ControllerYawRate;
			Collector->TrajectoryHistoryCount = Desc.HistorySamples;
			for (const FName Bone : Desc.HistoryBones)
			{
				Collector->CollectedBones.AddDefaulted_GetRef().BoneName = Bone;
			}
			Collector->CollectedCurves = Desc.HistoryCurves;
			if (Desc.HistoryInterval >= 0.f)
			{
				Collector->SamplingInterval = Desc.HistoryInterval;
			}
			Collector->Source.SetLinkNode(Matcher.Get());
			if (Desc.bOffsetRoot)
			{
				// The offset root under the history (FAniMantisNode_OffsetRoot): the history records the offset root, so the
				// query sees the mesh still to turn. No object references: not a reflected aux node.
				auto Offset = MakeUnique<FAniMantisNode_OffsetRoot>();
				Offset->Source.SetLinkNode(Matcher.Get());
				Offset->Hold = Desc.Alpha.Literal;
				Offset->Release = Desc.Y.Literal;
				Offset->HalfLife = Desc.OffsetRootHalfLife;
				Offset->HoldHalfLife = Desc.OffsetRootHoldHalfLife;
				Offset->TranslationHalfLife = Desc.OffsetRootTranslationHalfLife;
				Offset->TranslationHoldHalfLife = Desc.OffsetRootTranslationHoldHalfLife;
				Offset->MaxTranslation = Desc.OffsetRootMaxTranslation;
				Offset->MaxYaw = Desc.OffsetRootMaxYaw;
				Collector->Source.SetLinkNode(Offset.Get());
				BuiltOffsetRoots.Add({Index, Offset.Get()});
				BuiltAux.Add(MoveTemp(Offset));
			}
			if (!AddAux(MoveTemp(Matcher), TEXT("/Script/PoseSearch.AnimNode_MotionMatching")))
			{
				return BuildFailed(Def, __LINE__);
			}
			Built.Add(MoveTemp(Collector));
			break;
		}
		case EAniMantisNodeKind::BlendStack:
		{
			// History collector over the game-fed stack (and the offset root between them), as motion_matching's.
			auto Stack = MakeUnique<FAniMantisNode_BlendStack>();
			Stack->MirrorTable = Cast<UMirrorDataTable>(Resource);
			Stack->SetMaxActiveBlends(Desc.BlendStackMaxBlends);
			Stack->BlendOption = static_cast<EAlphaBlendOption>(Desc.BlendStackOption);
			Stack->bShouldFilterNotifies = true;
			if (!ApplyBlendSettings(Stack.Get(), Desc))
			{
				return BuildFailed(Def, __LINE__);
			}
			Stack->bPlayRateBound = Desc.PlayRate.InputIndex != INDEX_NONE;
			Stack->PlayRate = Desc.PlayRate.InputIndex != INDEX_NONE ? 1.f : Desc.PlayRate.Literal;
			Stack->bPlayRateBound |= !FMath::IsNearlyEqual(Stack->PlayRate, 1.f);
			BuildClipGraphs(Desc, Index, *Stack);
			auto Collector = MakeUnique<FAnimNode_PoseSearchHistoryCollector>();
			Collector->bGenerateTrajectory = Desc.Trajectory == EAniMantisTrajectorySource::Movement;
			Collector->TrajectoryPredictionCount = Desc.PredictionSamples;
			Collector->PredictionSamplingInterval = Desc.PredictionInterval;
			Collector->TrajectoryData.MaxControllerYawRate = Desc.ControllerYawRate;
			Collector->TrajectoryHistoryCount = Desc.HistorySamples;
			for (const FName Bone : Desc.HistoryBones)
			{
				Collector->CollectedBones.AddDefaulted_GetRef().BoneName = Bone;
			}
			Collector->CollectedCurves = Desc.HistoryCurves;
			if (Desc.HistoryInterval >= 0.f)
			{
				Collector->SamplingInterval = Desc.HistoryInterval;
			}
			Collector->Source.SetLinkNode(Stack.Get());
			if (Desc.bOffsetRoot)
			{
				auto Offset = MakeUnique<FAniMantisNode_OffsetRoot>();
				Offset->Source.SetLinkNode(Stack.Get());
				Offset->Hold = Desc.Alpha.Literal;
				Offset->Release = Desc.Y.Literal;
				Offset->HalfLife = Desc.OffsetRootHalfLife;
				Offset->HoldHalfLife = Desc.OffsetRootHoldHalfLife;
				Offset->TranslationHalfLife = Desc.OffsetRootTranslationHalfLife;
				Offset->TranslationHoldHalfLife = Desc.OffsetRootTranslationHoldHalfLife;
				Offset->MaxTranslation = Desc.OffsetRootMaxTranslation;
				Offset->MaxYaw = Desc.OffsetRootMaxYaw;
				Collector->Source.SetLinkNode(Offset.Get());
				BuiltOffsetRoots.Add({Index, Offset.Get()});
				BuiltAux.Add(MoveTemp(Offset));
			}
			BuiltBlendStacks.Add({Index, Stack.Get()});
			if (!AddAux(MoveTemp(Stack), TEXT("/Script/BlendStack.AnimNode_BlendStack_Standalone")))
			{
				return BuildFailed(Def, __LINE__);
			}
			Built.Add(MoveTemp(Collector));
			break;
		}
		case EAniMantisNodeKind::CopyPose:
		{
			auto Node = MakeUnique<FAnimNode_CopyPoseFromMesh>();
			Node->bCopyCurves = Desc.bCopyCurves;
			if (Desc.Name.IsNone())
			{
				Node->bUseAttachedParent = true;
			}
			else
			{
				USkeletalMeshComponent* Source = AniMantisPoseSource::FindNamed(Mesh ? Mesh->GetOwner() : nullptr, Desc.Name);
				if (!Source)
				{
					return BuildFailed(Def, __LINE__);
				}
				Node->SourceMeshComponent = Source;
			}
			Built.Add(MoveTemp(Node));
			break;
		}
		case EAniMantisNodeKind::AdditiveIdentity:
		{
			Built.Add(MakeUnique<FAniMantisNode_AdditiveIdentity>());
			break;
		}
		case EAniMantisNodeKind::Retarget:
		{
			auto Node = MakeUnique<FAnimNode_RetargetPoseFromMesh>();
			Node->IKRetargeterAsset = Cast<UIKRetargeter>(Resource);
#if ENGINE_MAJOR_VERSION > 5 || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 9)
			Node->MaxLOD = Desc.LodThreshold;
#else
			Node->LODThreshold = Desc.LodThreshold;
#endif
			if (!Node->IKRetargeterAsset)
			{
				return BuildFailed(Def, __LINE__);
			}
			if (Desc.Name.IsNone())
			{
				// The stock node walks up the attach chain to the first skeletal mesh on its first update.
				Node->RetargetFrom = ERetargetSourceMode::ParentSkeletalMeshComponent;
			}
			else
			{
				USkeletalMeshComponent* Source = AniMantisPoseSource::FindNamed(Mesh ? Mesh->GetOwner() : nullptr, Desc.Name);
				if (!Source)
				{
					return BuildFailed(Def, __LINE__);
				}
				Node->RetargetFrom = ERetargetSourceMode::CustomSkeletalMeshComponent;
				Node->SourceMeshComponent = Source;
			}
			Built.Add(MoveTemp(Node));
			break;
		}
		default:
			// A kind added to the enum (and its AniMantisNodeKinds row) but not here.
			UE_LOG(LogAniMantis, Error, TEXT("AniMantis: node kind <%s> has no build step"), AniMantisNodeKinds::Of(Desc.Kind).Element);
			return BuildFailed(Def, __LINE__);
		}
		// Built[i] is the node of Def.Nodes[i]; links below index Built by node number.
		if (!ensureMsgf(Built.Num() == Index + 1, TEXT("AniMantis: building <%s> added %d nodes"), AniMantisNodeKinds::Of(Desc.Kind).Element, Built.Num() - Index))
		{
			return BuildFailed(Def, __LINE__);
		}
	}

	// Link pose inputs; every node type keeps its links in its own fields.
	for (int32 Index = 0; Index < Def.Nodes.Num(); ++Index)
	{
		const FAniMantisNodeDesc& Desc = Def.Nodes[Index];
		FAnimNode_Base* A = Desc.ChildA != INDEX_NONE ? Built[Desc.ChildA].Get() : nullptr;
		FAnimNode_Base* B = Desc.ChildB != INDEX_NONE ? Built[Desc.ChildB].Get() : nullptr;
		switch (Desc.Kind)
		{
		case EAniMantisNodeKind::Blend2:
		{
			FAnimNode_TwoWayBlend* Node = static_cast<FAnimNode_TwoWayBlend*>(Built[Index].Get());
			Node->A.SetLinkNode(A);
			Node->B.SetLinkNode(B);
			break;
		}
		case EAniMantisNodeKind::Slot:
		{
			// The slot, then its alias slots in a chain, then the source.
			FAnimNode_Slot* Above = static_cast<FAnimNode_Slot*>(Built[Index].Get());
			if (const TArray<FAniMantisNode_Slot*>* Aliases = BuiltSlotAliases.Find(Index))
			{
				for (FAniMantisNode_Slot* Alias : *Aliases)
				{
					Above->Source.SetLinkNode(Alias);
					Above = Alias;
				}
			}
			Above->Source.SetLinkNode(A);
			break;
		}
		case EAniMantisNodeKind::Layered:
		{
			FAnimNode_LayeredBoneBlend* Node = static_cast<FAnimNode_LayeredBoneBlend*>(Built[Index].Get());
			Node->BasePose.SetLinkNode(A);
			Node->BlendPoses[0].SetLinkNode(B);
			break;
		}
		case EAniMantisNodeKind::Additive:
		{
			FAnimNode_ApplyAdditive* Node = static_cast<FAnimNode_ApplyAdditive*>(Built[Index].Get());
			Node->Base.SetLinkNode(A);
			Node->Additive.SetLinkNode(B);
			break;
		}
		case EAniMantisNodeKind::AimOffset:
			static_cast<FAniMantisNode_AimOffset*>(Built[Index].Get())->BasePose.SetLinkNode(A);
			break;
		case EAniMantisNodeKind::Inertialize:
			if (Desc.InertialKind == EAniMantisInertialKind::Stock)
			{
				static_cast<FAnimNode_Inertialization*>(Built[Index].Get())->Source.SetLinkNode(A);
			}
			else
			{
				static_cast<FAniMantisNode_Inertialize*>(Built[Index].Get())->Source.SetLinkNode(A);
			}
			break;
		case EAniMantisNodeKind::LookAt:
			static_cast<FAniMantisNode_LookAt*>(Built[Index].Get())->Source.SetLinkNode(A);
			break;
		case EAniMantisNodeKind::AimWeapon:
			static_cast<FAniMantisNode_AimWeapon*>(Built[Index].Get())->Source.SetLinkNode(A);
			break;
		case EAniMantisNodeKind::SteadyBone:
			static_cast<FAniMantisNode_SteadyBone*>(Built[Index].Get())->Source.SetLinkNode(A);
			break;
		case EAniMantisNodeKind::StrideWarp:
		case EAniMantisNodeKind::OrientationWarp:
		case EAniMantisNodeKind::LegIK:
		case EAniMantisNodeKind::FootPlacement:
		case EAniMantisNodeKind::TwoBoneIK:
		case EAniMantisNodeKind::ModifyBone:
		case EAniMantisNodeKind::CopyBone:
		case EAniMantisNodeKind::HandIKRetarget:
		case EAniMantisNodeKind::RigidBody:
			for (const TPair<FAniMantisNode_SpaceWrap*, FAnimNode_Base*>& Pair : WrapControls)
			{
				if (Pair.Key == Built[Index].Get())
				{
					Pair.Key->Wire(A, Pair.Value);
					// The control's component-space input is the wrap's local-to-component node, or the control
					// of a wrap right under it: two controls in a row stay in component space, as an AnimBlueprint chains
					// them, without a component -> local -> component round trip between them. The lower wrap's own
					// conversion nodes are then not reached (its only parent is this wrap: no fan-out but caches).
					// Only bone controls that read and write component transforms of named bones (modify_bone, copy_bone,
					// two_bone_ik): orientation warping turned the hips 8 degrees instead of 30 when chained this way.
					auto Fusable = [](const EAniMantisNodeKind Kind)
					{
						return Kind == EAniMantisNodeKind::ModifyBone || Kind == EAniMantisNodeKind::CopyBone || Kind == EAniMantisNodeKind::TwoBoneIK;
					};
					const int32 BelowIndex = Desc.ChildA;
					const TPair<FAniMantisNode_SpaceWrap*, FAnimNode_Base*>* Below = AniMantisGraphPrivate::CVarFuseControls.GetValueOnAnyThread() != 0
						&& Fusable(Def.Nodes[Index].Kind) && Def.Nodes.IsValidIndex(BelowIndex) && Fusable(Def.Nodes[BelowIndex].Kind)
						? WrapControls.FindByPredicate([A](const TPair<FAniMantisNode_SpaceWrap*, FAnimNode_Base*>& Each) { return Each.Key == A; }) : nullptr;
					static_cast<FAnimNode_SkeletalControlBase*>(Pair.Value)->ComponentPose.SetLinkNode(Below ? Below->Value : &Pair.Key->ToComponent);
				}
			}
			break;
		case EAniMantisNodeKind::Cache:
			static_cast<FAniMantisNode_Cache*>(Built[Index].Get())->Source.SetLinkNode(A);
			break;
		case EAniMantisNodeKind::Layer:
			static_cast<FAniMantisNode_Layer*>(Built[Index].Get())->Source.SetLinkNode(A);
			break;
		case EAniMantisNodeKind::RotateRoot:
			static_cast<FAnimNode_RotateRootBone*>(Built[Index].Get())->BasePose.SetLinkNode(A);
			break;
		case EAniMantisNodeKind::Mirror:
			// Source is protected in the stock node: reached through reflection (game thread, at build).
			if (FPoseLink* MirrorSource = ReflectedMember<FPoseLink>(Built[Index].Get(), TEXT("/Script/AnimGraphRuntime.AnimNode_Mirror_Standalone"), TEXT("Source")))
			{
				MirrorSource->SetLinkNode(A);
			}
			else
			{
				return BuildFailed(Def, __LINE__);
			}
			break;
		case EAniMantisNodeKind::ControlRig:
			ControlRigMember<FPoseLink>(*static_cast<FAnimNode_ControlRig*>(Built[Index].Get()), TEXT("Source"))->SetLinkNode(A);
			break;
		case EAniMantisNodeKind::StateMachine:
		{
			FAniMantisNode_StateMachine* Machine = static_cast<FAniMantisNode_StateMachine*>(Built[Index].Get());
			const FAniMantisMachineDesc& MachineDesc = Def.Machines[Desc.MachineIndex];
			Machine->Setup(MachineDesc, *this);
			// Blend profiles of transitions (inertialized and crossfades): subobjects of the mesh's skeleton (the resolver checked them).
			Machine->TransitionProfiles.Init(nullptr, MachineDesc.Transitions.Num());
			if (USkeleton* Skeleton = Mesh && Mesh->GetSkeletalMeshAsset() ? Mesh->GetSkeletalMeshAsset()->GetSkeleton() : nullptr)
			{
				for (int32 Transition = 0; Transition < MachineDesc.Transitions.Num(); ++Transition)
				{
					if (!MachineDesc.Transitions[Transition].BlendProfile.IsNone())
					{
						Machine->TransitionProfiles[Transition] = Skeleton->GetBlendProfile(MachineDesc.Transitions[Transition].BlendProfile);
					}
				}
			}
			for (int32 State = 0; State < MachineDesc.States.Num(); ++State)
			{
				const int32 Pose = MachineDesc.States[State].PoseNode;
				Machine->States[State].SetLinkNode(Built[Pose].Get());
				Machine->StatePlayers[State] = Def.IsAssetPlayer(Pose) ? static_cast<FAnimNode_AssetPlayerBase*>(Built[Pose].Get()) : nullptr;
				Machine->StateLayers[State] = Def.Nodes[Pose].Kind == EAniMantisNodeKind::Layer ? static_cast<FAniMantisNode_Layer*>(Built[Pose].Get()) : nullptr;
				if (!Def.IsAssetPlayer(Pose) && Def.Nodes[Pose].Kind != EAniMantisNodeKind::Layer)
				{
					TArray<int32> Players;
					Def.CollectAssetPlayers(Pose, Players);
					for (const int32 Player : Players)
					{
						Machine->StateSubtreePlayers[State].Add(static_cast<FAnimNode_AssetPlayerBase*>(Built[Player].Get()));
					}
				}
			}
			break;
		}
		default:
			break;
		}
	}

	Controls.Init(nullptr, Built.Num());
	for (const TPair<FAniMantisNode_SpaceWrap*, FAnimNode_Base*>& Pair : WrapControls)
	{
		Controls[Built.IndexOfByPredicate([&Pair](const TUniquePtr<FAnimNode_Base>& Node) { return Node.Get() == Pair.Key; })] = Pair.Value;
	}
	Matchers.Init(nullptr, Built.Num());
	MatchDatabases.SetNum(Built.Num());
	MatchSelection.Init(0, Built.Num());
	MatchMasks.Reset();
	MatchMasks.SetNum(Built.Num());
	MatchSearch.Init(FAniMantisMatchSearch(), Built.Num());
	for (const TPair<int32, FAnimNode_Base*>& Pair : BuiltMatchers)
	{
		Matchers[Pair.Key] = Pair.Value;
		MatchDatabases[Pair.Key] = BuiltMatchDatabases.FindRef(Pair.Key);
	}
	MatchBlendTimes.Init(nullptr, Built.Num());
	MatchBlendPending.Init(false, Built.Num());
	for (const TPair<int32, float*>& Pair : BuiltMatchBlendTimes)
	{
		MatchBlendTimes[Pair.Key] = Pair.Value;
	}
	BlendStacks.Init(nullptr, Built.Num());
	for (const TPair<int32, FAniMantisNode_BlendStack*>& Pair : BuiltBlendStacks)
	{
		BlendStacks[Pair.Key] = Pair.Value;
	}
	OffsetRoots.Init(nullptr, Built.Num());
	for (const TPair<int32, FAniMantisNode_OffsetRoot*>& Pair : BuiltOffsetRoots)
	{
		OffsetRoots[Pair.Key] = Pair.Value;
	}
	ClipParams.Reset();
	ClipParams.SetNum(Built.Num());
	for (TPair<int32, TUniquePtr<FAniMantisClipGraphParams>>& Pair : BuiltClipParams)
	{
		ClipParams[Pair.Key] = MoveTemp(Pair.Value);
	}
	for (const TPair<int32, FAniMantisMatchSearch>& Pair : BuiltMatchSearch)
	{
		MatchSearch[Pair.Key] = Pair.Value;
	}
	Nodes = MoveTemp(Built);
	AuxNodes = MoveTemp(BuiltAux);
	// Cache nodes in update order: a cache that reaches another through its source comes first (more caches reach the
	// inner one), so UpdateCaches settles them in one pass.
	{
		TArray<int32> CacheIndices;
		for (int32 Index = 0; Index < Def.Nodes.Num(); ++Index)
		{
			if (Def.Nodes[Index].Kind == EAniMantisNodeKind::Cache)
			{
				CacheIndices.Add(Index);
			}
		}
		TMap<int32, int32> Reachers;
		TArray<int32, TInlineAllocator<8>> Children;
		for (const int32 Cache : CacheIndices)
		{
			TSet<int32> Seen;
			TArray<int32> Stack;
			Stack.Add(Def.Nodes[Cache].ChildA);
			while (!Stack.IsEmpty())
			{
				const int32 At = Stack.Pop(EAllowShrinking::No);
				if (!Def.Nodes.IsValidIndex(At) || Seen.Contains(At))
				{
					continue;
				}
				Seen.Add(At);
				if (Def.Nodes[At].Kind == EAniMantisNodeKind::Cache && At != Cache)
				{
					++Reachers.FindOrAdd(At);
				}
				Def.GetChildren(At, Children);
				Stack.Append(Children.GetData(), Children.Num());
			}
		}
		Algo::StableSort(CacheIndices, [&Reachers](const int32 A, const int32 B) { return Reachers.FindRef(A) < Reachers.FindRef(B); });
		Caches.Reset(CacheIndices.Num());
		for (const int32 Cache : CacheIndices)
		{
			Caches.Add(static_cast<FAniMantisNode_Cache*>(Nodes[Cache].Get()));
		}
	}
	// The motion_matching node is its history collector; trajectory="path" ones get their trajectory from AniMantis.
	Collectors.Init(nullptr, Nodes.Num());
	HostTrajectoryCollectors.Reset();
	PathState.Reset();
	for (int32 Index = 0; Index < Def.Nodes.Num(); ++Index)
	{
		const FAniMantisNodeDesc& Desc = Def.Nodes[Index];
		if (Desc.Kind != EAniMantisNodeKind::MotionMatching && Desc.Kind != EAniMantisNodeKind::BlendStack)
		{
			continue;
		}
		Collectors[Index] = Nodes[Index].Get();
		if (Desc.Trajectory == EAniMantisTrajectorySource::Host)
		{
			HostTrajectoryCollectors.Add(Nodes[Index].Get());
		}
		if (Desc.Trajectory == EAniMantisTrajectorySource::Path)
		{
			if (!PathState)
			{
				PathState = MakeUnique<FAniMantisPathState>();
			}
			FAnimNode_PoseSearchHistoryCollector* Collector = static_cast<FAnimNode_PoseSearchHistoryCollector*>(Nodes[Index].Get());
			FAniMantisPathState::FEntry& Entry = PathState->Entries.AddDefaulted_GetRef();
			Entry.Collector = Collector;
			// The stock generation's sampling (FAnimNode_PoseSearchHistoryCollector_Base::Update_AnyThread).
			Entry.Sampling.NumHistorySamples = FMath::Max(Collector->PoseCount, Collector->TrajectoryHistoryCount);
			Entry.Sampling.SecondsPerHistorySample = Collector->SamplingInterval;
			Entry.Sampling.NumPredictionSamples = Collector->TrajectoryPredictionCount;
			Entry.Sampling.SecondsPerPredictionSample = Collector->PredictionSamplingInterval;
		}
	}
	SlotNames = MoveTemp(BuiltSlotNames);
	FoldedData = BuiltFolded;
	FoldedValues = MoveTemp(BuiltFoldedValues);
	DistanceTables.Reset();
	DistanceTables.SetNum(Nodes.Num());
	for (TPair<int32, TSharedPtr<const TArray<FVector2f>>>& Pair : BuiltDistanceTables)
	{
		DistanceTables[Pair.Key] = MoveTemp(Pair.Value);
	}
	TurnCurveNodes = MoveTemp(BuiltTurnCurveNodes);
	ReflectedNodes = MoveTemp(BuiltReflectedAux);
	for (int32 Index = 0; Index < Def.Nodes.Num(); ++Index)
	{
		if (const UScriptStruct* Struct = AniMantisGraphPrivate::StructOf(Def.Nodes[Index].Kind))
		{
			ReflectedNodes.Add({Struct, Nodes[Index].Get()});
		}
		else if (Def.Nodes[Index].Kind == EAniMantisNodeKind::ControlRig)
		{
			return BuildFailed(Def, __LINE__);
		}
	}
	// Linked layers: the graph Prepared links into each layer node, built (recursively) as a layer of this definition.
	TArray<TPair<int32, FAniMantisNode_Layer*>> BuiltLayers;
	FAniMantisNode_InputPose* BuiltInputPose = nullptr;
	for (int32 Index = 0; Index < Def.Nodes.Num(); ++Index)
	{
		if (Def.Nodes[Index].Kind == EAniMantisNodeKind::InputPose)
		{
			BuiltInputPose = static_cast<FAniMantisNode_InputPose*>(Nodes[Index].Get());
		}
		if (Def.Nodes[Index].Kind != EAniMantisNodeKind::Layer)
		{
			continue;
		}
		FAniMantisNode_Layer* Layer = static_cast<FAniMantisNode_Layer*>(Nodes[Index].Get());
		Layer->Owner = this;
		BuiltLayers.Add({Index, Layer});
		const FAniMantisPreparedGraphPtr* LayerGraph = Prepared.Layers.Find(Def.Nodes[Index].Id);
		if (LayerGraph && LayerGraph->IsValid())
		{
			TUniquePtr<FAniMantisGraphInstance> Child = MakeUnique<FAniMantisGraphInstance>();
			if (!Child->Build(**LayerGraph, Mesh, &Def, Layer->Path))
			{
				return BuildFailed(Def, __LINE__);
			}
			// A reload's carry-over reaches the layer graphs too (keys prefixed with the layer path).
			Child->CarryOver = Prepared.CarryOver;
			Layer->Link(MoveTemp(Child));
		}
	}
	Machines = MoveTemp(BuiltMachines);
	ControlRigNodes = MoveTemp(BuiltRigs);
	ControlRigAlphas = MoveTemp(BuiltRigAlphas);
	Layers = MoveTemp(BuiltLayers);
	InputPose = BuiltInputPose;
	InputPoseIndex = Def.FindInputPose();
	// The ids this graph publishes (machines, matchers): "<layer path>.<id>" inside a layer, made once here.
	auto Key = [&InCarryPrefix](const FName Id) { return InCarryPrefix.IsEmpty() ? Id : FName(*(InCarryPrefix + TEXT(".") + Id.ToString())); };
	NodeKeys.Reset(Def.Nodes.Num());
	for (const FAniMantisNodeDesc& Desc : Def.Nodes)
	{
		NodeKeys.Add(Key(Desc.Id));
	}
	HostInputMap = MoveTemp(BuiltHostInputMap);
	CarryPrefix = InCarryPrefix;
	Definition = Prepared.Definition;
	CarryOver = Prepared.CarryOver;
	Root.Source.SetLinkNode(Nodes[Def.OutputNode].Get());
	NodeRuntime.SetNum(Def.Nodes.Num());
	CurrentSnapshot.SetNumZeroed(Def.Inputs.Num());
	// Smoothed inputs: a top-level graph smooths; a layer graph gets its host's (already smoothed) values.
	SmoothedInputs.Reset();
	if (!Host)
	{
		for (int32 Input = 0; Input < Def.Inputs.Num(); ++Input)
		{
			if (Def.Inputs[Input].bSmoothed)
			{
				SmoothedInputs.Add(Input);
			}
		}
	}
	SmoothTargets.Init(0.f, SmoothedInputs.Num());
	SmoothValues.Init(0.f, SmoothedInputs.Num());
	SmoothPrimed.Init(false, SmoothedInputs.Num());
	bReadsTurnCurves = Def.Inputs.ContainsByPredicate([](const FAniMantisInputDesc& Input) { return Input.Source == EAniMantisInputSource::PawnRootYawOffset; });
	return true;
}

void FAniMantisGraphInstance::FeedLayers()
{
	for (const TPair<int32, FAniMantisNode_Layer*>& Pair : Layers)
	{
		FAniMantisGraphInstance* Child = Pair.Value->Linked.Get();
		if (!Child)
		{
			continue;
		}
		for (int32 Index = 0; Index < Child->HostInputMap.Num() && Index < Child->CurrentSnapshot.Num(); ++Index)
		{
			const int32 From = Child->HostInputMap[Index];
			Child->CurrentSnapshot[Index] = CurrentSnapshot.IsValidIndex(From) ? CurrentSnapshot[From] : 0.f;
		}
		Child->bRecordRuntime = bRecordRuntime;
		// A layer's path trajectories predict from the host's copy of the movement and path (one per mesh).
		if (PathState && Child->NeedsPathMotion())
		{
			if (!Child->PathState)
			{
				Child->PathState = MakeUnique<FAniMantisPathState>();
			}
			Child->PathState->Derived = PathState->Derived;
			Child->PathState->Motion = PathState->Motion;
			Child->PathState->bValid = PathState->bValid;
		}
		// The host's turn-in-place input needs the turn curves of every clip that plays, layers included.
		Child->bReadsTurnCurves = Child->bReadsTurnCurves || bReadsTurnCurves;
		Child->FeedLayers();
	}
}

bool FAniMantisGraphInstance::NeedsPathMotion() const
{
	if (PathState && !PathState->Entries.IsEmpty())
	{
		return true;
	}
	for (const TPair<int32, FAniMantisNode_Layer*>& Pair : Layers)
	{
		if (Pair.Value->Linked && Pair.Value->Linked->NeedsPathMotion())
		{
			return true;
		}
	}
	return false;
}

void FAniMantisGraphInstance::CollectPathMotion(const UAnimInstance* AnimInstance, const float DeltaSeconds, const TConstArrayView<FVector> HostPath, const FVector* ProxyAcceleration)
{
	if (!PathState)
	{
		PathState = MakeUnique<FAniMantisPathState>();
	}
	FAniMantisPathState& State = *PathState;
	FAniMantisPathMotion& Motion = State.Motion;
	Motion.Points.Reset();
	Motion.bHasFocus = false;
	// The character movement as the stock generation reads it (on the game thread here, not on the worker).
	State.bValid = AnimInstance && State.Data.UpdateData(DeltaSeconds, AnimInstance, State.Derived, State.DataState);
	if (!State.bValid)
	{
		return;
	}
	if (ProxyAcceleration)
	{
		State.Derived.Acceleration = *ProxyAcceleration;
	}
	const APawn* Pawn = Cast<APawn>(AnimInstance->GetOwningActor());
	const UCharacterMovementComponent* Movement = Pawn ? Cast<UCharacterMovementComponent>(Pawn->GetMovementComponent()) : nullptr;
	Motion.Position = State.Derived.Position;
	Motion.Facing = State.Derived.Facing;
	Motion.MeshRelativeRotation = State.Derived.MeshCompRelativeRotation;
	Motion.Velocity = State.Derived.Velocity;
	Motion.MaxSpeed = Movement ? Movement->GetMaxSpeed() : State.Derived.MaxSpeed;
	Motion.MaxAcceleration = Movement ? Movement->GetMaxAcceleration() : 0.f;
	Motion.BrakingDeceleration = State.Derived.BrakingDeceleration;
	Motion.TurnRate = State.Data.RotateTowardsMovementSpeed;
	// Path points lie on the ground (the navigation agent's feet); the trajectory is at the mesh's height.
	const FVector Offset = Pawn ? Motion.Position - Pawn->GetNavAgentLocation() : FVector::ZeroVector;
	auto Add = [&Motion, &Offset](const FVector& Point)
	{
		if (Motion.Points.Num() < FAniMantisPathMotion::MaxPoints)
		{
			Motion.Points.Add(Point + Offset);
		}
	};
	const AController* Controller = Pawn ? Pawn->GetController() : nullptr;
	const AAIController* AI = Cast<AAIController>(Controller);
	if (!HostPath.IsEmpty())
	{
		for (const FVector& Point : HostPath)
		{
			Add(Point);
		}
	}
	else if (Controller)
	{
		// The path following of an AI controller (or the one SimpleMoveToLocation gives a player controller): the
		// points from the end of the current segment to the goal.
		const UPathFollowingComponent* Following = AI ? AI->GetPathFollowingComponent() : Controller->FindComponentByClass<UPathFollowingComponent>();
		const FNavPathSharedPtr Path = Following && Following->GetStatus() == EPathFollowingStatus::Moving ? Following->GetPath() : FNavPathSharedPtr();
		if (Path.IsValid() && Path->IsValid())
		{
			const TArray<FNavPathPoint>& Points = Path->GetPathPoints();
			for (int32 Index = static_cast<int32>(Following->GetNextPathIndex()); Index < Points.Num(); ++Index)
			{
				Add(Points[Index].Location);
			}
		}
	}
	// Strafing: an AI focus above the move focus (gameplay or a game's own higher priority) while the character does not
	// turn toward its movement.
	if (AI && !State.Derived.bOrientRotationToMovement)
	{
		for (int32 Priority = EAIFocusPriority::Gameplay + 4; Priority >= EAIFocusPriority::Gameplay; --Priority)
		{
			const FVector Focal = AI->GetFocalPointForPriority(static_cast<EAIFocusPriority::Type>(Priority));
			if (FAISystem::IsValidLocation(Focal))
			{
				Motion.bHasFocus = true;
				Motion.Focus = Focal;
				break;
			}
		}
	}
}

void FAniMantisGraphInstance::UpdatePathTrajectories(const float DeltaTime)
{
	if (!PathState || PathState->Entries.IsEmpty() || !PathState->bValid)
	{
		return;
	}
	const FAniMantisPathState& State = *PathState;
	for (const FAniMantisPathState::FEntry& Entry : State.Entries)
	{
		// What the stock generation does (FPoseHistory::GenerateTrajectory), with the prediction along the path.
		FTransformTrajectory& Trajectory = Entry.Collector->TransformTrajectory;
		const FPoseSearchTrajectoryData::FSampling& Sampling = Entry.Sampling;
		const int32 History = Sampling.NumHistorySamples;
		const int32 Total = History + 1 + Sampling.NumPredictionSamples;
		if (Trajectory.Samples.Num() != Total)
		{
			// UPoseSearchTrajectoryLibrary::InitTrajectorySamples (not exported on 5.6).
			Trajectory.Samples.SetNum(Total);
			for (int32 Index = 0; Index < Total; ++Index)
			{
				FTransformTrajectorySample& Sample = Trajectory.Samples[Index];
				Sample.Position = State.Derived.Position;
				Sample.Facing = State.Derived.Facing;
				Sample.TimeInSeconds = Index < History ? FMath::Max(Sampling.SecondsPerHistorySample, 0.f) * (Index - History - 1)
					: FMath::Max(Sampling.SecondsPerPredictionSample, 0.f) * (Index - History) + DeltaTime;
			}
		}
		UPoseSearchTrajectoryLibrary::UpdateHistory_TransformHistory(Trajectory, State.Derived.Position, State.Derived.Velocity, Sampling, DeltaTime);
		// Now at DeltaTime (the stock convention: zero is the previous frame), then one sample per prediction interval.
		for (int32 Index = History; Index < Total; ++Index)
		{
			Trajectory.Samples[Index].TimeInSeconds = DeltaTime + Sampling.SecondsPerPredictionSample * (Index - History);
		}
		if (!AniMantisPathTrajectory::Predict(State.Motion, MakeArrayView(Trajectory.Samples).Slice(History, Total - History)))
		{
			// No path (standing, or between moves): the stock prediction from the movement.
			UPoseSearchTrajectoryLibrary::UpdatePrediction_SimulateCharacterMovement(Trajectory, State.Data, State.Derived, Sampling, DeltaTime);
		}
	}
}

FAniMantisGraphInstance* FAniMantisGraphInstance::FindNodeGraph(const FName NodeKey, int32& OutIndex)
{
	OutIndex = INDEX_NONE;
	FString LayerPath;
	FString Node;
	FAniMantisGraphInstance* Graph = this;
	if (NodeKey.ToString().Split(TEXT("."), &LayerPath, &Node, ESearchCase::CaseSensitive, ESearchDir::FromEnd))
	{
		const FAniMantisNode_Layer* Layer = FindLayer(FName(*LayerPath));
		Graph = Layer ? Layer->Linked.Get() : nullptr;
	}
	else
	{
		Node = NodeKey.ToString();
	}
	OutIndex = Graph && Graph->Definition ? Graph->Definition->FindNode(FName(*Node)) : INDEX_NONE;
	return OutIndex != INDEX_NONE ? Graph : nullptr;
}

bool FAniMantisGraphInstance::QueueBlendStack(const FName NodeId, const FAniMantisBlendStackRequest& Request)
{
	int32 Index = INDEX_NONE;
	FAniMantisGraphInstance* Graph = FindNodeGraph(NodeId, Index);
	FAniMantisNode_BlendStack* Stack = Graph && Graph->BlendStacks.IsValidIndex(Index) ? Graph->BlendStacks[Index] : nullptr;
	if (!Stack)
	{
		return false;
	}
	Stack->Pending = Request;
	return true;
}

void FAniMantisGraphInstance::SetHostTrajectory(const FTransformTrajectory& Trajectory)
{
	for (FAnimNode_Base* Node : HostTrajectoryCollectors)
	{
		static_cast<FAnimNode_PoseSearchHistoryCollector*>(Node)->TransformTrajectory = Trajectory;
	}
	for (const TPair<int32, FAniMantisNode_Layer*>& Pair : Layers)
	{
		if (Pair.Value->Linked)
		{
			Pair.Value->Linked->SetHostTrajectory(Trajectory);
		}
	}
}

const FTransformTrajectory* FAniMantisGraphInstance::GetMatchTrajectory(const int32 NodeIndex) const
{
	const FAnimNode_PoseSearchHistoryCollector* Collector = Collectors.IsValidIndex(NodeIndex) ? static_cast<const FAnimNode_PoseSearchHistoryCollector*>(Collectors[NodeIndex]) : nullptr;
	if (!Collector)
	{
		return nullptr;
	}
#if ENGINE_MAJOR_VERSION > 5 || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 8)
	const UE::PoseSearch::FPoseHistory* History = Collector->GetPoseHistoryPtr();
	return History ? &History->GetTrajectory() : nullptr;
#else
	// 5.6 / 5.7: the history exists once the node was initialized (the anim instance initializes it at build).
	return &Collector->GetPoseHistory().GetTrajectory();
#endif
}

FAniMantisNode_Layer* FAniMantisGraphInstance::FindLayer(const FName LayerId)
{
	FString Head = LayerId.ToString();
	FString Tail;
	const bool bNested = Head.Split(TEXT("."), &Head, &Tail);
	for (const TPair<int32, FAniMantisNode_Layer*>& Pair : Layers)
	{
		if (Definition->Nodes[Pair.Key].Id == FName(*Head))
		{
			if (!bNested)
			{
				return Pair.Value;
			}
			return Pair.Value->Linked ? Pair.Value->Linked->FindLayer(FName(*Tail)) : nullptr;
		}
	}
	return nullptr;
}

void FAniMantisGraphInstance::AddReferencedObjects(FReferenceCollector& Collector, const UObject* Referencer)
{
	for (const TPair<const UScriptStruct*, FAnimNode_Base*>& Node : ReflectedNodes)
	{
		Collector.AddPropertyReferencesWithStructARO(Node.Key, Node.Value, Referencer);
	}
	Collector.AddReferencedObject(FoldedData, Referencer);
	Collector.AddReferencedObjects(BuiltResources, Referencer);
	for (const TPair<int32, FAniMantisNode_Layer*>& Pair : Layers)
	{
		if (Pair.Value->Linked)
		{
			Pair.Value->Linked->AddReferencedObjects(Collector, Referencer);
		}
		for (const TPair<uint64, TUniquePtr<FAniMantisGraphInstance>>& Retired : Pair.Value->Retired)
		{
			Retired.Value->AddReferencedObjects(Collector, Referencer);
		}
	}
}

void FAniMantisGraphInstance::ForEachGraph(TFunctionRef<void(const FAniMantisGraphInstance&, const FString&)> Visit, const FString& Path) const
{
	Visit(*this, Path);
	for (const TPair<int32, FAniMantisNode_Layer*>& Pair : Layers)
	{
		if (Pair.Value->Linked)
		{
			Pair.Value->Linked->ForEachGraph(Visit, Pair.Value->Path);
		}
	}
}

void FAniMantisGraphInstance::CaptureCarryOver(FAniMantisCarryOver& Out) const
{
	// Layer graphs' nodes are keyed "<layer path>.<node id>".
	ForEachGraph([&Out](const FAniMantisGraphInstance& Graph, const FString& Path)
	{
		const FAniMantisDefinition& Def = *Graph.Definition;
		auto Key = [&Path](const FName Id) { return Path.IsEmpty() ? Id : FName(*(Path + TEXT(".") + Id.ToString())); };
		for (int32 Index = 0; Index < Def.Nodes.Num(); ++Index)
		{
			if (Def.IsAssetPlayer(Index))
			{
				Out.PlayerTimes.Add(Key(Def.Nodes[Index].Id), TPair<uint8, float>(static_cast<uint8>(Def.Nodes[Index].Kind),
					static_cast<const FAnimNode_AssetPlayerBase*>(Graph.Nodes[Index].Get())->GetAccumulatedTime()));
			}
			if (Def.Nodes[Index].Kind == EAniMantisNodeKind::ClipPlayer)
			{
				const int32 Current = static_cast<const FAniMantisNode_ClipPlayer*>(Graph.Nodes[Index].Get())->Current;
				if (Current != INDEX_NONE) Out.ClipPicks.Add(Key(Def.Nodes[Index].Id), Current);
			}
		}
		for (int32 Machine = 0; Machine < Graph.Machines.Num(); ++Machine)
		{
			const FAniMantisNode_StateMachine* Node = Graph.Machines[Machine];
			const FAniMantisMachineDesc& Desc = Def.Machines[Machine];
			if (Desc.States.IsValidIndex(Node->Current))
			{
				Out.MachineStates.Add(Key(Def.Nodes[Desc.Node].Id), TPair<FName, float>(Desc.States[Node->Current].Id, Node->StateTime));
			}
		}
		// Smoothed inputs (only the top-level graph smooths; ids are its input ids).
		for (int32 At = 0; At < Graph.SmoothedInputs.Num(); ++At)
		{
			if (Graph.SmoothPrimed[At])
			{
				Out.SmoothedInputs.Add(Def.Inputs[Graph.SmoothedInputs[At]].Id, Graph.SmoothValues[At]);
			}
		}
	});
}

void FAniMantisGraphInstance::TakeInertializationHistory(const FAniMantisGraphInstance& Old)
{
	const FAniMantisDefinition& Def = *Definition;
	const FAniMantisDefinition& OldDef = *Old.Definition;
	for (int32 Index = 0; Index < Def.Nodes.Num() && Index < Nodes.Num(); ++Index)
	{
		if (Def.Nodes[Index].Kind != EAniMantisNodeKind::Inertialize || Def.Nodes[Index].InertialKind == EAniMantisInertialKind::Stock)
		{
			continue;
		}
		const int32 OldIndex = OldDef.Nodes.IndexOfByPredicate([&Def, Index](const FAniMantisNodeDesc& Desc)
		{
			return Desc.Id == Def.Nodes[Index].Id && Desc.Kind == EAniMantisNodeKind::Inertialize && Desc.InertialKind != EAniMantisInertialKind::Stock;
		});
		if (OldIndex != INDEX_NONE && Old.Nodes.IsValidIndex(OldIndex))
		{
			static_cast<FAniMantisNode_Inertialize*>(Nodes[Index].Get())->TakeHistory(*static_cast<const FAniMantisNode_Inertialize*>(Old.Nodes[OldIndex].Get()));
		}
	}
}

void FAniMantisGraphInstance::SetCarryOver(const TSharedPtr<const FAniMantisCarryOver, ESPMode::ThreadSafe>& Carry)
{
	CarryOver = Carry;
	for (const TPair<int32, FAniMantisNode_Layer*>& Pair : Layers)
	{
		if (Pair.Value->Linked)
		{
			Pair.Value->Linked->SetCarryOver(Carry);
		}
	}
}

void FAniMantisGraphInstance::ApplyCarryOver(const FAnimationUpdateContext& Context)
{
	if (!CarryOver)
	{
		return;
	}
	const FAniMantisDefinition& Def = *Definition;
	auto Key = [this](const FName Id) { return CarryPrefix.IsEmpty() ? Id : FName(*(CarryPrefix + TEXT(".") + Id.ToString())); };
	for (int32 Machine = 0; Machine < Machines.Num(); ++Machine)
	{
		if (const TPair<FName, float>* State = CarryOver->MachineStates.Find(Key(Def.Nodes[Def.Machines[Machine].Node].Id)))
		{
			Machines[Machine]->Resume(Context, State->Key, State->Value);
		}
	}
	for (int32 Index = 0; Index < Nodes.Num(); ++Index)
	{
		const TPair<uint8, float>* Time = Def.IsAssetPlayer(Index) ? CarryOver->PlayerTimes.Find(Key(Def.Nodes[Index].Id)) : nullptr;
		if (Time && Time->Key == static_cast<uint8>(Def.Nodes[Index].Kind))
		{
			static_cast<FAnimNode_AssetPlayerBase*>(Nodes[Index].Get())->SetAccumulatedTime(Time->Value);
			// A clip player picks and restarts on its first update; it resumes its clip and time instead.
			if (const int32* Pick = Def.Nodes[Index].Kind == EAniMantisNodeKind::ClipPlayer ? CarryOver->ClipPicks.Find(Key(Def.Nodes[Index].Id)) : nullptr)
			{
				static_cast<FAniMantisNode_ClipPlayer*>(Nodes[Index].Get())->Resume(*Pick, Time->Value, Context.AnimInstanceProxy->GetUpdateCounter().Get());
			}
		}
	}
	// Smoothed inputs resume from their values (by input id; top-level graph only, layers smooth nothing).
	for (int32 At = 0; At < SmoothedInputs.Num(); ++At)
	{
		if (const float* Value = CarryOver->SmoothedInputs.Find(Def.Inputs[SmoothedInputs[At]].Id))
		{
			SmoothValues[At] = *Value;
			SmoothPrimed[At] = true;
		}
	}
	CarryOver.Reset();
}

void FAniMantisGraphInstance::HoldSmoothedInputs()
{
	for (int32 At = 0; At < SmoothedInputs.Num(); ++At)
	{
		const int32 Input = SmoothedInputs[At];
		if (!CurrentSnapshot.IsValidIndex(Input))
		{
			continue;
		}
		SmoothTargets[At] = CurrentSnapshot[Input];
		if (SmoothPrimed[At])
		{
			CurrentSnapshot[Input] = SmoothValues[At];
		}
	}
}

void FAniMantisGraphInstance::SmoothInputs(const float DeltaTime)
{
	if (SmoothedInputs.IsEmpty())
	{
		return;
	}
	const TArray<FAniMantisInputDesc>& Inputs = Definition->Inputs;
	const float Delta = FMath::Max(DeltaTime, 0.f);
	for (int32 At = 0; At < SmoothedInputs.Num(); ++At)
	{
		const int32 Input = SmoothedInputs[At];
		const float Target = SmoothTargets[At];
		float Value = Target;
		if (SmoothPrimed[At])
		{
			// Half-life smoothing: after one half-life the value has covered half the way to a constant target, whatever
			// the update rate (the alphas of n updates compose to 1 - 2^(-sum dt / half_life)).
			const FAniMantisInputDesc& Desc = Inputs[Input];
			const float HalfLife = Target >= SmoothValues[At] ? Desc.RiseHalfLife : Desc.FallHalfLife;
			const float Alpha = HalfLife > 0.f ? 1.f - FMath::Exp2(-Delta / HalfLife) : 1.f;
			Value = SmoothValues[At] + (Target - SmoothValues[At]) * Alpha;
		}
		SmoothValues[At] = FMath::IsFinite(Value) ? Value : Target;
		SmoothPrimed[At] = true;
		if (CurrentSnapshot.IsValidIndex(Input))
		{
			CurrentSnapshot[Input] = SmoothValues[At];
		}
	}
	// Layer graphs were fed on the game thread with the previous values: give them this update's.
	if (!Layers.IsEmpty())
	{
		FeedLayers();
	}
}

void FAniMantisGraphInstance::ResetSmoothedInputs()
{
	for (bool& bPrimed : SmoothPrimed)
	{
		bPrimed = false;
	}
}

float FAniMantisGraphInstance::ReadBinding(const FAniMantisFloatBinding& Binding) const
{
	return AniMantisGraphPrivate::Value(Binding, CurrentSnapshot);
}

void FAniMantisGraphInstance::ApplyClipGraph(const int32 Index, const FAniMantisNodeDesc& Desc, const TConstArrayView<float> Snapshot)
{
	using namespace AniMantisGraphPrivate;
	FAniMantisClipGraphParams* Params = ClipParams.IsValidIndex(Index) ? ClipParams[Index].Get() : nullptr;
	if (!Params)
	{
		return;
	}
	Params->WarpDirection = VectorValue(Desc.ClipWarpDirection, Snapshot);
	Params->SteerYaw = Value(Desc.ClipSteer, Snapshot);
	Params->bSteerOn = Value(Desc.ClipSteerOn, Snapshot) > 0.5f;
	Params->TurnOn = FMath::Clamp(Value(Desc.ClipTurnOn, Snapshot), 0.f, 1.f);
	Params->Speed = Value(Desc.ClipSpeed, Snapshot);
}

void FAniMantisGraphInstance::ApplyInputs(const TConstArrayView<float> Snapshot)
{
	using namespace AniMantisGraphPrivate;
	const TArray<FAniMantisNodeDesc>& Descs = Definition->Nodes;
	for (int32 Index = 0; Index < Nodes.Num(); ++Index)
	{
		const FAniMantisNodeDesc& Desc = Descs[Index];
		FAnimNode_Base* Base = Nodes[Index].Get();
		switch (Desc.Kind)
		{
		case EAniMantisNodeKind::Blend2:
			static_cast<FAnimNode_TwoWayBlend*>(Base)->Alpha = Value(Desc.Alpha, Snapshot);
			break;
		case EAniMantisNodeKind::ClipPlayer:
		{
			auto* Node = static_cast<FAniMantisNode_ClipPlayer*>(Base);
			Node->Pick = Value(Desc.X, Snapshot);
			Node->Target = Value(Desc.Y, Snapshot);
			Node->Advance = Value(Desc.Alpha, Snapshot);
			Node->Speed = Value(Desc.Speed, Snapshot);
			Node->BasePlayRate = Value(Desc.PlayRate, Snapshot);
			Node->Start = FMath::Max(0.f, Value(Desc.StartAt, Snapshot));
			break;
		}
		case EAniMantisNodeKind::Sequence:
			if (Desc.bDistanceMatched)
			{
				static_cast<FAnimNode_SequencePlayer_Standalone*>(Base)->SetAccumulatedTime(DistanceTime(DistanceTables[Index] ? TConstArrayView<FVector2f>(*DistanceTables[Index]) : TConstArrayView<FVector2f>(), Value(Desc.X, Snapshot)));
			}
			else if (Desc.PlayRate.InputIndex != INDEX_NONE)
			{
				static_cast<FAnimNode_SequencePlayer_Standalone*>(Base)->SetPlayRate(Value(Desc.PlayRate, Snapshot));
			}
			break;
		case EAniMantisNodeKind::BlendSpace:
		{
			auto* Node = static_cast<FAnimNode_BlendSpacePlayer_Standalone*>(Base);
			if (Desc.PlayRate.InputIndex != INDEX_NONE)
			{
				Node->SetPlayRate(Value(Desc.PlayRate, Snapshot));
			}
			Node->SetPosition(FVector(Value(Desc.X, Snapshot), Value(Desc.Y, Snapshot), 0.f));
			break;
		}
		case EAniMantisNodeKind::Layered:
			if (Desc.Alpha.InputIndex != INDEX_NONE)
			{
				static_cast<FAnimNode_LayeredBoneBlend*>(Base)->BlendWeights[0] = FMath::Clamp(Value(Desc.Alpha, Snapshot), 0.f, 1.f);
			}
			break;
		case EAniMantisNodeKind::Additive:
			if (Desc.Alpha.InputIndex != INDEX_NONE)
			{
				static_cast<FAnimNode_ApplyAdditive*>(Base)->Alpha = Value(Desc.Alpha, Snapshot);
			}
			break;
		case EAniMantisNodeKind::MotionMatching:
			// blend="<input>": every reselection's blend.
			if (float* BlendTime = MatchBlendTimes.IsValidIndex(Index) ? MatchBlendTimes[Index] : nullptr; BlendTime && Desc.BlendInput.InputIndex != INDEX_NONE)
			{
				*BlendTime = FMath::Max(Value(Desc.BlendInput, Snapshot), 0.f);
			}
			// database_mask: the databases whose bits are set, set again on a change or
			// when the interrupt input asks (InterruptOnDatabaseChange for that update).
			if (!Desc.DatabaseMask.IsEmpty() && Matchers[Index])
			{
				TArray<uint32>& Last = MatchMasks[Index];
				const bool bInterrupt = Value(Desc.Interrupt, Snapshot) > 0.5f;
				bool bChanged = Last.Num() != Desc.DatabaseMask.Num();
				Last.SetNum(Desc.DatabaseMask.Num());
				for (int32 Word = 0; Word < Desc.DatabaseMask.Num(); ++Word)
				{
					const uint32 Bits = static_cast<uint32>(FMath::Clamp(FMath::RoundToInt(Value(Desc.DatabaseMask[Word], Snapshot)), 0, (1 << 24) - 1));
					bChanged |= Last[Word] != Bits;
					Last[Word] = Bits;
				}
				if (bChanged || bInterrupt)
				{
					TArray<UPoseSearchDatabase*, TInlineAllocator<16>> Selected;
					const TArray<UPoseSearchDatabase*>& All = MatchDatabases[Index];
					for (int32 At = 0; At < All.Num(); ++At)
					{
						if (Last.IsValidIndex(At / 24) && (Last[At / 24] & (1u << (At % 24))) != 0)
						{
							Selected.Add(All[At]);
						}
					}
					static_cast<FAnimNode_MotionMatching*>(Matchers[Index])->SetDatabasesToSearch(Selected,
						bInterrupt ? EPoseSearchInterruptMode::InterruptOnDatabaseChange : EPoseSearchInterruptMode::DoNotInterrupt);
				}
			}
			if (Desc.X.InputIndex != INDEX_NONE && Matchers[Index] && MatchDatabases[Index].Num() > 0)
			{
				const int32 Choices = Desc.DatabaseSetEnds.Num() > 0 ? Desc.DatabaseSetEnds.Num() : MatchDatabases[Index].Num();
				const int32 Choice = FMath::Clamp(FMath::RoundToInt(Value(Desc.X, Snapshot)), 0, Choices - 1);
				float* BlendTime = MatchBlendTimes.IsValidIndex(Index) ? MatchBlendTimes[Index] : nullptr;
				if (BlendTime && MatchBlendPending[Index])
				{
					// The set change's blend started last update: ordinary reselections blend by the node's own again.
					*BlendTime = Desc.BlendTime;
					MatchBlendPending[Index] = false;
				}
				if (Choice != MatchSelection[Index])
				{
					const int32 From = MatchSelection[Index];
					for (const FAniMantisNodeDesc::FSetBlend& Rule : Desc.SetBlends)
					{
						if (BlendTime && (Rule.From.IsEmpty() || Rule.From.Contains(From)) && (Rule.To.IsEmpty() || Rule.To.Contains(Choice)))
						{
							*BlendTime = Rule.Seconds;
							MatchBlendPending[Index] = true;
							break;
						}
					}
					MatchSelection[Index] = Choice;
					static_cast<FAnimNode_MotionMatching*>(Matchers[Index])->SetDatabasesToSearch(
						AniMantisGraphPrivate::DatabaseSet(Desc, MatchDatabases[Index], Choice), EPoseSearchInterruptMode::InterruptOnDatabaseChange);
				}
			}
			if (FAniMantisNode_OffsetRoot* Offset = OffsetRoots.IsValidIndex(Index) ? OffsetRoots[Index] : nullptr; Offset && Desc.Alpha.InputIndex != INDEX_NONE)
			{
				Offset->Hold = Value(Desc.Alpha, Snapshot);
			}
			if (FAniMantisNode_OffsetRoot* Offset = OffsetRoots.IsValidIndex(Index) ? OffsetRoots[Index] : nullptr; Offset && Desc.Y.InputIndex != INDEX_NONE)
			{
				Offset->Release = Value(Desc.Y, Snapshot);
			}
			// search="<input>": bShouldSearch (the member was found at build).
			if (const FAniMantisMatchSearch& Search = MatchSearch[Index]; Search.Property && Search.Flag)
			{
				Search.Property->SetPropertyValue(Search.Flag, Value(Desc.Search, Snapshot) > 0.5f);
			}
			ApplyClipGraph(Index, Desc, Snapshot);
			break;
		case EAniMantisNodeKind::BlendStack:
			if (FAniMantisNode_BlendStack* Stack = BlendStacks.IsValidIndex(Index) ? BlendStacks[Index] : nullptr; Stack && Desc.PlayRate.InputIndex != INDEX_NONE)
			{
				Stack->PlayRate = FMath::Max(Value(Desc.PlayRate, Snapshot), 0.f);
			}
			if (FAniMantisNode_OffsetRoot* Offset = OffsetRoots.IsValidIndex(Index) ? OffsetRoots[Index] : nullptr; Offset && Desc.Alpha.InputIndex != INDEX_NONE)
			{
				Offset->Hold = Value(Desc.Alpha, Snapshot);
			}
			if (FAniMantisNode_OffsetRoot* Offset = OffsetRoots.IsValidIndex(Index) ? OffsetRoots[Index] : nullptr; Offset && Desc.Y.InputIndex != INDEX_NONE)
			{
				Offset->Release = Value(Desc.Y, Snapshot);
			}
			ApplyClipGraph(Index, Desc, Snapshot);
			break;
		case EAniMantisNodeKind::StrideWarp:
			if (FAnimNode_StrideWarping* Stride = static_cast<FAnimNode_StrideWarping*>(Controls[Index]))
			{
				if (Desc.X.InputIndex != INDEX_NONE)
				{
					(Desc.bGraphMode ? Stride->LocomotionSpeed : Stride->StrideScale) = Value(Desc.X, Snapshot);
				}
				Stride->Alpha = Value(Desc.Alpha, Snapshot);
			}
			break;
		case EAniMantisNodeKind::OrientationWarp:
			if (FAnimNode_OrientationWarping* Orientation = static_cast<FAnimNode_OrientationWarping*>(Controls[Index]))
			{
				if (Desc.X.InputIndex != INDEX_NONE)
				{
					(Desc.bGraphMode ? Orientation->LocomotionAngle : Orientation->OrientationAngle) = Value(Desc.X, Snapshot);
				}
				Orientation->Alpha = Value(Desc.Alpha, Snapshot);
				if (Desc.WarpInterpInput.InputIndex != INDEX_NONE)
				{
					Orientation->RotationInterpSpeed = FMath::Max(0.f, Value(Desc.WarpInterpInput, Snapshot));
				}
			}
			break;
		case EAniMantisNodeKind::LookAt:
		{
			auto* Node = static_cast<FAniMantisNode_LookAt*>(Base);
			Node->Yaw = Value(Desc.X, Snapshot);
			Node->Pitch = Value(Desc.Y, Snapshot);
			Node->Alpha = Value(Desc.Alpha, Snapshot);
			Node->bTarget = Desc.Effector.IsSet();
			Node->Target = VectorValue(Desc.Effector, Snapshot);
			break;
		}
		case EAniMantisNodeKind::AimWeapon:
		{
			auto* Node = static_cast<FAniMantisNode_AimWeapon*>(Base);
			Node->Alpha = Value(Desc.Alpha, Snapshot);
			Node->Target = VectorValue(Desc.Effector, Snapshot);
			Node->Muzzle = VectorValue(Desc.JointTarget, Snapshot);
			Node->Axis = VectorValue(Desc.AimAxis, Snapshot);
			Node->Up = VectorValue(Desc.AimUp, Snapshot);
			Node->Pivot = VectorValue(Desc.AimPivot, Snapshot);
			Node->KickLocation = VectorValue(Desc.AimKickLocation, Snapshot);
			Node->KickRotation = VectorValue(Desc.AimKickRotation, Snapshot);
			Node->ChainShare = Value(Desc.AimChainShare, Snapshot);
			Node->Roll = Value(Desc.AimRoll, Snapshot);
			break;
		}
		case EAniMantisNodeKind::SteadyBone:
		{
			auto* Node = static_cast<FAniMantisNode_SteadyBone*>(Base);
			Node->Alpha = Value(Desc.Alpha, Snapshot);
			Node->Settings.Amount = Value(Desc.SteadyAmount, Snapshot);
			Node->Settings.SideAmount = Value(Desc.SteadySide, Snapshot);
			Node->Settings.Height = Value(Desc.SteadyHeight, Snapshot);
			Node->Settings.HeightAlpha = Value(Desc.SteadyHeightAlpha, Snapshot);
			break;
		}
		case EAniMantisNodeKind::Mirror:
			if (Desc.X.InputIndex != INDEX_NONE)
			{
				static_cast<FAnimNode_Mirror_Standalone*>(Base)->SetMirror(Value(Desc.X, Snapshot) > 0.5f);
			}
			break;
		case EAniMantisNodeKind::RotateRoot:
		{
			auto* Node = static_cast<FAnimNode_RotateRootBone*>(Base);
			Node->Yaw = Value(Desc.X, Snapshot);
			Node->Pitch = Value(Desc.Y, Snapshot);
			break;
		}
		case EAniMantisNodeKind::FootPlacement:
			if (Desc.Alpha.InputIndex != INDEX_NONE && Controls[Index])
			{
				static_cast<FAnimNode_FootPlacement*>(Controls[Index])->Alpha = FMath::Clamp(Value(Desc.Alpha, Snapshot), 0.f, 1.f);
			}
			if (Desc.FootStops.InputIndex != INDEX_NONE && Controls[Index])
			{
				static_cast<AniMantisGraphPrivate::FAniMantisNode_FootPlacement*>(Controls[Index])->bStops = Value(Desc.FootStops, Snapshot) > 0.5f;
			}
			break;
		case EAniMantisNodeKind::RigidBody:
			if (FAnimNode_RigidBody* Body = static_cast<FAnimNode_RigidBody*>(Controls[Index]))
			{
				Body->Alpha = Value(Desc.Alpha, Snapshot);
				Body->ExternalForce = VectorValue(Desc.Effector, Snapshot);
			}
			break;
		case EAniMantisNodeKind::TwoBoneIK:
			if (FAnimNode_TwoBoneIK* IK = static_cast<FAnimNode_TwoBoneIK*>(Controls[Index]))
			{
				IK->EffectorLocation = VectorValue(Desc.Effector, Snapshot);
				IK->JointTargetLocation = VectorValue(Desc.JointTarget, Snapshot);
				IK->Alpha = Value(Desc.Alpha, Snapshot);
			}
			break;
		case EAniMantisNodeKind::ModifyBone:
			if (FAnimNode_ModifyBone* Modify = static_cast<FAnimNode_ModifyBone*>(Controls[Index]))
			{
				Modify->Translation = VectorValue(Desc.Effector, Snapshot);
				const FVector Rotation = VectorValue(Desc.JointTarget, Snapshot);
				Modify->Rotation = FRotator(Rotation.X, Rotation.Y, Rotation.Z);
				Modify->Alpha = Value(Desc.Alpha, Snapshot);
			}
			break;
		case EAniMantisNodeKind::CopyBone:
			if (FAnimNode_CopyBone* Copy = static_cast<FAnimNode_CopyBone*>(Controls[Index]))
			{
				Copy->Alpha = Value(Desc.Alpha, Snapshot);
			}
			break;
		case EAniMantisNodeKind::HandIKRetarget:
			if (FAnimNode_HandIKRetargeting* Hands = static_cast<FAnimNode_HandIKRetargeting*>(Controls[Index]))
			{
				Hands->Alpha = Value(Desc.Alpha, Snapshot);
				Hands->HandFKWeight = FMath::Clamp(Value(Desc.X, Snapshot), 0.f, 1.f);
			}
			break;
		case EAniMantisNodeKind::AimOffset:
		{
			auto* Node = static_cast<FAniMantisNode_AimOffset*>(Base);
			Node->SetPosition(FVector(Value(Desc.X, Snapshot), Value(Desc.Y, Snapshot), 0.f));
			Node->Alpha = Value(Desc.Alpha, Snapshot);
			break;
		}
		default:
			break;
		}
	}
	for (int32 Rig = 0; Rig < ControlRigNodes.Num(); ++Rig)
	{
		const FAniMantisFloatBinding& Alpha = Descs[ControlRigNodes[Rig]].Alpha;
		if (Alpha.InputIndex != INDEX_NONE)
		{
			*ControlRigAlphas[Rig] = Value(Alpha, Snapshot);
		}
	}
}

void FAniMantisGraphInstance::ApplyRigVariables()
{
	for (const TPair<int32, FAniMantisNode_Layer*>& Pair : Layers)
	{
		if (Pair.Value->Linked)
		{
			Pair.Value->Linked->ApplyRigVariables();
		}
	}
	RigVariableSlots.SetNum(ControlRigNodes.Num());
	for (int32 Rig = 0; Rig < ControlRigNodes.Num(); ++Rig)
	{
		const FAniMantisNodeDesc& Desc = Definition->Nodes[ControlRigNodes[Rig]];
		if (Desc.RigVariables.IsEmpty())
		{
			continue;
		}
		UControlRig* ControlRig = static_cast<FAnimNode_ControlRig*>(Nodes[ControlRigNodes[Rig]].Get())->GetControlRig();
		if (!ControlRig)
		{
			continue;
		}
		// The variables' properties and memory, looked up by name once per rig instance (the node may recreate it).
		FAniMantisRigSlots& Slots = RigVariableSlots[Rig];
		if (Slots.Rig.Get() != ControlRig)
		{
			Slots.Rig = ControlRig;
			Slots.Entries.Reset(Desc.RigVariables.Num());
			for (const FAniMantisRigVariable& Variable : Desc.RigVariables)
			{
				// 5.8 hides the fields of FRigVMExternalVariable behind accessors; 5.6 and 5.7 expose them.
				const FRigVMExternalVariable External = ControlRig->GetPublicVariableByName(Variable.Name);
#if ENGINE_MAJOR_VERSION > 5 || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 8)
				const FProperty* Property = External.GetProperty();
				uint8* Memory = const_cast<uint8*>(External.GetMemory());
				const bool bIsArray = External.IsArray();
#else
				const FProperty* Property = External.Property;
				uint8* Memory = External.Memory;
				const bool bIsArray = External.bIsArray;
#endif
				Slots.Entries.Add({bIsArray ? nullptr : Property, bIsArray ? nullptr : Memory});
			}
		}
		for (int32 At = 0; At < Desc.RigVariables.Num() && At < Slots.Entries.Num(); ++At)
		{
			const FAniMantisRigVariable& Variable = Desc.RigVariables[At];
			const FProperty* Property = Slots.Entries[At].Key;
			uint8* Memory = Slots.Entries[At].Value;
			if (!Property || !Memory)
			{
				continue;
			}
			if (Variable.VectorInput != INDEX_NONE)
			{
				// A <vector> input into an FVector variable (hand IK targets, aim points).
				const FStructProperty* Struct = CastField<FStructProperty>(Property);
				if (Struct && Struct->Struct == TBaseStructure<FVector>::Get() && CurrentSnapshot.IsValidIndex(Variable.VectorInput + 2))
				{
					*reinterpret_cast<FVector*>(Memory) = FVector(CurrentSnapshot[Variable.VectorInput], CurrentSnapshot[Variable.VectorInput + 1], CurrentSnapshot[Variable.VectorInput + 2]);
				}
				continue;
			}
			const float Value = ReadBinding(Variable.Value);
			if (const FBoolProperty* Bool = CastField<FBoolProperty>(Property))
			{
				Bool->SetPropertyValue(Memory, Value > 0.5f);
			}
			else if (const FNumericProperty* Numeric = CastField<FNumericProperty>(Property))
			{
				if (Numeric->IsFloatingPoint())
				{
					Numeric->SetFloatingPointPropertyValue(Memory, Value);
				}
				else
				{
					Numeric->SetIntPropertyValue(Memory, static_cast<int64>(FMath::RoundToInt(Value)));
				}
			}
		}
	}
}

void FAniMantisGraphInstance::UpdateCaches()
{
	// One ordered pass settles caches inside caches; more passes only when a linked layer's input pose reached a cache of
	// this graph after it was settled (bounded).
	for (int32 Pass = 0; Pass <= Caches.Num(); ++Pass)
	{
		bool bAny = false;
		for (FAniMantisNode_Cache* Cache : Caches)
		{
			if (Cache->HasPendingUpdate())
			{
				Cache->PostGraphUpdate();
				bAny = true;
			}
		}
		if (!bAny)
		{
			return;
		}
	}
}

void FAniMantisGraphInstance::RecordRuntime()
{
	++UpdateSerial;
	if (!bRecordRuntime && !bReadsTurnCurves)
	{
		return;
	}
	const FAniMantisDefinition& Def = *Definition;
	for (FAniMantisNodeRuntime& Runtime : NodeRuntime)
	{
		Runtime.Weight = 0.f;
	}
	// Parents come before children only by authored convention, so walk from the output with an explicit stack.
	TArray<TPair<int32, float>, TInlineAllocator<32>> Stack;
	Stack.Add({Def.OutputNode, 1.f});
	TArray<int32, TInlineAllocator<8>> Children;
	while (!Stack.IsEmpty())
	{
		const TPair<int32, float> Item = Stack.Pop(EAllowShrinking::No);
		const int32 Index = Item.Key;
		const float Weight = Item.Value;
		// A branch that adds nothing is not walked (every shared-pose path was, zero-weight ones included).
		if (!FAnimWeight::IsRelevant(Weight))
		{
			continue;
		}
		NodeRuntime[Index].Weight += Weight;
		const FAniMantisNodeDesc& Desc = Def.Nodes[Index];
		switch (Desc.Kind)
		{
		case EAniMantisNodeKind::Blend2:
		{
			const float Alpha = FMath::Clamp(static_cast<FAnimNode_TwoWayBlend*>(Nodes[Index].Get())->Alpha, 0.f, 1.f);
			Stack.Add({Desc.ChildA, Weight * (1.f - Alpha)});
			Stack.Add({Desc.ChildB, Weight * Alpha});
			break;
		}
		case EAniMantisNodeKind::StateMachine:
		{
			const FAniMantisNode_StateMachine* Machine = Machines[Desc.MachineIndex];
			const FAniMantisMachineDesc& MachineDesc = Def.Machines[Desc.MachineIndex];
			for (int32 State = 0; State < MachineDesc.States.Num(); ++State)
			{
				Stack.Add({MachineDesc.States[State].PoseNode, Weight * Machine->Weights[State]});
			}
			break;
		}
		case EAniMantisNodeKind::Layer:
		{
			// The input pose has the weight the linked graph gives its input_pose (that graph walked itself inside this
			// update); with no graph linked the layer passes it through.
			const FAniMantisGraphInstance* Child = static_cast<const FAniMantisNode_Layer*>(Nodes[Index].Get())->Linked.Get();
			const float Through = !Child ? 1.f : Child->NodeRuntime.IsValidIndex(Child->InputPoseIndex) ? Child->NodeRuntime[Child->InputPoseIndex].Weight : 0.f;
			if (Desc.ChildA != INDEX_NONE && Through > 0.f)
			{
				Stack.Add({Desc.ChildA, Weight * Through});
			}
			break;
		}
		default:
			Def.GetChildren(Index, Children);
			for (const int32 Child : Children)
			{
				Stack.Add({Child, Weight});
			}
			break;
		}
	}
	if (bReadsTurnCurves)
	{
		// The turn clips' curves as the pose would carry them: each playing sequence's curve at its time, by weight. Read
		// from the assets on the update, so turn in place works whether or not (and before) the mesh evaluates.
		static const FName TurnYawWeightName(TEXT("TurnYawWeight"));
		static const FName RemainingTurnYawName(TEXT("RemainingTurnYaw"));
		float Weight = 0.f;
		float Remaining = 0.f;
		for (const int32 Index : TurnCurveNodes)
		{
			if (!FAnimWeight::IsRelevant(NodeRuntime[Index].Weight))
			{
				continue;
			}
			const FAnimNode_SequencePlayer_Standalone* Player = static_cast<const FAnimNode_SequencePlayer_Standalone*>(Nodes[Index].Get());
			if (const UAnimSequenceBase* Sequence = Player->GetSequence())
			{
				const FAnimExtractContext Context(static_cast<double>(Player->GetAccumulatedTime()));
				Weight += NodeRuntime[Index].Weight * Sequence->EvaluateCurveData(TurnYawWeightName, Context);
				Remaining += NodeRuntime[Index].Weight * Sequence->EvaluateCurveData(RemainingTurnYawName, Context);
			}
		}
		// Linked layer graphs computed theirs in their own update (inside this one), as if each were the whole pose.
		for (const TPair<int32, FAniMantisNode_Layer*>& Pair : Layers)
		{
			if (const FAniMantisGraphInstance* Child = Pair.Value->Linked.Get(); Child && FAnimWeight::IsRelevant(NodeRuntime[Pair.Key].Weight))
			{
				Weight += NodeRuntime[Pair.Key].Weight * Child->TurnYawWeight.load(std::memory_order_relaxed);
				Remaining += NodeRuntime[Pair.Key].Weight * Child->RemainingTurnYaw.load(std::memory_order_relaxed);
			}
		}
		TurnYawWeight.store(Weight, std::memory_order_relaxed);
		RemainingTurnYaw.store(Remaining, std::memory_order_relaxed);
	}
	if (!bRecordRuntime)
	{
		return;
	}
	for (int32 Index = 0; Index < Nodes.Num(); ++Index)
	{
		FAniMantisNodeRuntime& Runtime = NodeRuntime[Index];
		const EAniMantisNodeKind Kind = Def.Nodes[Index].Kind;
		Runtime.PlayerWeight = Def.IsAssetPlayer(Index) ? static_cast<const FAnimNode_AssetPlayerBase*>(Nodes[Index].Get())->GetCachedBlendWeight() : 0.f;
		if (Kind == EAniMantisNodeKind::Sequence || Kind == EAniMantisNodeKind::ClipPlayer)
		{
			Runtime.Time = static_cast<FAnimNode_SequencePlayer_Standalone*>(Nodes[Index].Get())->GetAccumulatedTime();
			if (Kind == EAniMantisNodeKind::ClipPlayer)
			{
				// Which of its clips plays (the index into `clips`).
				Runtime.PositionX = static_cast<float>(static_cast<const FAniMantisNode_ClipPlayer*>(Nodes[Index].Get())->Current);
			}
		}
		else if (Kind == EAniMantisNodeKind::BlendSpace || Kind == EAniMantisNodeKind::AimOffset)
		{
			const FVector Position = static_cast<FAnimNode_BlendSpacePlayer_Standalone*>(Nodes[Index].Get())->GetPosition();
			Runtime.PositionX = Position.X;
			Runtime.PositionY = Position.Y;
		}
	}
}

void FAniMantisGraphInstance::GatherNodes(TArray<FAnimNode_Base*>& OutNodes)
{
	OutNodes.Add(&Root);
	for (const TUniquePtr<FAnimNode_Base>& Node : Nodes)
	{
		OutNodes.Add(Node.Get());
	}
	for (const TUniquePtr<FAnimNode_Base>& Node : AuxNodes)
	{
		OutNodes.Add(Node.Get());
	}
}

bool FAniMantisGraphInstance::PlaysSlot(const FName Name) const
{
	bool bFound = false;
	ForEachGraph([Name, &bFound](const FAniMantisGraphInstance& Graph, const FString&) { bFound |= Graph.SlotNames.Contains(Name); });
	return bFound;
}
const FAnimNode_AssetPlayerBase* FAniMantisGraphInstance::MostRelevantAssetPlayer() const
{
	const FAnimNode_AssetPlayerBase* Best = nullptr;
	float BestWeight = 0.f;
	for (int32 Index = 0; Definition && Index < Nodes.Num(); ++Index)
	{
		if (Definition->IsAssetPlayer(Index))
		{
			const FAnimNode_AssetPlayerBase* Player = static_cast<const FAnimNode_AssetPlayerBase*>(Nodes[Index].Get());
			if (Player && Player->GetCachedBlendWeight() > BestWeight)
			{
				Best = Player;
				BestWeight = Player->GetCachedBlendWeight();
			}
		}
	}
	return Best;
}
