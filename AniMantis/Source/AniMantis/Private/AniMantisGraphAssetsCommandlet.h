// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Commandlets/Commandlet.h"

#include "AniMantisGraphAssetsCommandlet.generated.h"

/**
 * Headless graph assets: `UnrealEditor-Cmd <project> -run=AniMantisGraphAssets [-check] [-create] [-folder=/Game/...]`.
 *   default   refresh every UAniMantisGraphAsset from its SourceFile (saved only when the text or resources changed)
 *   -create   also create GA_<name> for every graph under Content/AniMantis that has none (in -folder, default
 *             /Game/AniMantis/Graphs)
 *   -check    change nothing; exit 1 when an asset's text differs from its SourceFile (a stale cooked graph)
 * Exit code 0 when every asset is current (or was made current), 1 otherwise.
 */
UCLASS()
class UAniMantisGraphAssetsCommandlet : public UCommandlet
{
	GENERATED_BODY()
public:
	UAniMantisGraphAssetsCommandlet();
	virtual int32 Main(const FString& Params) override;
};
