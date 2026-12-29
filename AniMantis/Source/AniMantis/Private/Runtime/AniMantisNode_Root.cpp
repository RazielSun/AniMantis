// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Runtime/AniMantisNode_Root.h"

#include "AniMantisLog.h"
#include "Runtime/AniMantisGraphInstance.h"

void FAniMantisNode_Root::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	if (Owner)
	{
		// A re-initialization starts smoothed inputs at their source again (a reload's carry-over resumes them).
		Owner->ResetSmoothedInputs();
	}
	Source.Initialize(Context);
}

void FAniMantisNode_Root::CacheBones_AnyThread(const FAnimationCacheBonesContext& Context)
{
	Source.CacheBones(Context);
}

void FAniMantisNode_Root::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	SCOPE_CYCLE_COUNTER(STAT_AniMantis_Update);
	INC_DWORD_STAT(STAT_AniMantis_Instances);
	if (Owner)
	{
		Owner->bLastUpdateOnWorker = !IsInGameThread();
		Owner->ApplyCarryOver(Context);
		Owner->SmoothInputs(Context.GetDeltaTime());
		Owner->ApplyInputs(Owner->CurrentSnapshot);
		Owner->UpdatePathTrajectories(Context.GetDeltaTime());
	}
	Source.Update(Context);
	if (Owner)
	{
		// Cache nodes update their sources now, each with its highest-weighted caller (as the stock cached poses).
		Owner->UpdateCaches();
		Owner->RecordRuntime();
	}
}

void FAniMantisNode_Root::Evaluate_AnyThread(FPoseContext& Output)
{
	SCOPE_CYCLE_COUNTER(STAT_AniMantis_Evaluate);
	Source.Evaluate(Output);
}

void FAniMantisNode_Root::GatherDebugData(FNodeDebugData& DebugData)
{
	DebugData.AddDebugItem(DebugData.GetNodeName(this));
	Source.GatherDebugData(DebugData);
}