// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "CoreMinimal.h"
#include "UObject/ObjectMacros.h"

class UMirrorDataTable;
class USkeleton;

/** Mirror data tables for the mirror node (<mirror_table> resources). Editor only: the rows come from the skeleton. */
namespace AniMantisMirrorTable
{
#if WITH_EDITOR
	/** A table for the skeleton from the project's left / right find-replace rules, mirrored across X; null on failure. */
	ANIMANTIS_API UMirrorDataTable* Make(UObject* Outer, FName Name, USkeleton& Skeleton, EObjectFlags Flags, FString& OutWhy);

	/** Creates and saves <Folder>/MDT_<Name>; returns the object path (empty with a reason on failure). */
	ANIMANTIS_API FString Save(const FString& Folder, const FString& Name, USkeleton& Skeleton, FString& OutWhy);
#endif
}
