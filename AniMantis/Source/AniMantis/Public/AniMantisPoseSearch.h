// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "CoreMinimal.h"
#include "UObject/ObjectMacros.h"

class UAnimationAsset;
class UPoseSearchDatabase;
class USkeleton;

/**
 * Motion matching data for AniMantis graphs (<pose_database> resources). Editor only: the engine indexes pose search
 * databases through the derived data cache in the editor; cooked builds load the saved index.
 */
/** A database's search cost biases (UPoseSearchDatabase BaseCostBias, ContinuingPoseCostBias, LoopingCostBias); unset
 *  ones keep the engine defaults. Negative favours the database / the continuing pose / looping clips. */
struct FAniMantisDatabaseBias
{
	TOptional<float> Base;
	TOptional<float> Continuing;
	TOptional<float> Looping;
};

namespace AniMantisPoseSearch
{
	/**
	 * A MakePoseDatabase option "base_bias=<n>", "continuing_bias=<n>" or "looping_bias=<n>": true when Argument is one
	 * (stored in InOut), false when it is a clip argument. A malformed value is an option with OutWhy set.
	 */
	ANIMANTIS_API bool ParseBiasOption(const FString& Argument, FAniMantisDatabaseBias& InOut, FString& OutWhy);

	/** Writes the set biases into Database (no index rebuild: callers build or save after). */
	ANIMANTIS_API void ApplyBias(UPoseSearchDatabase& Database, const FAniMantisDatabaseBias& Bias);

#if WITH_EDITOR
	/**
	 * A schema (the skeleton plus the engine's default channels: trajectory and pose) and a database holding Clips,
	 * created in the given outers (a package each to save them, or the transient package for tests).
	 */
	ANIMANTIS_API UPoseSearchDatabase* MakeDatabase(UObject* SchemaOuter, FName SchemaName, UObject* DatabaseOuter, FName DatabaseName,
		USkeleton& Skeleton, TConstArrayView<UAnimationAsset*> Clips, EObjectFlags Flags, FString& OutWhy, const FAniMantisDatabaseBias& Bias = FAniMantisDatabaseBias());

	/** Blocks until the database's search index is built; false when indexing failed. */
	ANIMANTIS_API bool BuildIndexNow(const UPoseSearchDatabase& Database);

	/** Clip arguments: object paths, or "<folder>/<wildcard>" (e.g. /Game/Anims/Jog/MF_Jog_*) over the folder's sequences. */
	ANIMANTIS_API TArray<UAnimationAsset*> ResolveClips(TConstArrayView<FString> Arguments, FString& OutWhy);

	/** Creates, indexes and saves <Folder>/PSS_<BaseName> and <Folder>/PSD_<BaseName>; returns the database object path. */
	ANIMANTIS_API FString SaveDatabaseAssets(const FString& Folder, const FString& BaseName, USkeleton& Skeleton,
		TConstArrayView<UAnimationAsset*> Clips, FString& OutWhy, const FAniMantisDatabaseBias& Bias = FAniMantisDatabaseBias());
#endif
}
