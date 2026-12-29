// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Animation/AnimNodeBase.h"
#include "AniMantisNode_Root.generated.h"

struct FAniMantisGraphInstance;

USTRUCT()
struct FAniMantisNode_Root : public FAnimNode_Base
{
	GENERATED_BODY()
	FPoseLink Source;
	FAniMantisGraphInstance* Owner = nullptr;
	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
	virtual void GatherDebugData(FNodeDebugData& DebugData) override;
};
