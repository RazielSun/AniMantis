// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Compiler/AniMantisDefinition.h"
#include "Compiler/AniMantisDiagnostic.h"

class USkeleton;

namespace AniMantisResolver
{
	/**
	 * Game thread. Loads every resource (synchronously) and checks it against the target skeleton, then the node checks
	 * that need assets or the skeleton (slot names, layered bones, additive aim offsets). OutResources lines up with
	 * Definition.Resources only on success.
	 */
	ANIMANTIS_API bool Resolve(const FAniMantisDefinition& Definition, const USkeleton& Target, TArray<UObject*>& OutResources, FAniMantisDiagnosticList& OutDiagnostics);

	/**
	 * The node checks that read the loaded assets, not the skeleton: an aim offset's blend space is additive, a
	 * distance-matched sequence or clip player carries its curve. Resolve runs them; a layer's resource overrides run
	 * them again on the replaced assets. Resources lines up with Definition.Resources. False when one fails.
	 */
	ANIMANTIS_API bool CheckResourceUse(const FAniMantisDefinition& Definition, TConstArrayView<UObject*> Resources, FAniMantisDiagnosticList& OutDiagnostics);

	/**
	 * Editor builds, game worlds (PIE, uncooked -game): blocks until every pose search database among Resources has its
	 * index, so motion matching does not skip its searches -- and leave the graph's first frames without a matched pose
	 * -- while Resolve's asynchronous index build is still running. An index already built costs one status query. No-op
	 * without the editor: a cooked build ships its indices. Game thread.
	 */
	ANIMANTIS_API void WaitForPoseIndexes(TConstArrayView<UObject*> Resources);

	/** A and B are the same skeleton or one lists the other as compatible (what Resolve accepts for assets). */
	ANIMANTIS_API bool Compatible(const USkeleton& A, const USkeleton& B);

	/**
	 * Resolve remembers each successful resolution per source (path and hash) and skeleton (a crowd's spawns do not
	 * load every resource by path again); entries whose objects were collected resolve again. Game thread.
	 */
	ANIMANTIS_API void ClearCache();
	ANIMANTIS_API int32 GetCacheHits();
}
