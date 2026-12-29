// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Logging/LogMacros.h"
#include "Stats/Stats.h"

DECLARE_LOG_CATEGORY_EXTERN(LogAniMantis, Log, All);

/** stat AniMantis: game-thread input gathering and the worker-side graph update and evaluation. */
DECLARE_STATS_GROUP(TEXT("AniMantis"), STATGROUP_AniMantis, STATCAT_Advanced);
DECLARE_CYCLE_STAT_EXTERN(TEXT("Inputs (game thread)"), STAT_AniMantis_Inputs, STATGROUP_AniMantis, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Graph update"), STAT_AniMantis_Update, STATGROUP_AniMantis, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Graph evaluate"), STAT_AniMantis_Evaluate, STATGROUP_AniMantis, );
DECLARE_DWORD_ACCUMULATOR_STAT_EXTERN(TEXT("Graph instances"), STAT_AniMantis_Instances, STATGROUP_AniMantis, );