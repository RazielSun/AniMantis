// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Compiler/AniMantisDiagnostic.h"

namespace AniMantisSourcePath
{
	/** Project-relative input -> canonical project-relative path (forward slashes). False + one diagnostic otherwise. */
	ANIMANTIS_API bool Normalize(const FString& In, const FString& ProjectDir, FString& OutRelative, FString& OutAbsolute,
		FAniMantisDiagnosticList& Out);

	/** Bounded read of an already-normalized absolute path; FileReadFailed / LimitBytes. */
	ANIMANTIS_API bool ReadBounded(const FString& Absolute, const FString& Relative, int32 MaxBytes, TArray<uint8>& OutBytes,
		FAniMantisDiagnosticList& Out);
}
