// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Compiler/AniMantisNodeKinds.h"

namespace AniMantisNodeKindsPrivate
{
	using K = EAniMantisNodeKind;

	// In EAniMantisNodeKind order (AniMantis.Compiler.NodeKinds checks it).
	const FAniMantisNodeKindInfo GRows[] = {
		{K::Sequence, TEXT("sequence"), 1, TEXT("/Script/Engine.AnimNode_SequencePlayer_Standalone"), true},
		{K::BlendSpace, TEXT("blendspace"), 1, TEXT("/Script/AnimGraphRuntime.AnimNode_BlendSpacePlayer_Standalone"), true},
		{K::Blend2, TEXT("blend2"), 1, TEXT("/Script/AnimGraphRuntime.AnimNode_TwoWayBlend"), false},
		{K::StateMachine, TEXT("state_machine"), 2, nullptr, false},
		{K::Slot, TEXT("slot"), 2, TEXT("/Script/AnimGraphRuntime.AnimNode_Slot"), false},
		{K::Layered, TEXT("layered"), 2, TEXT("/Script/AnimGraphRuntime.AnimNode_LayeredBoneBlend"), false},
		{K::Additive, TEXT("additive"), 2, TEXT("/Script/AnimGraphRuntime.AnimNode_ApplyAdditive"), false},
		// FAniMantisNode_AimOffset derives from the stand-alone blend space player.
		{K::AimOffset, TEXT("aim_offset"), 2, TEXT("/Script/AnimGraphRuntime.AnimNode_BlendSpacePlayer_Standalone"), false},
		{K::Inertialize, TEXT("inertialize"), 2, nullptr, false},
		{K::ControlRig, TEXT("control_rig"), 2, TEXT("/Script/ControlRig.AnimNode_ControlRig"), false},
		{K::CopyPose, TEXT("copy_pose"), 2, TEXT("/Script/AnimGraphRuntime.AnimNode_CopyPoseFromMesh"), false},
		{K::LookAt, TEXT("look_at"), 2, nullptr, false},
		{K::Cache, TEXT("cache"), 2, nullptr, false},
		// The node built for it is the stock history collector; the matcher is a helper registered on its own.
		{K::MotionMatching, TEXT("motion_matching"), 2, TEXT("/Script/PoseSearch.AnimNode_PoseSearchHistoryCollector"), false},
		// The warps and IK run a stock control inside an AniMantis space wrap; the control is a registered helper.
		{K::StrideWarp, TEXT("stride_warp"), 2, nullptr, false},
		{K::OrientationWarp, TEXT("orientation_warp"), 2, nullptr, false},
		{K::LegIK, TEXT("leg_ik"), 2, nullptr, false},
		{K::TwoBoneIK, TEXT("two_bone_ik"), 2, nullptr, false},
		{K::RotateRoot, TEXT("rotate_root"), 2, TEXT("/Script/AnimGraphRuntime.AnimNode_RotateRootBone"), false},
		{K::RigidBody, TEXT("rigid_body"), 2, nullptr, false},
		{K::Mirror, TEXT("mirror"), 2, TEXT("/Script/AnimGraphRuntime.AnimNode_Mirror_Standalone"), false},
		{K::Layer, TEXT("layer"), 2, nullptr, false},
		{K::InputPose, TEXT("input_pose"), 2, nullptr, false},
		{K::Retarget, TEXT("retarget"), 2, TEXT("/Script/IKRig.AnimNode_RetargetPoseFromMesh"), false},
		{K::AdditiveIdentity, TEXT("additive_identity"), 2, nullptr, false},
		{K::ModifyBone, TEXT("modify_bone"), 2, nullptr, false},
		{K::CopyBone, TEXT("copy_bone"), 2, nullptr, false},
		{K::FootPlacement, TEXT("foot_placement"), 2, nullptr, false},
		{K::ClipPlayer, TEXT("clip_player"), 2, TEXT("/Script/Engine.AnimNode_SequencePlayer_Standalone"), true},
		{K::HandIKRetarget, TEXT("hand_ik_retarget"), 2, nullptr, false},
		// As motion_matching: the node built for it is the stock history collector over the stack (a registered helper).
		{K::BlendStack, TEXT("blend_stack"), 2, TEXT("/Script/PoseSearch.AnimNode_PoseSearchHistoryCollector"), false},
		{K::AimWeapon, TEXT("aim_weapon"), 2, nullptr, false},
		{K::SteadyBone, TEXT("steady_bone"), 2, nullptr, false},
	};
	// Every element a source may contain, by the format version that introduced it (the node kinds above plus the
	// syntax around them: sections, inputs, resources, states, transitions).
	const TCHAR* const GV1Elements[] = {TEXT("animantis"), TEXT("inputs"), TEXT("resources"), TEXT("graph"),
		TEXT("float"), TEXT("sequence"), TEXT("blendspace"), TEXT("blend2")};
	const TCHAR* const GV2Elements[] = {TEXT("bool"), TEXT("control_rig"), TEXT("state_machine"),
		TEXT("state"), TEXT("transition"), TEXT("slot"), TEXT("layered"), TEXT("additive"), TEXT("aim_offset"),
		TEXT("inertialize"), TEXT("copy_pose"), TEXT("look_at"), TEXT("cache"), TEXT("pose_database"), TEXT("motion_matching"), TEXT("stride_warp"), TEXT("orientation_warp"), TEXT("leg_ik"), TEXT("vector"), TEXT("two_bone_ik"), TEXT("rotate_root"), TEXT("physics_asset"), TEXT("rigid_body"), TEXT("mirror_table"), TEXT("mirror"), TEXT("layer_graph"), TEXT("layer"), TEXT("input_pose"), TEXT("retargeter"), TEXT("retarget"), TEXT("additive_identity"), TEXT("modify_bone"), TEXT("copy_bone"), TEXT("foot_placement"), TEXT("hand_ik_retarget"), TEXT("clip_player"), TEXT("conduit"), TEXT("blend_stack"), TEXT("aim_weapon"), TEXT("steady_bone")};

	static_assert(UE_ARRAY_COUNT(GRows) == AniMantisNodeKinds::Count, "every EAniMantisNodeKind needs its row in AniMantisNodeKinds.cpp");
}

TConstArrayView<FAniMantisNodeKindInfo> AniMantisNodeKinds::All()
{
	return AniMantisNodeKindsPrivate::GRows;
}

const FAniMantisNodeKindInfo& AniMantisNodeKinds::Of(const EAniMantisNodeKind Kind)
{
	const int32 Index = static_cast<int32>(Kind);
	check(Index >= 0 && Index < Count);
	return AniMantisNodeKindsPrivate::GRows[Index];
}

const FAniMantisNodeKindInfo* AniMantisNodeKinds::FindElement(const FStringView Element)
{
	for (const FAniMantisNodeKindInfo& Row : AniMantisNodeKindsPrivate::GRows)
	{
		if (Element.Equals(Row.Element, ESearchCase::CaseSensitive))
		{
			return &Row;
		}
	}
	return nullptr;
}

bool AniMantisNodeKinds::IsSourceElement(const FStringView Element, const int32 Version)
{
	for (const TCHAR* Name : AniMantisNodeKindsPrivate::GV1Elements) if (Element.Equals(Name, ESearchCase::CaseSensitive)) return true;
	if (Version >= 2) for (const TCHAR* Name : AniMantisNodeKindsPrivate::GV2Elements) if (Element.Equals(Name, ESearchCase::CaseSensitive)) return true;
	return false;
}

TArray<FString> AniMantisNodeKinds::SourceElements()
{
	TArray<FString> Out;
	for (const TCHAR* Name : AniMantisNodeKindsPrivate::GV1Elements) Out.Add(Name);
	for (const TCHAR* Name : AniMantisNodeKindsPrivate::GV2Elements) Out.Add(Name);
	return Out;
}
