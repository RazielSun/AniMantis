// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Compiler/AniMantisDefinition.h"
#include "UObject/WeakObjectPtrTemplates.h"

/** Playback carried across a reload, matched by node id: asset player times and state machine states. */
struct FAniMantisCarryOver
{
	/** Asset player node id -> (node kind, accumulated time). The kind is kept because a sequence counts seconds and a
	 *  blend space normalized time: a time is carried only into a player of the same kind. */
	TMap<FName, TPair<uint8, float>> PlayerTimes;
	/** clip_player node id -> the clip it plays (a reload resumes that clip at its time, not a fresh pick). */
	TMap<FName, int32> ClipPicks;
	/** Machine node id -> (state id, seconds in that state). */
	TMap<FName, TPair<FName, float>> MachineStates;
	/** Smoothed input id (<float rise fall>) -> its smoothed value: the new graph goes on from there. */
	TMap<FName, float> SmoothedInputs;
	/** Edge input id -> its previous raw value, so a flag held through the reload fires no edge again. */
	TMap<FName, float> EdgeInputs;
};

struct FAniMantisPreparedGraph
{
	FAniMantisDefinitionRef Definition;
	TArray<UObject*> ResolvedResources;
	/** The skeleton the resources were resolved against (a mesh re-initialized on another skeleton must prepare again). */
	TWeakObjectPtr<const class USkeleton> Skeleton;
	int32 Revision = 0;
	/** Set by a reload: the new graph resumes from it on its first update. */
	TSharedPtr<const FAniMantisCarryOver, ESPMode::ThreadSafe> CarryOver;
	/** By layer node id: the graph linked into that layer (its default or an override); absent = none linked. */
	TMap<FName, TSharedPtr<const FAniMantisPreparedGraph, ESPMode::ThreadSafe>> Layers;
};

using FAniMantisPreparedGraphPtr = TSharedPtr<const FAniMantisPreparedGraph, ESPMode::ThreadSafe>;