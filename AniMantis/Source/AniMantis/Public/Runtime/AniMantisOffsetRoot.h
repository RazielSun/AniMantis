// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "CoreMinimal.h"

/** motion_matching offset_root: the offset's arithmetic, apart from the node. */
namespace AniMantisOffsetRoot
{
	/**
	 * One step of the offset (degrees the root's world yaw differs from the component's): the component turned
	 * ComponentYawDelta, the source's root motion turned ClipYaw. Hold: the clip may only consume the offset;
	 * else it applies whole and the offset decays by HalfLife (the stock
	 * damper); held, it decays by HoldHalfLife after the clip (0: not at all). A negative HalfLife does not decay at all.
	 * Clamped to +-MaxYaw (at most 180).
	 */
	ANIMANTIS_API float Step(float Offset, float ComponentYawDelta, float ClipYaw, bool bHold, float HalfLife, float MaxYaw, float DeltaSeconds,
		float HoldHalfLife = 0.f);

	/**
	 * One step of the translation offset (world, on the ground plane: the root's position minus the component's): the
	 * component moved ComponentDelta, the source's root motion moved ClipDelta (world); then it decays by HalfLife and is
	 * clamped to MaxDistance. A component jump past TeleportDistance clears it.
	 */
	ANIMANTIS_API FVector2D StepTranslation(const FVector2D& Offset, const FVector2D& ComponentDelta, const FVector2D& ClipDelta, float HalfLife,
		float MaxDistance, float DeltaSeconds, float TeleportDistance = 200.f);
}
