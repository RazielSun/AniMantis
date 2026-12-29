// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "CoreMinimal.h"

/**
 * One traced update of an AniMantis graph component, read back from the Rewind Debugger's object properties (the
 * component's RewindTrace, FAniMantisTrace): what the AniMantis tracks draw. Kept apart from the trace provider so the
 * reading is testable without a recording.
 */
struct FAniMantisRewindFrame
{
	struct FMachine { FString Machine; FString State; float StateWeight = 0.f; };
	struct FMatch { FString Node; FString Database; FString Clip; float Cost = 0.f; bool bContinuing = false; };

	double Time = 0.0;
	TArray<FMachine> Machines;
	TArray<FMatch> Matches;
	/** Top-level node id -> weight. */
	TMap<FString, float> NodeWeights;
};

/** One traced property value as the object properties trace stores it: parent index (in the same update), path, value. */
struct FAniMantisTracedValue
{
	int32 ParentId = INDEX_NONE;
	/** The property's name path (".RewindTrace.Machines.Machines.State"); only its last segment is read. */
	FString Name;
	FString Value;
};

namespace AniMantisRewind
{
	/** Reads RewindTrace's machines, matchers and node weights out of one update's values; false when it is not there. */
	ANIMANTISEDITOR_API bool ParseFrame(TConstArrayView<FAniMantisTracedValue> Values, FAniMantisRewindFrame& Out);
}
