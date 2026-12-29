// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Compiler/AniMantisDefinition.h"
#include "Compiler/AniMantisDiagnostic.h"

struct FAniMantisCompileLimits
{
	int32 MaxBytes = 256 * 1024;
	int32 MaxElements = 1024;
	int32 MaxDepth = 8;
	int32 MaxAttributes = 40; // motion_matching with a clip graph uses 34
	int32 MaxInputs = 256;
	int32 MaxResources = 128;
	int32 MaxNodes = 128;
	int32 MaxIdLength = 64;
	int32 MaxDiagnostics = 32;
};

/**
 * Tooling (editor schemas): while one is alive on the calling thread, every compile on that
 * thread records, per source element, the attribute names the compiler accepts there. The compiler's own checks are
 * the only list; nothing else needs to mirror them. Not for game code.
 */
struct ANIMANTIS_API FAniMantisAttributeRecorder
{
	FAniMantisAttributeRecorder();
	~FAniMantisAttributeRecorder();
	FAniMantisAttributeRecorder(const FAniMantisAttributeRecorder&) = delete;
	FAniMantisAttributeRecorder& operator=(const FAniMantisAttributeRecorder&) = delete;

	/** Element name -> accepted attribute names (union over every check that ran for it). */
	TMap<FString, TSet<FString>> Accepted;

private:
	FAniMantisAttributeRecorder* Previous = nullptr;
};

namespace AniMantisCompiler
{
	/** Every entry point resets Out first. The result is null whenever Out.HasErrors(); never partial. */
	ANIMANTIS_API FAniMantisDefinitionPtr CompileBytes(const FString& SourcePath, TConstArrayView<uint8> Utf8,
		FAniMantisDiagnosticList& Out, const FAniMantisCompileLimits& Limits = FAniMantisCompileLimits());

	/** Test convenience: converts to UTF-8, then CompileBytes. */
	ANIMANTIS_API FAniMantisDefinitionPtr CompileString(const FString& SourcePath, const FString& Text,
		FAniMantisDiagnosticList& Out, const FAniMantisCompileLimits& Limits = FAniMantisCompileLimits());

	/** Normalize, ReadBounded, then CompileBytes. The definition's SourcePath is the canonical relative path. */
	ANIMANTIS_API FAniMantisDefinitionPtr CompileFile(const FString& ProjectRelative, FAniMantisDiagnosticList& Out,
		const FAniMantisCompileLimits& Limits = FAniMantisCompileLimits());

	/**
	 * Game thread only. CompileFile through a process-wide cache keyed by the canonical path and validated by file size
	 * and modification time, so N actors on one graph compile it once. Definitions are immutable and shared.
	 * bForceRecompile skips the lookup (Reload). A failed compile never replaces a cached definition.
	 */
	ANIMANTIS_API FAniMantisDefinitionPtr CompileFileCached(const FString& ProjectRelative, FAniMantisDiagnosticList& Out,
		bool bForceRecompile = false, const FAniMantisCompileLimits& Limits = FAniMantisCompileLimits());

	/** Hash of what decides a definition besides its text: condition mode, condition compilers, source readers. The
	 *  compile caches recompile when it changes (e.g. AniMantisNodeLang registered after a graph was cached). */
	ANIMANTIS_API uint32 EnvironmentStamp();

	ANIMANTIS_API void ClearCache();
	ANIMANTIS_API int32 GetCacheSize();
}
