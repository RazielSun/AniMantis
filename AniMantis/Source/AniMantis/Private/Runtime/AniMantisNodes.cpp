// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Runtime/AniMantisNodes.h"
#include "Animation/BlendProfile.h"
#include "Animation/Skeleton.h"

#include "Animation/AnimInstanceProxy.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimMontageEvaluationState.h"
#include "UObject/Package.h"
#include "Animation/AnimNode_AssetPlayerBase.h"
#include "Animation/AnimNode_Inertialization.h"
#include "Animation/BlendSpace.h"
#include "AnimationRuntime.h"
#include "Animation/AnimRootMotionProvider.h"
#include "Runtime/AniMantisOffsetRoot.h"
#include "AniMantisLog.h"
#include "Runtime/AniMantisAnimInstanceProxy.h"
#include "Runtime/AniMantisGraphInstance.h"
#include "AnimationWarpingLibrary.h"
#include "AlphaBlend.h"
#include "BoneControllers/AnimNode_OffsetRootBone.h"
#include "Animation/AnimNodeMessages.h"

namespace
{
	/** FAnimationRuntime::BlendPosesTogether: 5.9 takes the attribute containers by pointer (the by-value list is deprecated). */
	void AniMantisBlendPosesTogether(TConstArrayView<FCompactPose> Poses, TConstArrayView<FBlendedCurve> Curves,
		TConstArrayView<UE::Anim::FStackAttributeContainer> Attributes, TConstArrayView<float> Weights, FAnimationPoseData& Out)
	{
#if ENGINE_MAJOR_VERSION > 5 || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 9)
		TArray<const UE::Anim::FStackAttributeContainer*, TInlineAllocator<8>> AttributePtrs;
		for (const UE::Anim::FStackAttributeContainer& Each : Attributes)
		{
			AttributePtrs.Add(&Each);
		}
		FAnimationRuntime::BlendPosesTogether(Poses, Curves, AttributePtrs, Weights, Out);
#else
		FAnimationRuntime::BlendPosesTogether(Poses, Curves, Attributes, Weights, Out);
#endif
	}
}

void FAniMantisNode_StateMachine::Setup(const FAniMantisMachineDesc& InDesc, FAniMantisGraphInstance& InOwner)
{
	Desc = &InDesc;
	Owner = &InOwner;
	const int32 Count = InDesc.States.Num();
	States.SetNum(Count);
	StatePlayers.SetNumZeroed(Count);
	StateLayers.SetNumZeroed(Count);
	StateSubtreePlayers.SetNum(Count);
	Weights.SetNumZeroed(Count);
	FromWeights.SetNumZeroed(Count);
}

void FAniMantisNode_StateMachine::Resume(const FAnimationUpdateContext& Context, const FName StateId, const float InStateTime)
{
	const int32 State = Desc ? Desc->FindState(StateId) : INDEX_NONE;
	if (State == INDEX_NONE)
	{
		return;
	}
	if (State != Current)
	{
		Current = State;
		for (float& Weight : Weights)
		{
			Weight = 0.f;
		}
		Weights[Current] = 1.f;
		BlendAlpha = 1.f;
		Crossfades.Reset();
		BaseState = Current;
		FAnimationInitializeContext InitContext(Context.AnimInstanceProxy, Context.SharedContext);
		States[Current].Initialize(InitContext);
	}
	StateTime = InStateTime;
}

void FAniMantisNode_StateMachine::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	FAnimNode_Base::Initialize_AnyThread(Context);
	Current = Desc && Desc->States.IsValidIndex(Desc->EntryState) ? Desc->EntryState : 0;
	StateTime = 0.f;
	BlendAlpha = 1.f;
	BlendDuration = 0.f;
	CrossfadeProfile = nullptr;
	TransitionCount = 0;
	Crossfades.Reset();
	BaseState = Current;
	for (float& Weight : Weights)
	{
		Weight = 0.f;
	}
	if (Weights.IsValidIndex(Current))
	{
		Weights[Current] = 1.f;
		States[Current].Initialize(Context);
	}
}

void FAniMantisNode_StateMachine::CacheBones_AnyThread(const FAnimationCacheBonesContext& Context)
{
	for (FPoseLink& State : States)
	{
		State.CacheBones(Context);
	}
}

float FAniMantisNode_StateMachine::ReadOperand(const FAniMantisOperand& Operand) const
{
	switch (Operand.Kind)
	{
	case EAniMantisOperandKind::Input:
		return Owner && Owner->CurrentSnapshot.IsValidIndex(Operand.InputIndex) ? Owner->CurrentSnapshot[Operand.InputIndex] : 0.f;
	case EAniMantisOperandKind::StateTime:
		return StateTime;
	case EAniMantisOperandKind::TimeRemaining:
		if (const FAnimNode_AssetPlayerBase* Player = StatePlayers.IsValidIndex(Current) ? StatePlayers[Current] : nullptr)
		{
			return FMath::Max(0.f, Player->GetCurrentAssetLength() - Player->GetCurrentAssetTime());
		}
		if (StateSubtreePlayers.IsValidIndex(Current) && !StateSubtreePlayers[Current].IsEmpty())
		{
			const FAnimNode_AssetPlayerBase* Best = nullptr;
			for (const FAnimNode_AssetPlayerBase* Each : StateSubtreePlayers[Current])
			{
				Best = !Best || Each->GetCachedBlendWeight() > Best->GetCachedBlendWeight() ? Each : Best;
			}
			return FMath::Max(0.f, Best->GetCurrentAssetLength() - Best->GetCurrentAssetTime());
		}
		// A linked layer's state: its most relevant asset player.
		if (const FAniMantisNode_Layer* Layer = StateLayers.IsValidIndex(Current) ? StateLayers[Current] : nullptr; Layer && Layer->Linked)
		{
			if (const FAnimNode_AssetPlayerBase* Player = Layer->Linked->MostRelevantAssetPlayer())
			{
				return FMath::Max(0.f, Player->GetCurrentAssetLength() - Player->GetCurrentAssetTime());
			}
		}
		return BIG_NUMBER;
	case EAniMantisOperandKind::SyncValid:
		return UpdateProxy && UpdateProxy->IsSyncGroupValid(Operand.Name) ? 1.f : 0.f;
	default:
		return Operand.Literal;
	}
}

bool FAniMantisNode_StateMachine::Passes(const FAniMantisTransitionDesc& Transition) const
{
	// OR of AND groups: a term with bOrBefore closes the running group.
	bool bAny = false;
	bool bGroup = true;
	for (int32 Index = 0; Index < Transition.Condition.Num(); ++Index)
	{
		const FAniMantisConditionTerm& Term = Transition.Condition[Index];
		if (Term.bOrBefore)
		{
			bAny = bAny || bGroup;
			bGroup = true;
		}
		const float Left = ReadOperand(Term.Left);
		bool bTerm = false;
		switch (Term.Compare)
		{
		case EAniMantisCompare::Truthy: bTerm = Left > 0.5f; break;
		case EAniMantisCompare::Greater: bTerm = Left > ReadOperand(Term.Right); break;
		case EAniMantisCompare::GreaterEqual: bTerm = Left >= ReadOperand(Term.Right); break;
		case EAniMantisCompare::Less: bTerm = Left < ReadOperand(Term.Right); break;
		case EAniMantisCompare::LessEqual: bTerm = Left <= ReadOperand(Term.Right); break;
		case EAniMantisCompare::Equal: bTerm = FMath::IsNearlyEqual(Left, ReadOperand(Term.Right)); break;
		case EAniMantisCompare::NotEqual: bTerm = !FMath::IsNearlyEqual(Left, ReadOperand(Term.Right)); break;
		}
		bGroup = bGroup && (bTerm != Term.bNot);
	}
	return bAny || bGroup;
}

void FAniMantisNode_StateMachine::EvaluateProfiledCrossfade(FPoseContext& Output, const TConstArrayView<int32> Active)
{
	// The pose being left: every other contributing state, by its share of what is not the target's.
	FPoseContext From(Output);
	TArray<FCompactPose, TInlineAllocator<8>> Poses;
	TArray<FBlendedCurve, TInlineAllocator<8>> Curves;
	TArray<UE::Anim::FStackAttributeContainer, TInlineAllocator<8>> Attributes;
	TArray<float, TInlineAllocator<8>> FromShares;
	float Total = 0.f;
	for (const int32 State : Active)
	{
		Total += State == Current ? 0.f : Weights[State];
	}
	for (const int32 State : Active)
	{
		if (State == Current)
		{
			continue;
		}
		FPoseContext Pose(Output);
		States[State].Evaluate(Pose);
		Poses.AddDefaulted_GetRef().MoveBonesFrom(Pose.Pose);
		Curves.AddDefaulted_GetRef().MoveFrom(Pose.Curve);
		Attributes.AddDefaulted_GetRef().MoveFrom(Pose.CustomAttributes);
		FromShares.Add(Total > 0.f ? Weights[State] / Total : 1.f / (Active.Num() - 1));
	}
	FAnimationPoseData FromData(From);
	AniMantisBlendPosesTogether(Poses, Curves, Attributes, FromShares, FromData);
	FPoseContext To(Output);
	States[Current].Evaluate(To);

	// Per bone: how far it has come towards the target (TimeFactor: its own duration; WeightFactor: a scaled weight).
	const float Elapsed = BlendAlpha * BlendDuration;
	const float Base = FMath::Max(CrossfadeBaseDuration, KINDA_SMALL_NUMBER);
	const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
	TArray<float> ToWeights;
	ToWeights.SetNumUninitialized(Output.Pose.GetNumBones());
	for (const FCompactPoseBoneIndex Bone : Output.Pose.ForEachBoneIndex())
	{
		const int32 SkeletonBone = Bones.GetSkeletonIndex(Bone);
		const float Scale = SkeletonBone == INDEX_NONE ? 1.f : CrossfadeProfile->GetBoneBlendScale(SkeletonBone);
		ToWeights[Bone.GetInt()] = FAlphaBlend::AlphaToBlendOption(CrossfadeProfile->GetMode() == EBlendProfileMode::TimeFactor
			? (Scale > KINDA_SMALL_NUMBER ? FMath::Clamp(Elapsed / (Base * Scale), 0.f, 1.f) : 1.f)
			: FMath::Clamp(Elapsed / Base * Scale, 0.f, 1.f), static_cast<EAlphaBlendOption>(BlendCurve));
	}
	const FAnimationPoseData FromConst(From);
	const FAnimationPoseData ToConst(To);
	FAnimationPoseData OutData(Output);
	FAnimationRuntime::BlendTwoPosesTogetherPerBone(FromConst, ToConst, ToWeights, OutData);
}

void FAniMantisNode_StateMachine::EvaluateCrossfadeStack(FPoseContext& Output)
{
	// Each state once, then BaseState under the crossfades, oldest first; a crossfade with a profile blends its bones
	// on their own clocks (TimeFactor: Base * scale; WeightFactor: a scaled weight), as before but per crossfade.
	TMap<int32, TUniquePtr<FPoseContext>> Poses;
	auto PoseOf = [this, &Output, &Poses](const int32 State) -> FPoseContext&
	{
		if (TUniquePtr<FPoseContext>* Found = Poses.Find(State))
		{
			return **Found;
		}
		TUniquePtr<FPoseContext>& Made = Poses.Add(State, MakeUnique<FPoseContext>(Output));
		States[State].Evaluate(*Made);
		return *Made;
	};
	FPoseContext Accumulated(Output);
	{
		const FPoseContext& Base = PoseOf(BaseState);
		Accumulated.Pose.CopyBonesFrom(Base.Pose);
		Accumulated.Curve.CopyFrom(Base.Curve);
		Accumulated.CustomAttributes.CopyFrom(Base.CustomAttributes);
	}
	const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
	TArray<float> ToWeights;
	ToWeights.SetNumUninitialized(Output.Pose.GetNumBones());
	for (const FCrossfade& Crossfade : Crossfades)
	{
		const EAlphaBlendOption Curve = static_cast<EAlphaBlendOption>(Crossfade.Curve);
		const float Elapsed = Crossfade.Alpha * Crossfade.Duration;
		const float Base = FMath::Max(Crossfade.BaseTime, KINDA_SMALL_NUMBER);
		for (const FCompactPoseBoneIndex Bone : Output.Pose.ForEachBoneIndex())
		{
			float Linear = Crossfade.Alpha;
			if (const UBlendProfile* Profile = Crossfade.Profile)
			{
				const int32 SkeletonBone = Bones.GetSkeletonIndex(Bone);
				const float Scale = SkeletonBone == INDEX_NONE ? 1.f : Profile->GetBoneBlendScale(SkeletonBone);
				Linear = Profile->GetMode() == EBlendProfileMode::TimeFactor
					? (Scale > KINDA_SMALL_NUMBER ? FMath::Clamp(Elapsed / (Base * Scale), 0.f, 1.f) : 1.f)
					: FMath::Clamp(Elapsed / Base * Scale, 0.f, 1.f);
			}
			ToWeights[Bone.GetInt()] = FAlphaBlend::AlphaToBlendOption(Linear, Curve);
		}
		FPoseContext Blended(Output);
		const FAnimationPoseData From(Accumulated);
		const FAnimationPoseData To(PoseOf(Crossfade.To));
		FAnimationPoseData BlendedData(Blended);
		FAnimationRuntime::BlendTwoPosesTogetherPerBone(From, To, ToWeights, BlendedData);
		Accumulated.Pose.CopyBonesFrom(Blended.Pose);
		Accumulated.Curve.CopyFrom(Blended.Curve);
		Accumulated.CustomAttributes.CopyFrom(Blended.CustomAttributes);
	}
	Output.Pose.CopyBonesFrom(Accumulated.Pose);
	Output.Curve.CopyFrom(Accumulated.Curve);
	Output.CustomAttributes.CopyFrom(Accumulated.CustomAttributes);
}

void FAniMantisNode_StateMachine::StartTransition(const FAnimationUpdateContext& Context, const FAniMantisTransitionDesc& Transition)
{
	const int32 Target = Transition.To;
	const bool bWasRelevant = FAnimWeight::IsRelevant(Weights[Target]);
	Current = Target;
	StateTime = 0.f;
	++TransitionCount;

	bool bInertialized = false;
	if (Transition.bInertialize)
	{
		if (UE::Anim::IInertializationRequester* Requester = Context.GetMessage<UE::Anim::IInertializationRequester>())
		{
			const int32 TransitionIndex = Desc ? static_cast<int32>(&Transition - Desc->Transitions.GetData()) : INDEX_NONE;
			Requester->RequestInertialization(Transition.BlendTime, TransitionProfiles.IsValidIndex(TransitionIndex) ? TransitionProfiles[TransitionIndex] : nullptr);
			bInertialized = true;
		}
		else
		{
			UE_LOG(LogAniMantis, Warning, TEXT("AniMantis: inertializing transition without an inertialize node; crossfading"));
		}
	}

	if (bInertialized || Transition.BlendTime <= KINDA_SMALL_NUMBER)
	{
		for (float& Weight : Weights)
		{
			Weight = 0.f;
		}
		Weights[Target] = 1.f;
		BlendAlpha = 1.f;
		BlendDuration = 0.f;
		Crossfades.Reset();
		BaseState = Target;
	}
	else
	{
		FromWeights = Weights;
		BlendAlpha = 0.f;
		BlendDuration = Transition.BlendTime;
		BlendCurve = Transition.BlendCurve;
		// A crossfade with a blend profile blends each bone on its own clock (time factors: the slowest bone sets
		// the crossfade's length) or by its own weight factor; Evaluate applies it.
		const int32 TransitionIndex = Desc ? static_cast<int32>(&Transition - Desc->Transitions.GetData()) : INDEX_NONE;
		CrossfadeProfile = TransitionProfiles.IsValidIndex(TransitionIndex) ? TransitionProfiles[TransitionIndex] : nullptr;
		CrossfadeBaseDuration = Transition.BlendTime;
		if (CrossfadeProfile && CrossfadeProfile->GetMode() == EBlendProfileMode::TimeFactor)
		{
			float Slowest = 1.f;
			for (int32 Entry = 0; Entry < CrossfadeProfile->GetNumBlendEntries(); ++Entry)
			{
				Slowest = FMath::Max(Slowest, CrossfadeProfile->GetEntryBlendScale(Entry));
			}
			BlendDuration = Transition.BlendTime * Slowest;
		}
		else if (CrossfadeProfile && CrossfadeProfile->GetMode() != EBlendProfileMode::WeightFactor)
		{
			CrossfadeProfile = nullptr; // a blend mask is not a crossfade profile
		}
		FCrossfade& Crossfade = Crossfades.AddDefaulted_GetRef();
		Crossfade.To = Target;
		Crossfade.Duration = BlendDuration;
		Crossfade.Curve = BlendCurve;
		Crossfade.Profile = CrossfadeProfile;
		Crossfade.BaseTime = Transition.BlendTime;
	}

	if (!bWasRelevant || bInertialized)
	{
		// A state that was not contributing restarts, as the stock state machine re-initializes a state on entry.
		FAnimationInitializeContext InitContext(Context.AnimInstanceProxy, Context.SharedContext);
		States[Target].Initialize(InitContext);
	}
}

void FAniMantisNode_StateMachine::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	if (!Desc || States.IsEmpty())
	{
		return;
	}
	UpdateProxy = Context.AnimInstanceProxy;
	ON_SCOPE_EXIT { UpdateProxy = nullptr; };
	// Back after an update without it (at zero weight), it starts over from its entry state, as the stock
	// machine's bReinitializeOnBecomingRelevant (default on) does. A state's entry initializes the machines in it, but
	// not past a cache (once per initialization, as an AnimBlueprint's cached pose); this reaches those too.
	const FGraphTraversalCounter& Counter = Context.AnimInstanceProxy->GetUpdateCounter();
	if (RelevancyCounter.HasEverBeenUpdated() && !RelevancyCounter.WasSynchronizedCounter(Counter))
	{
		FAnimationInitializeContext InitContext(Context.AnimInstanceProxy, Context.SharedContext);
		Initialize_AnyThread(InitContext);
	}
	RelevancyCounter.SynchronizeWith(Counter);

	for (const FAniMantisTransitionDesc& Transition : Desc->Transitions)
	{
		if ((Transition.From == Current || (Transition.From == INDEX_NONE && Transition.To != Current)) && Passes(Transition))
		{
			StartTransition(Context, Transition);
			break;
		}
	}

	const float DeltaTime = Context.GetDeltaTime();
	StateTime += DeltaTime;
	if (!Crossfades.IsEmpty())
	{
		// Every running crossfade advances; the newest finished one ends itself and all under it.
		for (FCrossfade& Crossfade : Crossfades)
		{
			Crossfade.Alpha = Crossfade.Duration > KINDA_SMALL_NUMBER ? FMath::Min(1.f, Crossfade.Alpha + DeltaTime / Crossfade.Duration) : 1.f;
		}
		for (int32 Index = Crossfades.Num() - 1; Index >= 0; --Index)
		{
			if (Crossfades[Index].Alpha >= 1.f)
			{
				BaseState = Crossfades[Index].To;
				Crossfades.RemoveAt(0, Index + 1);
				break;
			}
		}
		for (float& Weight : Weights)
		{
			Weight = 0.f;
		}
		float Remaining = 1.f;
		for (int32 Index = Crossfades.Num() - 1; Index >= 0; --Index)
		{
			const float Curved = FAlphaBlend::AlphaToBlendOption(Crossfades[Index].Alpha, static_cast<EAlphaBlendOption>(Crossfades[Index].Curve));
			Weights[Crossfades[Index].To] += Remaining * Curved;
			Remaining *= 1.f - Curved;
		}
		if (Weights.IsValidIndex(BaseState))
		{
			Weights[BaseState] += Remaining;
		}
		BlendAlpha = Crossfades.IsEmpty() ? 1.f : Crossfades.Last().Alpha;
	}

	for (int32 State = 0; State < States.Num(); ++State)
	{
		if (FAnimWeight::IsRelevant(Weights[State]))
		{
			States[State].Update(Context.FractionalWeightAndRootMotion(Weights[State], Weights[State]));
		}
		else
		{
			Weights[State] = 0.f;
		}
	}
}

void FAniMantisNode_StateMachine::Evaluate_AnyThread(FPoseContext& Output)
{
	TArray<int32, TInlineAllocator<8>> Active;
	for (int32 State = 0; State < Weights.Num(); ++State)
	{
		if (FAnimWeight::IsRelevant(Weights[State]))
		{
			Active.Add(State);
		}
	}
	if (Active.IsEmpty())
	{
		Output.ResetToRefPose();
		return;
	}
	if (Active.Num() == 1)
	{
		States[Active[0]].Evaluate(Output);
		return;
	}
	if (Crossfades.ContainsByPredicate([](const FCrossfade& Crossfade) { return Crossfade.Profile != nullptr; }))
	{
		EvaluateCrossfadeStack(Output);
		return;
	}
	if (CrossfadeProfile && BlendAlpha < 1.f && Active.Contains(Current))
	{
		EvaluateProfiledCrossfade(Output, Active);
		return;
	}

	TArray<FCompactPose, TInlineAllocator<8>> Poses;
	TArray<FBlendedCurve, TInlineAllocator<8>> Curves;
	TArray<UE::Anim::FStackAttributeContainer, TInlineAllocator<8>> Attributes;
	TArray<float, TInlineAllocator<8>> ActiveWeights;
	Poses.SetNum(Active.Num());
	Curves.SetNum(Active.Num());
	Attributes.SetNum(Active.Num());
	float Total = 0.f;
	for (const int32 State : Active)
	{
		Total += Weights[State];
	}
	for (int32 At = 0; At < Active.Num(); ++At)
	{
		FPoseContext Pose(Output);
		States[Active[At]].Evaluate(Pose);
		Poses[At].MoveBonesFrom(Pose.Pose);
		Curves[At].MoveFrom(Pose.Curve);
		Attributes[At].MoveFrom(Pose.CustomAttributes);
		ActiveWeights.Add(Weights[Active[At]] / Total);
	}
	FAnimationPoseData OutData(Output);
	AniMantisBlendPosesTogether(Poses, Curves, Attributes, ActiveWeights, OutData);
}

void FAniMantisNode_StateMachine::GatherDebugData(FNodeDebugData& DebugData)
{
	FString Line = TEXT("AniMantis StateMachine");
	if (Desc && Desc->States.IsValidIndex(Current))
	{
		Line += FString::Printf(TEXT(" (%s, %.2fs)"), *Desc->States[Current].Id.ToString(), StateTime);
	}
	DebugData.AddDebugItem(Line);
	for (int32 State = 0; State < States.Num(); ++State)
	{
		if (FAnimWeight::IsRelevant(Weights[State]))
		{
			States[State].GatherDebugData(DebugData.BranchFlow(Weights[State]));
		}
	}
}

void FAniMantisNode_AimOffset::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	FAnimNode_BlendSpacePlayer_Standalone::Initialize_AnyThread(Context);
	BasePose.Initialize(Context);
}

void FAniMantisNode_AimOffset::CacheBones_AnyThread(const FAnimationCacheBonesContext& Context)
{
	FAnimNode_BlendSpacePlayer_Standalone::CacheBones_AnyThread(Context);
	BasePose.CacheBones(Context);
}

void FAniMantisNode_AimOffset::UpdateAssetPlayer(const FAnimationUpdateContext& Context)
{
	ActualAlpha = 0.f;
	bLodEnabled = IsLODEnabled(Context.AnimInstanceProxy);
	if (bLodEnabled)
	{
		ActualAlpha = FMath::Clamp(Alpha, 0.f, 1.f);
		if (FAnimWeight::IsRelevant(ActualAlpha))
		{
			UpdateInternal(Context);
		}
	}
	BasePose.Update(Context);
}

void FAniMantisNode_AimOffset::Evaluate_AnyThread(FPoseContext& Output)
{
	BasePose.Evaluate(Output);
	if (bLodEnabled && FAnimWeight::IsRelevant(ActualAlpha) && GetBlendSpace())
	{
		FPoseContext Additive(Output);
		FAnimNode_BlendSpacePlayer_Standalone::Evaluate_AnyThread(Additive);
		FAnimationPoseData BaseData(Output);
		const FAnimationPoseData AdditiveData(Additive);
		FAnimationRuntime::AccumulateMeshSpaceRotationAdditiveToLocalPose(BaseData, AdditiveData, ActualAlpha);
		Output.Pose.NormalizeRotations();
	}
}

void FAniMantisNode_AimOffset::GatherDebugData(FNodeDebugData& DebugData)
{
	DebugData.AddDebugItem(FString::Printf(TEXT("AniMantis AimOffset alpha %.2f"), ActualAlpha));
	BasePose.GatherDebugData(DebugData);
}

namespace AniMantisInertializePrivate
{
	/** The request message the inertialize node scopes around its source's update. */
	class FRequester : public UE::Anim::IInertializationRequester
	{
	public:
		FRequester(const FAnimationBaseContext&, FAniMantisNode_Inertialize* InNode)
			: Node(*InNode)
		{
		}

	private:
		virtual void RequestInertialization(float InRequestedDuration, const UBlendProfile* InProfile) override
		{
			Node.Request(InRequestedDuration, InProfile);
		}

		virtual void RequestInertialization(const FInertializationRequest& InRequest) override
		{
			Node.Request(InRequest.Duration, InRequest.BlendProfile);
		}

		virtual void AddDebugRecord(const FAnimInstanceProxy&, int32) override
		{
		}

		virtual FName GetTag() const override
		{
			return NAME_None;
		}

		FAniMantisNode_Inertialize& Node;
	};

	FTransform BlendTransforms(const FTransform& A, const FTransform& B, const float Alpha)
	{
		FTransform Out;
		Out.SetTranslation(FMath::Lerp(A.GetTranslation(), B.GetTranslation(), Alpha));
		Out.SetRotation(FQuat::Slerp(A.GetRotation(), B.GetRotation(), Alpha).GetNormalized());
		Out.SetScale3D(FMath::Lerp(A.GetScale3D(), B.GetScale3D(), Alpha));
		return Out;
	}
}

void FAniMantisNode_Inertialize::Request(const float InDuration, const UBlendProfile* InProfile)
{
	// A zero-length request asks for no blend at all: it must not cancel a real one made in the same update (5.7 sends one
	// when a Sequencer montage ends, which would undo the slot's own exit request).
	if (!(InDuration > 0.f))
	{
		UE_LOG(LogAniMantis, Verbose, TEXT("AniMantis inertialize: ignored a %.2f s request"), InDuration);
		return;
	}
	// Several requests in one update: the shortest wins, as with the stock node.
	const float Clamped = InDuration;
	if (PendingDuration < 0.f || Clamped < PendingDuration)
	{
		PendingProfile = InProfile;
	}
	PendingDuration = PendingDuration < 0.f ? Clamped : FMath::Min(PendingDuration, Clamped);
}

void FAniMantisNode_Inertialize::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	FAnimNode_Base::Initialize_AnyThread(Context);
	Source.Initialize(Context);
	ResetHistory();
}

void FAniMantisNode_Inertialize::ResetDynamics(ETeleportType)
{
	// As the stock inertialization node: a dynamics reset (teleport, Sequencer stepping or holding a frame) keeps the pose
	// history and any blend in progress. Sequencer 5.7 resets dynamics on the frame a section ends, which used to drop
	// the history the section's exit blend needs.
}

void FAniMantisNode_Inertialize::ResetHistory()
{
	TimeSinceEvaluate = 0.f;
	Last.Reset();
	Prev.Reset();
	HistoryCount = 0;
	PendingDuration = -1.f;
	bActive = false;
	bStart = false;
}

void FAniMantisNode_Inertialize::TakeHistory(const FAniMantisNode_Inertialize& Other)
{
	if (Other.HistoryCount == 0 || Other.CachedBoneIndices != CachedBoneIndices)
	{
		return;
	}
	Last = Other.Last;
	Prev = Other.Prev;
	HistoryCount = Other.HistoryCount;
	HistoryDeltaTime = Other.HistoryDeltaTime;
	LastDeltaTime = Other.LastDeltaTime;
	TimeSinceEvaluate = Other.TimeSinceEvaluate;
	LastEvaluateInterval = Other.LastEvaluateInterval;
}

void FAniMantisNode_Inertialize::CacheBones_AnyThread(const FAnimationCacheBonesContext& Context)
{
	Source.CacheBones(Context);
	// Compact pose indices change with the required bones; history in the old layout is meaningless. A recalculation that
	// keeps the same bones (Sequencer restoring a mesh after a section) keeps the history, so a pending blend still works.
	const TArray<FBoneIndexType>& Bones = Context.AnimInstanceProxy->GetRequiredBones().GetBoneIndicesArray();
	if (Bones == CachedBoneIndices)
	{
		return;
	}
	if (HistoryCount > 0)
	{
		UE_LOG(LogAniMantis, Log, TEXT("AniMantis inertialize: required bones changed (%d -> %d), pose history dropped"), CachedBoneIndices.Num(), Bones.Num());
	}
	CachedBoneIndices = Bones;
	Last.Reset();
	Prev.Reset();
	HistoryCount = 0;
	bActive = false;
}

void FAniMantisNode_Inertialize::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	{
		UE::Anim::TScopedGraphMessage<AniMantisInertializePrivate::FRequester> Message(Context, Context, this);
		Source.Update(Context);
	}
	LastDeltaTime = Context.GetDeltaTime();
	// The history is the last evaluated output. Updates without evaluation (URO, an unrendered mesh that only ticks its
	// pose, a server) age it: past MaxHistoryAge it is no pose to blend from (an NPC would slide back to it).
	TimeSinceEvaluate += LastDeltaTime;
	// Under URO a far NPC evaluates every few updates by design; its history is as old as that interval. The
	// limit follows the observed evaluation interval (twice it, at most MaxHistoryAgeCap), never below MaxHistoryAge.
	const float MaxAge = FMath::Clamp(2.f * LastEvaluateInterval, MaxHistoryAge, MaxHistoryAgeCap);
	if (TimeSinceEvaluate > MaxAge && (HistoryCount > 0 || bActive))
	{
		Last.Reset();
		Prev.Reset();
		HistoryCount = 0;
		bActive = false;
	}
	if (bActive)
	{
		Elapsed += LastDeltaTime;
		float Longest = Duration;
		for (const float BoneDuration : BoneDurations)
		{
			Longest = FMath::Max(Longest, BoneDuration);
		}
		if (Elapsed >= Longest)
		{
			bActive = false;
		}
	}
}

void FAniMantisNode_Inertialize::Evaluate_AnyThread(FPoseContext& Output)
{
	using namespace AniMantisInertializePrivate;
	// Requests are taken here, not at the end of Update, as the stock node does: a requester under a cache
	// (a machine, a layer blend, a clip player repick) updates after this node, in the root's cache pass.
	if (PendingDuration >= 0.f)
	{
		if (PendingDuration > KINDA_SMALL_NUMBER && HistoryCount > 0)
		{
			Duration = PendingDuration;
			Profile = PendingProfile;
			BoneDurations.Reset();
			Elapsed = 0.f;
			bActive = true;
			bStart = true;
		}
		PendingDuration = -1.f;
		PendingProfile = nullptr;
	}
	Source.Evaluate(Output);
	const int32 NumBones = Output.Pose.GetNumBones();

	if (bStart)
	{
		bStart = false;
		if (Last.Num() != NumBones)
		{
			bActive = false;
		}
		else
		{
			From = Last;
			BoneDurations.Reset();
			if (Profile)
			{
				// Per bone blend times from the profile, as the stock inertialization reads them (skeleton bones -> compact).
				const FBoneContainer& Required = Output.AnimInstanceProxy->GetRequiredBones();
				const USkeleton* Skeleton = Required.GetSkeletonAsset();
				TCustomBoneIndexArray<float, FSkeletonPoseBoneIndex> SkeletonDurations;
				SkeletonDurations.SetNumUninitialized(Skeleton ? Skeleton->GetReferenceSkeleton().GetNum() : 0);
				if (Skeleton)
				{
					Profile->FillSkeletonBoneDurationsArray(SkeletonDurations, Duration, Skeleton);
					BoneDurations.SetNumUninitialized(NumBones);
					for (const FCompactPoseBoneIndex Bone : Output.Pose.ForEachBoneIndex())
					{
						const FSkeletonPoseBoneIndex SkeletonBone = Required.GetSkeletonPoseIndexFromCompactPoseIndex(Bone);
						BoneDurations[Bone.GetInt()] = SkeletonDurations.IsValidIndex(SkeletonBone.GetInt()) ? FMath::Max(0.f, SkeletonDurations[SkeletonBone.GetInt()]) : Duration;
					}
				}
			}
			LinearVelocity.SetNumZeroed(NumBones);
			AngularVelocity.SetNumZeroed(NumBones);
			if (bExtrapolate && HistoryCount > 1 && Prev.Num() == NumBones && HistoryDeltaTime > KINDA_SMALL_NUMBER)
			{
				const float InvDt = 1.f / HistoryDeltaTime;
				for (int32 Bone = 0; Bone < NumBones; ++Bone)
				{
					LinearVelocity[Bone] = (Last[Bone].GetTranslation() - Prev[Bone].GetTranslation()) * InvDt;
					FQuat Delta = Last[Bone].GetRotation() * Prev[Bone].GetRotation().Inverse();
					Delta.EnforceShortestArcWith(FQuat::Identity);
					AngularVelocity[Bone] = Delta.ToRotationVector() * InvDt;
				}
			}
		}
	}

	if (bActive && From.Num() == NumBones)
	{
		// Velocity decays with a half-life of a quarter of the blend; the offset is its integral over the elapsed time.
		// With a blend profile every bone has its own blend time.
		auto BlendOf = [this](const float BoneDuration, float& OutIntegral)
		{
			const float HalfLife = FMath::Max(BoneDuration * 0.25f, 0.01f);
			const float Lambda = 0.69314718f / HalfLife;
			OutIntegral = (1.f - FMath::Exp(-Lambda * Elapsed)) / Lambda;
			return FMath::SmoothStep(0.f, 1.f, BoneDuration > 0.f ? Elapsed / BoneDuration : 1.f);
		};
		float SharedIntegral = 0.f;
		const float SharedAlpha = BlendOf(Duration, SharedIntegral);
		const bool bPerBone = BoneDurations.Num() == NumBones;
		for (const FCompactPoseBoneIndex Bone : Output.Pose.ForEachBoneIndex())
		{
			const int32 Index = Bone.GetInt();
			float Integral = SharedIntegral;
			const float Alpha = bPerBone ? BlendOf(BoneDurations[Index], Integral) : SharedAlpha;
			FTransform Extrapolated = From[Index];
			if (bExtrapolate)
			{
				Extrapolated.AddToTranslation(LinearVelocity[Index] * Integral);
				Extrapolated.SetRotation((FQuat::MakeFromRotationVector(AngularVelocity[Index] * Integral) * From[Index].GetRotation()).GetNormalized());
			}
			Output.Pose[Bone] = BlendTransforms(Extrapolated, Output.Pose[Bone], Alpha);
		}
	}

	// History of the final (blended) output: the next request starts from what was actually shown.
	Swap(Prev, Last);
	Last.SetNumUninitialized(NumBones);
	for (const FCompactPoseBoneIndex Bone : Output.Pose.ForEachBoneIndex())
	{
		Last[Bone.GetInt()] = Output.Pose[Bone];
	}
	// Time between the two history poses: the updates since the previous evaluation, not just the last one.
	HistoryDeltaTime = TimeSinceEvaluate;
	// A long gap (off screen) is not the URO rhythm: only intervals within the cap count.
	if (TimeSinceEvaluate > 0.f && TimeSinceEvaluate <= 0.5f * MaxHistoryAgeCap)
	{
		LastEvaluateInterval = TimeSinceEvaluate;
	}
	TimeSinceEvaluate = 0.f;
	HistoryCount = FMath::Min(HistoryCount + 1, 2);
}

void FAniMantisNode_Inertialize::GatherDebugData(FNodeDebugData& DebugData)
{
	DebugData.AddDebugItem(FString::Printf(TEXT("AniMantis Inertialize (%s) %s"), bExtrapolate ? TEXT("dead") : TEXT("freeze"),
		bActive ? *FString::Printf(TEXT("%.2f / %.2f s"), Elapsed, Duration) : TEXT("idle")));
	Source.GatherDebugData(DebugData);
}
float AniMantisOffsetRoot::Step(float Offset, const float ComponentYawDelta, float ClipYaw, const bool bHold, const float HalfLife,
	const float MaxYaw, const float DeltaSeconds, const float HoldHalfLife)
{
	if (!FMath::IsFinite(Offset) || !FMath::IsFinite(ComponentYawDelta) || !FMath::IsFinite(ClipYaw) || !FMath::IsFinite(DeltaSeconds))
	{
		return 0.f;
	}
	// The component turned: the root keeps its world yaw.
	Offset = FRotator::NormalizeAxis(Offset - ComponentYawDelta);
	if (bHold)
	{
		// Only towards the component: a clip turning further than the
		// offset, or the other way, does not turn the root.
		ClipYaw = Offset < 0.f ? FMath::Clamp(ClipYaw, 0.f, -Offset) : FMath::Clamp(ClipYaw, -Offset, 0.f);
		Offset += ClipYaw;
	}
	else
	{
		Offset = FRotator::NormalizeAxis(Offset + ClipYaw);
	}
	// The stock damper (UE::Anim::OffsetRootBone::DamperImplicit); held, only by HoldHalfLife when it is set.
	if (const float Life = bHold ? HoldHalfLife : HalfLife; bHold ? HoldHalfLife > 0.f : HalfLife >= 0.f)
	{
		const float Clamped = FMath::Max(Life, DeltaSeconds);
		const float Alpha = Clamped > KINDA_SMALL_NUMBER ? FMath::Clamp(1.f - FMath::InvExpApprox(0.69314718056f * DeltaSeconds / (Clamped + 1e-8f)), 0.f, 1.f) : 1.f;
		Offset *= 1.f - Alpha;
	}
	const float Limit = FMath::Clamp(MaxYaw, 0.f, 180.f);
	Offset = FMath::Clamp(Offset, -Limit, Limit);
	return FMath::Abs(Offset) < 0.01f ? 0.f : Offset;
}

FVector2D AniMantisOffsetRoot::StepTranslation(const FVector2D& Offset, const FVector2D& ComponentDelta, const FVector2D& ClipDelta,
	const float HalfLife, const float MaxDistance, const float DeltaSeconds, const float TeleportDistance)
{
	if (Offset.ContainsNaN() || ComponentDelta.ContainsNaN() || ClipDelta.ContainsNaN() || !FMath::IsFinite(DeltaSeconds)
		|| ComponentDelta.Size() > TeleportDistance)
	{
		return FVector2D::ZeroVector;
	}
	// The component moved on: the root stays; the clip's root motion moves the root.
	FVector2D Next = Offset - ComponentDelta + ClipDelta;
	if (HalfLife > 0.f)
	{
		const float Life = FMath::Max(HalfLife, DeltaSeconds);
		Next *= 1.f - FMath::Clamp(1.f - FMath::InvExpApprox(0.69314718056f * DeltaSeconds / (Life + 1e-8f)), 0.f, 1.f);
	}
	Next = Next.GetClampedToMaxSize(FMath::Max(MaxDistance, 0.f));
	return Next.Size() < 0.01f ? FVector2D::ZeroVector : Next;
}

void FAniMantisNode_OffsetRoot::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	FAnimNode_Base::Initialize_AnyThread(Context);
	OffsetYaw = 0.f;
	OffsetTranslation = FVector2D::ZeroVector;
	bHasLastYaw = false;
	bPendingStep = false;
	Source.Initialize(Context);
}

void FAniMantisNode_OffsetRoot::CacheBones_AnyThread(const FAnimationCacheBonesContext& Context)
{
	Source.CacheBones(Context);
}

void FAniMantisNode_OffsetRoot::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	const FTransform& Component = Context.AnimInstanceProxy->GetComponentTransform();
	const float ComponentYaw = static_cast<float>(Component.Rotator().Yaw);
	const float YawStep = bHasLastYaw ? FRotator::NormalizeAxis(ComponentYaw - LastComponentYaw) : 0.f;
	LastComponentYaw = ComponentYaw;
	const FVector2D Location(Component.GetLocation());
	const FVector2D MoveStep = bHasLastYaw ? Location - LastComponentLocation : FVector2D::ZeroVector;
	LastComponentLocation = Location;
	PendingComponentRotation = Component.GetRotation();
	bHasLastYaw = true;
	// Updates the evaluation has not consumed yet add up: an update without an evaluation (rate optimizations,
	// a skipped evaluation) would otherwise drop its turn and move, and the root would drift off by them.
	PendingComponentDelta = bPendingStep ? PendingComponentDelta + YawStep : YawStep;
	PendingComponentMove = bPendingStep ? PendingComponentMove + MoveStep : MoveStep;
	PendingDeltaSeconds = bPendingStep ? PendingDeltaSeconds + Context.GetDeltaTime() : Context.GetDeltaTime();
	bPendingStep = true;
	// The root's world transform for the stock warping and steering nodes under it (the stock Offset Root Bone's message).
	const FTransform Root(Component.GetRotation() * FRotator(0.f, OffsetYaw, 0.f).Quaternion(), Component.GetLocation() + FVector(OffsetTranslation, 0.0));
	UE::Anim::TScopedGraphMessage<UE::AnimationWarping::FRootOffsetProvider> RootMessage(Context, Root);
	Source.Update(Context);
}

void FAniMantisNode_OffsetRoot::Evaluate_AnyThread(FPoseContext& Output)
{
	Source.Evaluate(Output);
	if (bPendingStep)
	{
		// One step per update (a second evaluation of the same update applies the same offset).
		bPendingStep = false;
		float ClipYaw = 0.f;
		FTransform RootMotion = FTransform::Identity;
		if (const UE::Anim::IAnimRootMotionProvider* Provider = UE::Anim::IAnimRootMotionProvider::Get();
			Provider && Provider->ExtractRootMotion(Output.CustomAttributes, RootMotion))
		{
			ClipYaw = static_cast<float>(RootMotion.GetRotation().Rotator().Yaw);
		}
		if (TranslationHalfLife > 0.f)
		{
			// The clip's root motion is in the root's space: to world by the component's rotation and the yaw offset.
			const FQuat RootWorld = PendingComponentRotation * FRotator(0.f, OffsetYaw, 0.f).Quaternion();
			const FVector2D ClipMove(RootWorld.RotateVector(RootMotion.GetTranslation()));
			// Pulled back quickly while the component moves (the motion hides it), slowly while it stands (planted feet).
			const bool bStill = PendingDeltaSeconds > 0.f && PendingComponentMove.Size() / PendingDeltaSeconds < 10.0;
			const float PullHalfLife = bStill && TranslationHoldHalfLife > 0.f ? TranslationHoldHalfLife : TranslationHalfLife;
			OffsetTranslation = AniMantisOffsetRoot::StepTranslation(OffsetTranslation, PendingComponentMove, ClipMove, PullHalfLife,
				MaxTranslation, PendingDeltaSeconds);
		}
		OffsetYaw = AniMantisOffsetRoot::Step(OffsetYaw, PendingComponentDelta, ClipYaw, Hold > 0.5f, HalfLife, MaxYaw, PendingDeltaSeconds, HoldHalfLife);
		if (Release > 0.5f)
		{
			const float Keep = FMath::InvExpApprox(0.69314718056f * PendingDeltaSeconds / 0.05f);
			OffsetYaw = FMath::Abs(OffsetYaw * Keep) < 0.01f ? 0.f : OffsetYaw * Keep;
			OffsetTranslation = OffsetTranslation.Size() * Keep < 0.01f ? FVector2D::ZeroVector : OffsetTranslation * Keep;
		}
	}
	if ((OffsetYaw != 0.f || !OffsetTranslation.IsZero()) && Output.Pose.GetNumBones() > 0)
	{
		FTransform& Root = Output.Pose[FCompactPoseBoneIndex(0)];
		Root.SetRotation((FRotator(0.f, OffsetYaw, 0.f).Quaternion() * Root.GetRotation()).GetNormalized());
		if (!OffsetTranslation.IsZero())
		{
			Root.AddToTranslation(PendingComponentRotation.UnrotateVector(FVector(OffsetTranslation, 0.0)));
		}
	}
}

void FAniMantisNode_OffsetRoot::GatherDebugData(FNodeDebugData& DebugData)
{
	DebugData.AddDebugItem(FString::Printf(TEXT("AniMantis OffsetRoot yaw %.1f (%s, half-life %.2f, max %.0f)"), OffsetYaw,
		Hold > 0.5f ? TEXT("hold") : TEXT("interpolate"), HalfLife, MaxYaw));
	Source.GatherDebugData(DebugData);
}

FBlendStackAnimPlayer* FAniMantisNode_ClipInput::GetPlayer() const
{
	return Stack && Stack->SampleGraphExecutionHelpers.IsValidIndex(Sample) ? Stack->SampleGraphExecutionHelpers[Sample].Player : nullptr;
}

void FAniMantisNode_ClipInput::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	if (FBlendStackAnimPlayer* Player = GetPlayer())
	{
		Player->Update_AnyThread(Context);
	}
}

void FAniMantisNode_ClipInput::Evaluate_AnyThread(FPoseContext& Output)
{
	if (FBlendStackAnimPlayer* Player = GetPlayer())
	{
		Player->Evaluate_AnyThread(Output);
	}
	else
	{
		Output.ResetToRefPose();
	}
}

void FAniMantisNode_ClipGraph::Setup(const FAniMantisNodeDesc& Desc, FAnimNode_BlendStack_Standalone* InStack, const int32 InSample,
	const FAniMantisClipGraphParams* InParams)
{
	Input.Stack = InStack;
	Input.Sample = InSample;
	Params = InParams;
	bSteer = Desc.bClipSteer;
	bTurn = Desc.bClipTurn;
	bWarp = !Desc.ClipWarpCurve.IsNone();
	bSpeed = Desc.bClipRate;
	WarpCurve = Desc.ClipWarpCurve;
	TurnCurve = Desc.ClipTurnCurve;
	SpeedCurve = Desc.ClipSpeedCurve;
	SpeedAlphaCurve = Desc.ClipSpeedAlphaCurve;
	// Steering: a bool alpha blended over ClipSteerBlend, the newest clip only.
	Steer.AlphaInputType = EAnimAlphaInputType::Bool;
	Steer.AlphaBoolBlend.BlendInTime = Desc.ClipSteerBlend;
	Steer.AlphaBoolBlend.BlendOutTime = Desc.ClipSteerBlend;
	Steer.ProceduralTargetTime = Desc.ClipSteerTime;
	Steer.AnimatedTargetTime = Desc.ClipSteerLookAhead;
	Steer.DisableSteeringBelowSpeed = Desc.ClipSteerMinSpeed;
	// Its second Steering (turn in place): no procedural correction, any speed; a curve alpha or a bool one.
	Turn.ProceduralTargetTime = 1000000.f;
	Turn.AnimatedTargetTime = Desc.ClipTurnLookAhead;
	Turn.DisableSteeringBelowSpeed = -1.f;
	if (TurnCurve.IsNone())
	{
		Turn.AlphaInputType = EAnimAlphaInputType::Bool;
		Turn.AlphaBoolBlend.BlendInTime = Desc.ClipSteerBlend;
		Turn.AlphaBoolBlend.BlendOutTime = Desc.ClipSteerBlend;
	}
	// Its OrientationWarping: graph mode toward the locomotion direction, in the root's space (the offset root's).
	Warp.Mode = EWarpingEvaluationMode::Graph;
	Warp.TargetTime = 0.f;
	Warp.LocomotionAngleDeltaThreshold = Desc.ClipWarpThreshold;
	Warp.RotationInterpSpeed = Desc.ClipWarpInterp;
	Warp.WarpingSpace = EOrientationWarpingSpace::RootBoneTransform;
	for (const FName Bone : Desc.ClipWarpSpine)
	{
		Warp.SpineBones.AddDefaulted_GetRef().BoneName = Bone;
	}
	Warp.IKFootRootBone.BoneName = Desc.ClipWarpFootRoot;
	for (const FName Bone : Desc.ClipWarpFeet)
	{
		Warp.IKFootBones.AddDefaulted_GetRef().BoneName = Bone;
	}

	ToComponent.LocalPose.SetLinkNode(&Input);
	FAnimNode_Base* Last = &ToComponent;
	auto Chain = [&Last](FAnimNode_SkeletalControlBase& Control)
	{
		Control.ComponentPose.SetLinkNode(Last);
		Last = &Control;
	};
	if (bSteer)
	{
		Chain(Steer);
	}
	if (bTurn)
	{
		Chain(Turn);
	}
	if (bWarp)
	{
		Chain(Warp);
		Chain(Reset);
	}
	ToLocal.ComponentPose.SetLinkNode(Last);
}

void FAniMantisNode_ClipGraph::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	FBlendStackAnimPlayer* Player = Input.GetPlayer();
	const UAnimSequenceBase* Clip = Player ? Cast<UAnimSequenceBase>(Player->GetAnimationAsset()) : nullptr;
	const float Time = Player ? Player->GetCurrentAssetTime() : 0.f;
	auto CurveAt = [Clip, Time](const FName Name, float& Out)
	{
		// The library writes 0 to its out value when the clip lacks the curve: Out keeps its default then.
		float Value = 0.f;
		if (Clip && !Name.IsNone() && UAnimationWarpingLibrary::GetCurveValueFromAnimation(Clip, Name, Time, Value))
		{
			Out = Value;
			return true;
		}
		return false;
	};
	const FAniMantisClipGraphParams Live = Params ? *Params : FAniMantisClipGraphParams();
	if (bSpeed && Player)
	{
		// Play rate: the clip's speed curve against the character's, by its warping curve.
		float Alpha = 0.f;
		float ClipSpeed = 0.f;
		float Rate = 1.f;
		if (CurveAt(SpeedAlphaCurve, Alpha) && CurveAt(SpeedCurve, ClipSpeed))
		{
			float Max = 1.25f;
			float Min = 0.75f;
			CurveAt(TEXT("MaxDynamicPlayRate"), Max);
			CurveAt(TEXT("MinDynamicPlayRate"), Min);
			Rate = FMath::Lerp(1.f, FMath::Clamp(Live.Speed / FMath::Clamp(ClipSpeed, 1.f, 999.f), Min, Max), Alpha);
		}
		Player->UpdatePlayRate(Rate);
	}
	const FQuat Target = FRotator(0.f, Live.SteerYaw, 0.f).Quaternion();
	if (bSteer)
	{
		Steer.bAlphaBoolEnabled = Live.bSteerOn && Player && Player->IsActive();
		Steer.TargetOrientation = Target;
		Steer.CurrentAnimAsset = const_cast<UAnimSequenceBase*>(Clip);
		Steer.CurrentAnimAssetTime = Time;
	}
	if (bTurn)
	{
		Turn.TargetOrientation = Target;
		Turn.CurrentAnimAsset = const_cast<UAnimSequenceBase*>(Clip);
		Turn.CurrentAnimAssetTime = Time;
		if (TurnCurve.IsNone())
		{
			Turn.bAlphaBoolEnabled = Live.TurnOn > 0.5f;
		}
		else
		{
			float Curve = 0.f;
			CurveAt(TurnCurve, Curve);
			Turn.Alpha = Curve * Live.TurnOn;
		}
	}
	if (bWarp)
	{
		float Alpha = 0.f;
		CurveAt(WarpCurve, Alpha);
		Warp.Alpha = Alpha;
		Warp.LocomotionDirection = Live.WarpDirection;
	}
	ToLocal.Update_AnyThread(Context);
}

void FAniMantisNode_ClipGraph::GatherDebugData(FNodeDebugData& DebugData)
{
	DebugData.AddDebugItem(FString::Printf(TEXT("AniMantis ClipGraph %d%s%s%s"), Input.Sample, bSteer ? TEXT(" steer") : TEXT(""),
		bTurn ? TEXT(" turn") : TEXT(""), bWarp ? TEXT(" warp") : TEXT("")));
	ToLocal.ComponentPose.GatherDebugData(DebugData);
}

void FAniMantisNode_LookAt::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	FAnimNode_Base::Initialize_AnyThread(Context);
	// A re-entered node fades in again, as a fresh one does.
	SmoothedAlpha = 0.f;
	Source.Initialize(Context);
}

void FAniMantisNode_LookAt::CacheBones_AnyThread(const FAnimationCacheBonesContext& Context)
{
	Source.CacheBones(Context);
	Bones.Reset();
	const FBoneContainer& Required = Context.AnimInstanceProxy->GetRequiredBones();
	for (const FName Name : BoneNames)
	{
		const int32 SkeletonIndex = Required.GetPoseBoneIndexForBoneName(Name);
		if (SkeletonIndex != INDEX_NONE)
		{
			const FCompactPoseBoneIndex Compact = Required.MakeCompactPoseIndex(FMeshPoseBoneIndex(SkeletonIndex));
			if (Compact != INDEX_NONE)
			{
				Bones.Add(Compact);
			}
		}
	}
	Bones.Sort([](const FCompactPoseBoneIndex& A, const FCompactPoseBoneIndex& B) { return A.GetInt() < B.GetInt(); });
}

void FAniMantisNode_LookAt::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	bLodEnabled = IsLODEnabled(Context.AnimInstanceProxy);
	if (BlendSeconds > 0.f)
	{
		SmoothedAlpha = FMath::FInterpConstantTo(SmoothedAlpha, FMath::Clamp(Alpha, 0.f, 1.f), Context.GetDeltaTime(), 1.f / BlendSeconds);
	}
	Source.Update(Context);
}

void FAniMantisNode_LookAt::Evaluate_AnyThread(FPoseContext& Output)
{
	Source.Evaluate(Output);
	const float Weight = BlendSeconds > 0.f ? SmoothedAlpha : FMath::Clamp(Alpha, 0.f, 1.f);
	if (!bLodEnabled || Bones.IsEmpty() || !FAnimWeight::IsRelevant(Weight))
	{
		return;
	}
	if (!bTarget && FMath::IsNearlyZero(FMath::Clamp(Yaw, -Limit, Limit) * Weight) && FMath::IsNearlyZero(FMath::Clamp(Pitch, -Limit, Limit) * Weight))
	{
		return; // nothing to turn: skip the component-space round trip
	}
	// Copy in (not move): the conversion back writes the root into Output.Pose before taking the moved pose.
	FCSPose<FCompactPose> ComponentPose;
	ComponentPose.InitPose(Output.Pose);
	float WantYaw = Yaw;
	float WantPitch = Pitch;
	if (bTarget)
	{
		// The target in component space, seen from the last bone of the chain (the head), against the mesh's forward axis.
		const FVector Origin = ComponentPose.GetComponentSpaceTransform(Bones.Last()).GetLocation();
		const FVector To = Output.AnimInstanceProxy->GetComponentTransform().InverseTransformPosition(Target) - Origin;
		const FVector Flat(To.X, To.Y, 0.0);
		if (To.IsNearlyZero())
		{
			return;
		}
		WantYaw = FMath::RadiansToDegrees(FMath::Atan2(FVector::CrossProduct(Forward, Flat).Z, FVector::DotProduct(Forward, Flat)));
		WantPitch = FMath::RadiansToDegrees(FMath::Atan2(To.Z, Flat.Size()));
		// Reading the head's transform cached the component-space transforms of the whole chain; a cached child would not
		// follow its parent's turn below (the chain would turn the head by one share only). Start from a fresh pose.
		ComponentPose.InitPose(Output.Pose);
	}
	const float TotalYaw = FMath::Clamp(WantYaw, -Limit, Limit) * Weight;
	const float TotalPitch = FMath::Clamp(WantPitch, -Limit, Limit) * Weight;
	if (!FMath::IsFinite(TotalYaw) || !FMath::IsFinite(TotalPitch) || (FMath::IsNearlyZero(TotalYaw) && FMath::IsNearlyZero(TotalPitch)))
	{
		return;
	}
	const float Share = 1.f / Bones.Num();
	// Positive yaw turns towards the actor's right (about +Z); positive pitch raises the forward axis towards +Z.
	const FQuat YawStep(FVector::UpVector, FMath::DegreesToRadians(TotalYaw * Share));
	const FVector PitchAxis = FVector::CrossProduct(Forward, FVector::UpVector).GetSafeNormal();
	const FQuat PitchStep(PitchAxis, FMath::DegreesToRadians(TotalPitch * Share));
	const FQuat Step = YawStep * PitchStep;

	for (const FCompactPoseBoneIndex Bone : Bones)
	{
		FTransform Transform = ComponentPose.GetComponentSpaceTransform(Bone);
		Transform.SetRotation((Step * Transform.GetRotation()).GetNormalized());
		ComponentPose.SetComponentSpaceTransform(Bone, Transform);
	}
	FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(ComponentPose), Output.Pose);
}

void FAniMantisNode_LookAt::GatherDebugData(FNodeDebugData& DebugData)
{
	DebugData.AddDebugItem(bTarget ? FString::Printf(TEXT("AniMantis LookAt target %s alpha %.2f (%d bones)"), *Target.ToCompactString(), Alpha, Bones.Num())
		: FString::Printf(TEXT("AniMantis LookAt yaw %.1f pitch %.1f alpha %.2f (%d bones)"), Yaw, Pitch, Alpha, Bones.Num()));
	Source.GatherDebugData(DebugData);
}

void FAniMantisNode_AimWeapon::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	FAnimNode_Base::Initialize_AnyThread(Context);
	Source.Initialize(Context);
}

void FAniMantisNode_AimWeapon::CacheBones_AnyThread(const FAnimationCacheBonesContext& Context)
{
	Source.CacheBones(Context);
	const FBoneContainer& Required = Context.AnimInstanceProxy->GetRequiredBones();
	auto Find = [&Required](const FName Name)
	{
		const int32 SkeletonIndex = Required.GetPoseBoneIndexForBoneName(Name);
		return SkeletonIndex == INDEX_NONE ? FCompactPoseBoneIndex(INDEX_NONE) : Required.MakeCompactPoseIndex(FMeshPoseBoneIndex(SkeletonIndex));
	};
	Bone = Find(BoneName);
	Chain.Reset();
	for (const FName Name : ChainNames)
	{
		const FCompactPoseBoneIndex Index = Find(Name);
		if (Index != INDEX_NONE)
		{
			Chain.Add(Index);
		}
	}
	Chain.Sort([](const FCompactPoseBoneIndex& A, const FCompactPoseBoneIndex& B) { return A.GetInt() < B.GetInt(); });
}

void FAniMantisNode_AimWeapon::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	bLodEnabled = IsLODEnabled(Context.AnimInstanceProxy);
	Source.Update(Context);
}

FQuat FAniMantisNode_AimWeapon::SolveAim(const FTransform& BoneTransform, const FVector& InMuzzle, const FVector& InAxis,
	const FVector& InPivot, const FVector& InTarget)
{
	const FVector LocalAxis = InAxis.GetSafeNormal();
	if (LocalAxis.IsNearlyZero())
	{
		return FQuat::Identity;
	}
	const FVector PivotPoint = BoneTransform.TransformPosition(InPivot);
	FQuat Total = FQuat::Identity;
	for (int32 Pass = 0; Pass < 3; ++Pass)
	{
		const FQuat Rotation = Total * BoneTransform.GetRotation();
		const FVector Location = PivotPoint + Total.RotateVector(BoneTransform.GetLocation() - PivotPoint);
		const FVector MuzzlePoint = Location + Rotation.RotateVector(InMuzzle * BoneTransform.GetScale3D());
		const FVector Bore = Rotation.RotateVector(LocalAxis);
		const FVector Wanted = (InTarget - MuzzlePoint).GetSafeNormal();
		if (Wanted.IsNearlyZero())
		{
			break;
		}
		Total = (FQuat::FindBetweenNormals(Bore, Wanted) * Total).GetNormalized();
	}
	return Total;
}

void FAniMantisNode_AimWeapon::Evaluate_AnyThread(FPoseContext& Output)
{
	Source.Evaluate(Output);
	LastAimDegrees = 0.f;
	if (!bLodEnabled || Bone == INDEX_NONE)
	{
		return;
	}
	const float Weight = FMath::Clamp(Alpha, 0.f, 1.f);
	const bool bAim = FAnimWeight::IsRelevant(Weight);
	const bool bKick = !KickLocation.IsNearlyZero() || !KickRotation.IsNearlyZero();
	if (!bAim && !bKick)
	{
		return;
	}
	const FVector TargetPoint = bTargetInWorld ? Output.AnimInstanceProxy->GetComponentTransform().InverseTransformPosition(Target) : Target;
	FCSPose<FCompactPose> ComponentPose;
	ComponentPose.InitPose(Output.Pose);

	// The chain first: its share of the turn, split evenly, each bone about its own joint (as look_at). Reading the bone
	// cached its parents' component transforms, so the chain starts from a fresh pose.
	if (bAim && !Chain.IsEmpty() && ChainShare > 0.f)
	{
		const FQuat Full = SolveAim(ComponentPose.GetComponentSpaceTransform(Bone), Muzzle, Axis, FVector::ZeroVector, TargetPoint);
		FVector TurnAxis;
		double TurnAngle;
		Full.ToAxisAndAngle(TurnAxis, TurnAngle);
		const double Share = FMath::Clamp(ChainShare, 0.f, 1.f) * Weight / Chain.Num();
		if (FMath::IsFinite(TurnAngle) && !FMath::IsNearlyZero(TurnAngle * Share))
		{
			const FQuat Step(TurnAxis, TurnAngle * Share);
			ComponentPose.InitPose(Output.Pose);
			for (const FCompactPoseBoneIndex Link : Chain)
			{
				FTransform Transform = ComponentPose.GetComponentSpaceTransform(Link);
				Transform.SetRotation((Step * Transform.GetRotation()).GetNormalized());
				ComponentPose.SetComponentSpaceTransform(Link, Transform);
			}
			FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(ComponentPose), Output.Pose);
			ComponentPose.InitPose(Output.Pose);
		}
	}

	FTransform Hand = ComponentPose.GetComponentSpaceTransform(Bone);
	const FVector PivotPoint = Hand.TransformPosition(Pivot);
	FQuat Turn = FQuat::Identity;
	if (bAim && Limit > 0.f)
	{
		Turn = SolveAim(Hand, Muzzle, Axis, Pivot, TargetPoint);
		FVector TurnAxis;
		double TurnAngle;
		Turn.ToAxisAndAngle(TurnAxis, TurnAngle);
		const double Capped = FMath::Min(TurnAngle, static_cast<double>(FMath::DegreesToRadians(Limit))) * Weight;
		Turn = FMath::IsFinite(Capped) ? FQuat(TurnAxis, Capped) : FQuat::Identity;
		LastAimDegrees = static_cast<float>(FMath::RadiansToDegrees(Capped));
		// Level the top: turn about the bore until the weapon's up lies in the plane of the bore and the component's up.
		if (Roll > 0.f && !Up.IsNearlyZero())
		{
			const FQuat Aimed = Turn * Hand.GetRotation();
			const FVector Bore = Aimed.RotateVector(Axis.GetSafeNormal());
			const FVector Top = FVector::VectorPlaneProject(Aimed.RotateVector(Up.GetSafeNormal()), Bore).GetSafeNormal();
			const FVector Level = FVector::VectorPlaneProject(FVector::UpVector, Bore).GetSafeNormal();
			if (!Top.IsNearlyZero() && !Level.IsNearlyZero())
			{
				const double Angle = FMath::Atan2(FVector::DotProduct(FVector::CrossProduct(Top, Level), Bore), FVector::DotProduct(Top, Level));
				Turn = FQuat(Bore, Angle * FMath::Clamp(Roll, 0.f, 1.f) * Weight) * Turn;
			}
		}
	}
	FQuat Total = Turn;
	if (bKick)
	{
		Total = FRotator(KickRotation.X, KickRotation.Y, KickRotation.Z).Quaternion() * Total;
	}
	Hand.SetLocation(PivotPoint + Total.RotateVector(Hand.GetLocation() - PivotPoint) + KickLocation);
	Hand.SetRotation((Total * Hand.GetRotation()).GetNormalized());
	ComponentPose.SetComponentSpaceTransform(Bone, Hand);
	FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(ComponentPose), Output.Pose);
}

void FAniMantisNode_AimWeapon::GatherDebugData(FNodeDebugData& DebugData)
{
	DebugData.AddDebugItem(FString::Printf(TEXT("AniMantis AimWeapon %s target %s alpha %.2f turn %.1f deg"), *BoneName.ToString(),
		*Target.ToCompactString(), Alpha, LastAimDegrees));
	Source.GatherDebugData(DebugData);
}

void FAniMantisNode_SteadyBone::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	FAnimNode_Base::Initialize_AnyThread(Context);
	Source.Initialize(Context);
	bHasMean = false;
	PendingDeltaSeconds = 0.f;
}

void FAniMantisNode_SteadyBone::CacheBones_AnyThread(const FAnimationCacheBonesContext& Context)
{
	Source.CacheBones(Context);
	const FBoneContainer& Required = Context.AnimInstanceProxy->GetRequiredBones();
	const int32 SkeletonIndex = Required.GetPoseBoneIndexForBoneName(BoneName);
	Bone = SkeletonIndex == INDEX_NONE ? FCompactPoseBoneIndex(INDEX_NONE) : Required.MakeCompactPoseIndex(FMeshPoseBoneIndex(SkeletonIndex));
}

void FAniMantisNode_SteadyBone::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	bLodEnabled = IsLODEnabled(Context.AnimInstanceProxy);
	PendingDeltaSeconds += FMath::Max(0.f, Context.GetDeltaTime());
	Source.Update(Context);
}

FVector FAniMantisNode_SteadyBone::Step(const FVector& Location, FVector& InOutMean, bool& bInOutHasMean, const float DeltaSeconds,
	const FAniMantisSteadySettings& Settings, const float Alpha)
{
	if (!bInOutHasMean || Location.ContainsNaN())
	{
		InOutMean = Location;
		bInOutHasMean = !Location.ContainsNaN();
	}
	else
	{
		const float Follow = Settings.HalfLife > 0.f ? 1.f - FMath::Exp2(-FMath::Max(0.f, DeltaSeconds) / Settings.HalfLife) : 1.f;
		InOutMean += (Location - InOutMean) * Follow;
		// The mean never trails by more than three ranges (a teleport, a long fall), where the soft correction below has
		// long saturated, so the clamp does not show; levelled, one range (the levelled pose holds its height through a
		// start or a stop, as the hard correction does).
		const float LevelWeight = FMath::Clamp(Settings.HeightAlpha, 0.f, 1.f) * FMath::Clamp(Alpha, 0.f, 1.f);
		const double Far = FMath::Lerp(3.0, 1.0, static_cast<double>(LevelWeight)) * FMath::Max(0.f, Settings.Range);
		if (Far > 0.0)
		{
			const double Vertical = Location.Z - InOutMean.Z;
			if (FMath::Abs(Vertical) > Far)
			{
				InOutMean.Z = Location.Z - FMath::Sign(Vertical) * Far;
			}
			const FVector2D Side(Location.X - InOutMean.X, Location.Y - InOutMean.Y);
			if (Side.Size() > Far)
			{
				const FVector2D Kept = Side.GetSafeNormal() * Far;
				InOutMean.X = Location.X - Kept.X;
				InOutMean.Y = Location.Y - Kept.Y;
			}
		}
	}
	// Not levelled, the swing about the mean is removed in full while small and saturates at Range: Range * tanh(d /
	// Range). A stance change (the bone far from the mean) is followed at the bone's own speed, with no kink in it (a
	// hard clamp of the mean put one in: the legs jumped as a crouch began, anim lint AdsCrouch 8.3 -> 12.4 deg/frame).
	// Levelled, the correction is linear (the mean held within one range): the stance is already reached, and a start or
	// a stop must not drop the pelvis (the crouch walk's stop kneels 30 cm).
	const float Weight = FMath::Clamp(Alpha, 0.f, 1.f);
	const float Amount = FMath::Clamp(Settings.Amount, 0.f, 1.f) * Weight;
	const float SideAmount = FMath::Clamp(Settings.SideAmount, 0.f, 1.f) * Weight;
	const float Level = FMath::Clamp(Settings.HeightAlpha, 0.f, 1.f) * Weight;
	const double Range = FMath::Max(0.f, Settings.Range);
	const auto Soft = [Range, Level](const double Swing)
	{
		return Range > 0.0 ? FMath::Lerp(Range * FMath::Tanh(Swing / Range), Swing, static_cast<double>(Level)) : Swing;
	};
	FVector Out = Location;
	const FVector2D Side(Location.X - InOutMean.X, Location.Y - InOutMean.Y);
	const double SideSize = Side.Size();
	if (SideSize > UE_SMALL_NUMBER)
	{
		const FVector2D Correction = Side / SideSize * Soft(SideSize) * SideAmount;
		Out.X -= Correction.X;
		Out.Y -= Correction.Y;
	}
	Out.Z -= Soft(Location.Z - InOutMean.Z) * Amount;
	Out.Z += (Settings.Height - InOutMean.Z) * Level;
	return Out;
}

void FAniMantisNode_SteadyBone::Evaluate_AnyThread(FPoseContext& Output)
{
	Source.Evaluate(Output);
	const float DeltaSeconds = PendingDeltaSeconds;
	PendingDeltaSeconds = 0.f;
	LastOffset = FVector::ZeroVector;
	if (!bLodEnabled || Bone == INDEX_NONE)
	{
		bHasMean = false;
		return;
	}
	FCSPose<FCompactPose> ComponentPose;
	ComponentPose.InitPose(Output.Pose);
	FTransform Transform = ComponentPose.GetComponentSpaceTransform(Bone);
	const FVector Location = Transform.GetLocation();
	const FVector Steadied = Step(Location, Mean, bHasMean, DeltaSeconds, Settings, Alpha);
	LastOffset = Steadied - Location;
	if (LastOffset.IsNearlyZero(UE_KINDA_SMALL_NUMBER))
	{
		return;
	}
	Transform.SetLocation(Steadied);
	ComponentPose.SetComponentSpaceTransform(Bone, Transform);
	FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(ComponentPose), Output.Pose);
}

void FAniMantisNode_SteadyBone::GatherDebugData(FNodeDebugData& DebugData)
{
	DebugData.AddDebugItem(FString::Printf(TEXT("AniMantis SteadyBone %s amount %.2f side %.2f level %.2f to %.1f offset %s"),
		*BoneName.ToString(), Settings.Amount, Settings.SideAmount, Settings.HeightAlpha, Settings.Height, *LastOffset.ToCompactString()));
	Source.GatherDebugData(DebugData);
}

void FAniMantisNode_Cache::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	if (!InitializationCounter.IsSynchronized_Counter(Context.AnimInstanceProxy->GetInitializationCounter()))
	{
		InitializationCounter.SynchronizeWith(Context.AnimInstanceProxy->GetInitializationCounter());
		FAnimNode_Base::Initialize_AnyThread(Context);
		Calls.Reset();
		Source.Initialize(Context);
	}
}

void FAniMantisNode_Cache::CacheBones_AnyThread(const FAnimationCacheBonesContext& Context)
{
	if (!CachedBonesCounter.IsSynchronized_All(Context.AnimInstanceProxy->GetCachedBonesCounter()))
	{
		CachedBonesCounter.SynchronizeWith(Context.AnimInstanceProxy->GetCachedBonesCounter());
		EvaluationCounter.Reset();
		Source.CacheBones(Context);
	}
}

void FAniMantisNode_Cache::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	// Recorded, updated after the graph (with the highest caller weight, not the first caller's). Calls left from an
	// earlier update are stale (never the case when the graph's UpdateCaches ran).
	if (!UpdateCounter.IsSynchronized_Counter(Context.AnimInstanceProxy->GetUpdateCounter()))
	{
		UpdateCounter.SynchronizeWith(Context.AnimInstanceProxy->GetUpdateCounter());
		Calls.Reset();
	}
	FCall& Call = Calls.AddDefaulted_GetRef();
	if (FAnimationUpdateSharedContext* Shared = Context.GetSharedContext())
	{
		Call.Shared = MakeUnique<FAnimationUpdateSharedContext>();
		Call.Shared->CopyForCachedUpdate(*Shared);
	}
	Call.Context = Context.WithOtherSharedContext(Call.Shared.Get());
}

void FAniMantisNode_Cache::PostGraphUpdate()
{
	if (Calls.IsEmpty())
	{
		return;
	}
	int32 Best = 0;
	for (int32 At = 1; At < Calls.Num(); ++At)
	{
		if (Calls[At].Context.GetFinalBlendWeight() > Calls[Best].Context.GetFinalBlendWeight())
		{
			Best = At;
		}
	}
	// Moved out first: the source's update may record calls on caches inside it, never on this one.
	TArray<FCall, TInlineAllocator<2>> Taken = MoveTemp(Calls);
	Calls.Reset();
	Source.Update(Taken[Best].Context);
}

void FAniMantisNode_Cache::Evaluate_AnyThread(FPoseContext& Output)
{
	if (!EvaluationCounter.IsSynchronized_All(Output.AnimInstanceProxy->GetEvaluationCounter()))
	{
		EvaluationCounter.SynchronizeWith(Output.AnimInstanceProxy->GetEvaluationCounter());
		Source.Evaluate(Output);
		CachedPose.CopyBonesFrom(Output.Pose);
		CachedCurve.CopyFrom(Output.Curve);
		CachedAttributes.CopyFrom(Output.CustomAttributes);
		return;
	}
	Output.Pose.CopyBonesFrom(CachedPose);
	Output.Curve.CopyFrom(CachedCurve);
	Output.CustomAttributes.CopyFrom(CachedAttributes);
}

void FAniMantisNode_Cache::GatherDebugData(FNodeDebugData& DebugData)
{
	DebugData.AddDebugItem(TEXT("AniMantis Cache"));
	Source.GatherDebugData(DebugData);
}
void FAniMantisNode_SpaceWrap::Wire(FAnimNode_Base* Source, FAnimNode_Base* Control)
{
	ToComponent.LocalPose.SetLinkNode(Source);
	ToLocal.ComponentPose.SetLinkNode(Control);
}

void FAniMantisNode_SpaceWrap::GatherDebugData(FNodeDebugData& DebugData)
{
	DebugData.AddDebugItem(TEXT("AniMantis SpaceWrap"));
	ToLocal.ComponentPose.GatherDebugData(DebugData);
}
namespace AniMantisLayerPrivate
{
	/** FAnimNode_Base::OnInitializeAnimInstance is protected (the proxy is a friend): call it through a pointer to the base
	 *  member taken in a derived scope, which still dispatches virtually. */
	struct FHooks : FAnimNode_Base
	{
		static void Initialize(FAnimNode_Base& Node, const FAnimInstanceProxy* Proxy, const UAnimInstance* AnimInstance)
		{
			(Node.*(&FHooks::OnInitializeAnimInstance))(Proxy, AnimInstance);
		}
	};

	void OnInitializeAnimInstance(FAnimNode_Base& Node, const FAnimInstanceProxy* Proxy, const UAnimInstance* AnimInstance)
	{
		FHooks::Initialize(Node, Proxy, AnimInstance);
	}
}

void FAniMantisNode_ProxyRoot::Link(FAniMantisGraphInstance* Graph, FAnimInstanceProxy* Proxy, const UAnimInstance* AnimInstance)
{
	// A swap starts its blend after linking (StartSwapBlend); any other link ends one.
	SwapFrom.Reset();
	SwapDuration = 0.f;
	InitializeNodes.Reset();
	PreUpdateNodes.Reset();
	ResetNodes.Reset();
	GraphLink.SetLinkNode(Graph ? &Graph->Root : nullptr);
	if (!Graph)
	{
		return;
	}
	TArray<FAnimNode_Base*> Nodes;
	Graph->GatherNodes(Nodes);
	for (FAnimNode_Base* Node : Nodes)
	{
		if (Node->NeedsOnInitializeAnimInstance())
		{
			InitializeNodes.Add(Node);
		}
		if (Node->HasPreUpdate())
		{
			PreUpdateNodes.Add(Node);
		}
		if (Node->NeedsDynamicReset())
		{
			ResetNodes.Add(Node);
		}
	}
	if (!Proxy)
	{
		return;
	}
	for (FAnimNode_Base* Node : InitializeNodes)
	{
		AniMantisLayerPrivate::OnInitializeAnimInstance(*Node, Proxy, AnimInstance);
	}
	FAnimationUpdateSharedContext Shared;
	GraphLink.Initialize(FAnimationInitializeContext(Proxy, &Shared));
	GraphLink.CacheBones(FAnimationCacheBonesContext(Proxy));
}

void FAniMantisNode_ProxyRoot::StartSwapBlend(TArray<FTransform>&& FromPose, const float Duration)
{
	if (Duration <= KINDA_SMALL_NUMBER || FromPose.IsEmpty())
	{
		SwapFrom.Reset();
		SwapDuration = 0.f;
		return;
	}
	SwapFrom = MoveTemp(FromPose);
	SwapDuration = Duration;
	SwapElapsed = 0.f;
}

void FAniMantisNode_ProxyRoot::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	GraphLink.Update(Context);
	if (SwapDuration > 0.f)
	{
		SwapElapsed += Context.GetDeltaTime();
		if (SwapElapsed >= SwapDuration)
		{
			SwapDuration = 0.f;
			SwapFrom.Reset();
		}
	}
}

void FAniMantisNode_ProxyRoot::Evaluate_AnyThread(FPoseContext& Output)
{
	if (GraphLink.GetLinkNode())
	{
		GraphLink.Evaluate(Output);
	}
	else
	{
		Output.ResetToRefPose();
	}
	if (SwapDuration <= 0.f)
	{
		return;
	}
	// The new graph's pose fades in over the old graph's last pose (local space, per bone).
	const float Alpha = FMath::SmoothStep(0.f, 1.f, FMath::Clamp(SwapElapsed / SwapDuration, 0.f, 1.f));
	const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
	for (const FCompactPoseBoneIndex Bone : Output.Pose.ForEachBoneIndex())
	{
		const int32 MeshIndex = Bones.MakeMeshPoseIndex(Bone).GetInt();
		if (SwapFrom.IsValidIndex(MeshIndex))
		{
			FTransform& Target = Output.Pose[Bone];
			FTransform Blended;
			Blended.Blend(SwapFrom[MeshIndex], Target, Alpha);
			Blended.NormalizeRotation();
			Target = Blended;
		}
	}
}

void FAniMantisNode_ProxyRoot::OnInitializeAnimInstance(const FAnimInstanceProxy* InProxy, const UAnimInstance* InAnimInstance)
{
	for (FAnimNode_Base* Node : InitializeNodes)
	{
		AniMantisLayerPrivate::OnInitializeAnimInstance(*Node, InProxy, InAnimInstance);
	}
}

void FAniMantisNode_ProxyRoot::PreUpdate(const UAnimInstance* InAnimInstance)
{
	for (FAnimNode_Base* Node : PreUpdateNodes)
	{
		Node->PreUpdate(InAnimInstance);
	}
}

void FAniMantisNode_ProxyRoot::ResetDynamics(const ETeleportType InTeleportType)
{
	for (FAnimNode_Base* Node : ResetNodes)
	{
		Node->ResetDynamics(InTeleportType);
	}
}

FAniMantisNode_Layer::FAniMantisNode_Layer() = default;

FAniMantisNode_Layer::~FAniMantisNode_Layer() = default;

void FAniMantisNode_Layer::Link(TUniquePtr<FAniMantisGraphInstance> Graph, FAnimInstanceProxy* Proxy, const UAnimInstance* AnimInstance)
{
	// Called while no update or evaluation runs (build, or the proxy's PreUpdate after the game thread waited for the
	// last parallel work). The previous graph is kept two more updates: last update's sync tick records still point
	// into its asset players.
	const uint64 Serial = Owner ? Owner->UpdateSerial : 0;
	const bool bSourceWasIdle = Linked && !Linked->InputPose && Source.GetLinkNode();
	if (Linked)
	{
		Retired.Add({Serial, MoveTemp(Linked)});
	}
	DropRetired();
	Linked = MoveTemp(Graph);
	InitializeNodes.Reset();
	PreUpdateNodes.Reset();
	ResetNodes.Reset();
	GraphLink.SetLinkNode(Linked ? &Linked->Root : nullptr);
	if (Linked)
	{
		if (Linked->InputPose)
		{
			Linked->InputPose->HostSource = &Source;
		}
		TArray<FAnimNode_Base*> Nodes;
		Linked->GatherNodes(Nodes);
		for (FAnimNode_Base* Node : Nodes)
		{
			if (Node->NeedsOnInitializeAnimInstance())
			{
				InitializeNodes.Add(Node);
			}
			if (Node->HasPreUpdate())
			{
				PreUpdateNodes.Add(Node);
			}
			if (Node->NeedsDynamicReset())
			{
				ResetNodes.Add(Node);
			}
		}
	}
	if (!Proxy)
	{
		return;
	}
	FAnimationUpdateSharedContext Shared;
	const FAnimationInitializeContext Initialize(Proxy, &Shared);
	const FAnimationCacheBonesContext CacheBones(Proxy);
	if (Linked)
	{
		for (FAnimNode_Base* Node : InitializeNodes)
		{
			AniMantisLayerPrivate::OnInitializeAnimInstance(*Node, Proxy, AnimInstance);
		}
		GraphLink.Initialize(Initialize);
		GraphLink.CacheBones(CacheBones);
	}
	// The input pose was not updated while a graph that ignores it was linked: start it again rather than resume it.
	if (bSourceWasIdle && (!Linked || Linked->InputPose))
	{
		Source.Initialize(Initialize);
		Source.CacheBones(CacheBones);
	}
	// Blend on the next update only: a layer that is not relevant then just switches.
	bBlendPending = BlendTime > 0.f;
	BlendSerial = Serial;
}

void FAniMantisNode_Layer::DropRetired()
{
	const uint64 Serial = Owner ? Owner->UpdateSerial : 0;
	Retired.RemoveAll([Serial](const TPair<uint64, TUniquePtr<FAniMantisGraphInstance>>& Item) { return Item.Key + 2 <= Serial; });
}

void FAniMantisNode_Layer::OnInitializeAnimInstance(const FAnimInstanceProxy* InProxy, const UAnimInstance* InAnimInstance)
{
	for (FAnimNode_Base* Node : InitializeNodes)
	{
		AniMantisLayerPrivate::OnInitializeAnimInstance(*Node, InProxy, InAnimInstance);
	}
}

void FAniMantisNode_Layer::PreUpdate(const UAnimInstance* InAnimInstance)
{
	if (!Retired.IsEmpty())
	{
		DropRetired();
	}
	for (FAnimNode_Base* Node : PreUpdateNodes)
	{
		Node->PreUpdate(InAnimInstance);
	}
}

void FAniMantisNode_Layer::ResetDynamics(const ETeleportType InTeleportType)
{
	for (FAnimNode_Base* Node : ResetNodes)
	{
		Node->ResetDynamics(InTeleportType);
	}
}

void FAniMantisNode_Layer::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	Source.Initialize(Context);
	if (Linked)
	{
		GraphLink.Initialize(Context);
	}
}

void FAniMantisNode_Layer::CacheBones_AnyThread(const FAnimationCacheBonesContext& Context)
{
	Source.CacheBones(Context);
	if (Linked)
	{
		GraphLink.CacheBones(Context);
	}
}

void FAniMantisNode_Layer::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	if (bBlendPending)
	{
		bBlendPending = false;
		if (UE::Anim::IInertializationRequester* Requester = (!Owner || Owner->UpdateSerial == BlendSerial) ? Context.GetMessage<UE::Anim::IInertializationRequester>() : nullptr)
		{
			Requester->RequestInertialization(BlendTime, nullptr);
		}
	}
	if (Linked)
	{
		GraphLink.Update(Context);
	}
	else
	{
		Source.Update(Context);
	}
}

void FAniMantisNode_Layer::Evaluate_AnyThread(FPoseContext& Output)
{
	if (Linked)
	{
		GraphLink.Evaluate(Output);
	}
	else if (Source.GetLinkNode())
	{
		Source.Evaluate(Output);
	}
	else
	{
		Output.ResetToRefPose();
	}
}

void FAniMantisNode_Layer::GatherDebugData(FNodeDebugData& DebugData)
{
	const FString Graph = Linked && Linked->Definition ? Linked->Definition->SourcePath : FString(TEXT("none"));
	DebugData.AddDebugItem(FString::Printf(TEXT("%s (layer %s: %s)"), *DebugData.GetNodeName(this), *Path, *Graph));
	if (Linked)
	{
		GraphLink.GatherDebugData(DebugData);
	}
	else
	{
		Source.GatherDebugData(DebugData);
	}
}

void FAniMantisNode_InputPose::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	if (HostSource)
	{
		HostSource->Update(Context);
	}
}

void FAniMantisNode_InputPose::Evaluate_AnyThread(FPoseContext& Output)
{
	if (HostSource && HostSource->GetLinkNode())
	{
		HostSource->Evaluate(Output);
	}
	else
	{
		Output.ResetToRefPose();
	}
}

void FAniMantisNode_InputPose::GatherDebugData(FNodeDebugData& DebugData)
{
	DebugData.AddDebugItem(DebugData.GetNodeName(this));
	if (HostSource)
	{
		HostSource->GatherDebugData(DebugData);
	}
}

void FAniMantisNode_Slot::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	FAnimNode_Slot::Initialize_AnyThread(Context);
	bHasLastWeight = false;
	LastSlotWeight = 0.f;
}

void FAniMantisNode_BlendStack::UpdateAssetPlayer(const FAnimationUpdateContext& Context)
{
	if (Pending.IsSet())
	{
		UAnimationAsset* Asset = Pending->Asset.Get();
		// With no mirror table the clip plays unmirrored, so a mirrored request matches an unmirrored player.
		const bool bMirror = Pending->bMirror && MirrorTable;
		if (Asset && (Pending->bForce || AnimPlayers.IsEmpty() || AnimPlayers[0].GetAnimationAsset() != Asset || AnimPlayers[0].GetMirror() != bMirror))
		{
			BlendTo(Context, Asset, Pending->StartTime, Pending->bLoop, bMirror, MirrorTable, Pending->BlendTime, Pending->Profile.Get(),
				BlendOption, false, NAME_None, FVector::ZeroVector, bPlayRateBound ? PlayRate : 1.f);
		}
		Pending.Reset();
	}
	if (bPlayRateBound)
	{
		UpdatePlayRate(PlayRate);
	}
	FAnimNode_BlendStack_Standalone::UpdateAssetPlayer(Context);
}

#if ENGINE_MAJOR_VERSION > 5 || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 8)
void FAniMantisNode_Slot::Evaluate_AnyThread(FPoseContext& Output)
{
	// FAnimNode_Slot::Evaluate_AnyThread (5.8) up to its "Backwards compatibility with Sequencer mixer" call.
	if (WeightData.SlotNodeWeight <= ZERO_ANIMWEIGHT_THRESH)
	{
		Source.Evaluate(Output);
		PostEvaluateSourcePose(Output);
		return;
	}
	FPoseContext SourceContext(Output);
	if (WeightData.SourceWeight > ZERO_ANIMWEIGHT_THRESH)
	{
		Source.Evaluate(SourceContext);
	}
	PostEvaluateSourcePose(SourceContext);
	const FAnimationPoseData SourcePoseData(SourceContext);
	FAnimationPoseData OutputPoseData(Output);
	Output.AnimInstanceProxy->SlotEvaluatePose(SlotName, SourcePoseData, WeightData.SourceWeight, OutputPoseData, WeightData.SlotNodeWeight, WeightData.TotalNodeWeight);
}
#endif

void FAniMantisNode_Slot::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	FAnimNode_Slot::Update_AnyThread(Context);
	const float Weight = WeightData.SlotNodeWeight;
	const float Previous = LastSlotWeight;
	const bool bJump = bHasLastWeight && FMath::Abs(Weight - Previous) >= 0.9f;
	LastSlotWeight = Weight;
	bHasLastWeight = true;
	// Only Sequencer sets a montage weight directly. Its montages are dynamic (made in the transient package by
	// FAnimMontageInstance::SetSequencerMontagePosition) with no blend of their own; a gameplay montage asset with a zero
	// blend-in is a snap the author asked for. A section that ends removes its montage on the jump's update, so the
	// previous update's answer counts too.
	bool bSequencerMontage = false;
	// Slot nodes of AniMantis graphs run only under the AniMantis proxy (top-level graphs and linked layers alike).
	for (const FMontageEvaluationState& State : static_cast<const FAniMantisAnimInstanceProxy*>(Context.AnimInstanceProxy)->GetMontageStates())
	{
		const UAnimMontage* Montage = State.Montage.Get();
		if (Montage && Montage->GetOutermost() == GetTransientPackage() && Montage->BlendIn.GetBlendTime() <= 0.f)
		{
			bSequencerMontage = true;
			break;
		}
	}
	const bool bSequencerJump = bSequencerMontage || bLastSequencerMontage;
	bLastSequencerMontage = bSequencerMontage;
	if (!bJump || JumpBlendTime <= 0.f || !bSequencerJump)
	{
		return;
	}
	++JumpCount;
	UE::Anim::IInertializationRequester* Requester = Context.GetMessage<UE::Anim::IInertializationRequester>();
	// Verbose: this runs on anim workers, once per jump per character.
	UE_LOG(LogAniMantis, Verbose, TEXT("AniMantis slot %s: weight %.2f -> %.2f, inertialization %s"), *SlotName.ToString(), Previous, Weight,
		Requester ? TEXT("requested") : TEXT("not available (no inertialize node above)"));
	if (Requester)
	{
		Requester->RequestInertialization(JumpBlendTime, nullptr);
	}
}
float AniMantisDistance::TimeAt(const TConstArrayView<FVector2f> Table, const float Distance)
{
	if (Table.IsEmpty())
	{
		return 0.f;
	}
	for (int32 At = 1; At < Table.Num(); ++At)
	{
		const FVector2f& A = Table[At - 1];
		const FVector2f& B = Table[At];
		if (Distance >= FMath::Min(A.Y, B.Y) && Distance <= FMath::Max(A.Y, B.Y))
		{
			const float Span = B.Y - A.Y;
			return FMath::IsNearlyZero(Span) ? A.X : FMath::Lerp(A.X, B.X, (Distance - A.Y) / Span);
		}
	}
	return FMath::Abs(Distance - Table[0].Y) <= FMath::Abs(Distance - Table.Last().Y) ? Table[0].X : Table.Last().X;
}

float AniMantisDistance::ValueAt(const TConstArrayView<FVector2f> Table, const float Time)
{
	if (Table.IsEmpty())
	{
		return 0.f;
	}
	for (int32 At = 1; At < Table.Num(); ++At)
	{
		const FVector2f& A = Table[At - 1];
		const FVector2f& B = Table[At];
		if (Time <= B.X)
		{
			const float Span = B.X - A.X;
			return FMath::IsNearlyZero(Span) ? A.Y : FMath::Lerp(A.Y, B.Y, FMath::Clamp((Time - A.X) / Span, 0.f, 1.f));
		}
	}
	return Table.Last().Y;
}

void FAniMantisNode_ClipPlayer::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	// A fresh relevancy: the next update picks again.
	RelevancyCounter = FGraphTraversalCounter();
	FAnimNode_SequencePlayer_Standalone::Initialize_AnyThread(Context);
}

float FAniMantisNode_ClipPlayer::Clamped(const float Rate) const
{
	return PlayRateClamp.X >= 0.f && PlayRateClamp.X < PlayRateClamp.Y ? FMath::Clamp(Rate, PlayRateClamp.X, PlayRateClamp.Y) : Rate;
}

void FAniMantisNode_ClipPlayer::UpdateAssetPlayer(const FAnimationUpdateContext& Context)
{
	if (Clips.IsEmpty())
	{
		return;
	}
	// Relevant again after an update without this node (or never updated).
	const FGraphTraversalCounter& Counter = Context.AnimInstanceProxy->GetUpdateCounter();
	const bool bRelevantAgain = !RelevancyCounter.HasEverBeenUpdated() || !RelevancyCounter.WasSynchronizedCounter(Counter);
	RelevancyCounter.SynchronizeWith(Counter);
	const int32 Want = FMath::Clamp(FMath::RoundToInt(Pick), 0, Clips.Num() - 1);
	// A reload resumes the clip it played, at its time (the fresh pick and Start overwrote the carried time).
	if (ResumeClip != INDEX_NONE && ResumeUpdate != Counter.Get())
	{
		ResumeClip = INDEX_NONE;
	}
	const bool bResumed = ResumeClip != INDEX_NONE && (bRelevantAgain || Current == INDEX_NONE);
	const bool bBecameRelevant = bRelevantAgain && !bResumed;
	if (bResumed)
	{
		Current = FMath::Clamp(ResumeClip, 0, Clips.Num() - 1);
		SetSequence(Clips[Current].Sequence);
		SetAccumulatedTime(ResumeTime);
	}
	else if (bBecameRelevant || Current == INDEX_NONE)
	{
		Current = Want;
		SetSequence(Clips[Current].Sequence);
		SetAccumulatedTime(Start);
	}
	else if (bRepick && Want != Current)
	{
		Current = Want;
		SetSequence(Clips[Current].Sequence);
		if (RepickBlend > 0.f)
		{
			if (UE::Anim::IInertializationRequester* Requester = Context.GetMessage<UE::Anim::IInertializationRequester>())
			{
				FInertializationRequest Request;
				Request.Duration = RepickBlend;
				Requester->RequestInertialization(Request);
			}
		}
	}
	ResumeClip = INDEX_NONE;
	const FClip& Clip = Clips[Current];
	const TConstArrayView<FVector2f> Table = Clip.Distances ? TConstArrayView<FVector2f>(*Clip.Distances) : TConstArrayView<FVector2f>();
	const float DeltaTime = Context.GetDeltaTime();
	const float Length = Clip.Sequence ? Clip.Sequence->GetPlayLength() : 0.f;
	// Explicit times reach the clip as this update's play rate, never as a jump of its time (the stock sequence
	// evaluator without bTeleportToExplicitTime): the tick record then moves by the step, so a sync group's leader
	// crosses its sync markers and its followers take its phase.
	const float RateScale = Clip.Sequence && !FMath::IsNearlyZero(Clip.Sequence->RateScale) ? Clip.Sequence->RateScale : 1.f;
	if (bTarget && Target > 0.f && !Table.IsEmpty())
	{
		// By convention a distance curve holds the distance to its target as a negative value.
		const float Desired = AniMantisDistance::TimeAt(Table, -Target);
		if (bBecameRelevant)
		{
			// The stock evaluator's reinitialization (ESequenceEvalReinit::ExplicitTime): start at the matched time.
			SetPlayRate(0.f);
			SetAccumulatedTime(Desired);
		}
		else if (DeltaTime > 0.f)
		{
			float Jump = Desired - GetAccumulatedTime();
			if (IsLooping() && Length > 0.f && FMath::Abs(Jump) > Length * 0.5f)
			{
				Jump -= FMath::Sign(Jump) * Length;
			}
			SetPlayRate(Jump / (DeltaTime * RateScale));
		}
		else
		{
			SetPlayRate(0.f);
			SetAccumulatedTime(Desired);
		}
	}
	else if (bAdvance && !Table.IsEmpty() && DeltaTime > 0.f)
	{
		SetPlayRate(0.f);
		if (Advance > 0.f)
		{
			const float Now = GetAccumulatedTime();
			const float Reached = AniMantisDistance::ValueAt(Table, Now) + Advance;
			// The curve rises over the clip: the time it reaches Reached, past Now.
			float Then = AniMantisDistance::TimeAt(Table, Reached);
			if (Then < Now)
			{
				Then = Length;
			}
			SetPlayRate(Clamped((Then - Now) / DeltaTime) / RateScale);
		}
	}
	else if (bSpeed)
	{
		SetPlayRate(Clip.RootSpeed > KINDA_SMALL_NUMBER ? Clamped(Speed / Clip.RootSpeed) : BasePlayRate);
	}
	else
	{
		SetPlayRate(BasePlayRate);
	}
	FAnimNode_SequencePlayer_Standalone::UpdateAssetPlayer(Context);
}
