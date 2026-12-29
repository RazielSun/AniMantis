// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "CoreMinimal.h"
#include "Misc/SecureHash.h"
#include "Animation/TrajectoryTypes.h"
#include "Compiler/AniMantisDefinition.h"

struct FAniMantisRuntimeInput { FName Id; float Value = 0.f; };
/** Weight: the node's share of the output pose. PlayerWeight (asset players only): the blend weight the stock player was
 *  updated with (sync group leadership and notify thresholds follow it). */
struct FAniMantisRuntimeNode { FName Id; EAniMantisNodeKind Kind = EAniMantisNodeKind::Sequence; FName ResourceName; float Weight = 0.f; float Time = 0.f; float PositionX = 0.f; float PositionY = 0.f; float PlayerWeight = 0.f; };
/** Published after every update (cheap): one entry per state machine node. */
/** Published after every update: what each motion_matching node plays (asset name, its time, the selected database). */
/** A motion matching node: the clip it plays, the database searched, and the last search (cost, continuing pose, play rate). */
struct FAniMantisRuntimeMatch
{
	FName NodeId;
	FName Asset;
	float Time = 0.f;
	int32 Database = 0;
	FName DatabaseName;
	float Cost = 0.f;
	bool bContinuing = false;
	float PlayRate = 1.f;
	/** offset_root: degrees the root's yaw differs from the component's (0 without offset_root). */
	float OffsetRootYaw = 0.f;
	/** Full snapshots only (bFull): the trajectory of the node's pose history as of this update, world space, as the
	 *  stock FTransformTrajectory: history samples (time <= 0), then now (time = the update's delta time) and the
	 *  prediction. Empty otherwise. */
	TArray<FTransformTrajectorySample> Trajectory;
};
class UAnimationAsset;
class UBlendProfile;

/** A clip the game asks a blend_stack node to play (UAniMantisGraphComponent::PlayBlendStack). */
struct FAniMantisBlendStackRequest
{
	TWeakObjectPtr<UAnimationAsset> Asset;
	float StartTime = 0.f;
	bool bLoop = false;
	bool bMirror = false;
	float BlendTime = 0.2f;
	TWeakObjectPtr<const UBlendProfile> Profile;
	/** Blend even when the asset is the one playing (the stock node's ForceBlendNextUpdate). */
	bool bForce = false;
};

/** A blend_stack node after the update: its newest clip (the one the game asked for last), that clip's time, length and
 *  looping. Always published. */
struct FAniMantisRuntimeBlendStack
{
	FName NodeId;
	TWeakObjectPtr<const class UAnimationAsset> Asset;
	float Time = 0.f;
	float Length = 0.f;
	bool bLoop = false;
	/** The newest clip's play rate (blend_stack play_rate or clip_speed). */
	float PlayRate = 1.f;
};
struct FAniMantisRuntimeMachine { FName NodeId; FName State; float StateTime = 0.f; float StateWeight = 0.f; int32 TransitionCount = 0; };
/** A layer node ("Layer", or "Outer.Inner" inside a linked graph) and the graph linked into it (its source path; empty: none). */
struct FAniMantisRuntimeLayer { FName LayerId; FString Graph; };

/**
 * Written on the game thread in the proxy's PostUpdate. Revision, hash, serial and Machines are always current; Inputs
 * and Nodes only while the component's bPublishSnapshot is on (bFull).
 */
struct FAniMantisRuntimeSnapshot
{
	int32 Revision = 0;
	FSHAHash SourceHash;
	uint64 UpdateSerial = 0;
	bool bFull = false;
	/** The last update ran on an animation worker thread (parallel update), not on the game thread. */
	bool bWorkerUpdate = false;
	TArray<FAniMantisRuntimeMachine> Machines;
	TArray<FAniMantisRuntimeMatch> Matches;
	TArray<FAniMantisRuntimeBlendStack> BlendStacks;
	TArray<FAniMantisRuntimeLayer> Layers;
	TArray<FAniMantisRuntimeInput> Inputs;
	TArray<FAniMantisRuntimeNode> Nodes;
};
