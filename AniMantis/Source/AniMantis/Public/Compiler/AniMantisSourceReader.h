// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.
//
// Extension point: another plugin can teach the compiler a source format WITHOUT AniMantis depending on it. A reader
// turns source bytes into the neutral element tree the compiler already consumes (XML: an element; NodeLang: a
// declaration); the compiler then runs unchanged (same diagnostics, limits and definitions). XML stays built in.
//
// Register from the other plugin's module (StartupModule / ShutdownModule):
//   IModularFeatures::Get().RegisterModularFeature(IAniMantisSourceReader::GetModularFeatureName(), &Reader);
// The AniMantisNodeLang plugin does this for `.ng` sources. Registering or unregistering a reader clears the
// compile cache. Readers run on the game thread (the compiler's only thread).

#pragma once

#include "CoreMinimal.h"
#include "Features/IModularFeature.h"
#include "Compiler/AniMantisCompiler.h"
#include "Compiler/AniMantisDiagnostic.h"

/** One element of the neutral tree. Node 0 is the root; Parent indexes Nodes. */
struct FAniMantisSourceNode
{
	FString Name;
	int32 Line = 0;
	int32 Parent = INDEX_NONE;
	TArray<int32> Children;
	/** Authored order; names must be unique per node. */
	TArray<TPair<FString, FString>> Attributes;
};

struct FAniMantisSourceTree
{
	TArray<FAniMantisSourceNode> Nodes;
};

class IAniMantisSourceReader : public IModularFeature
{
public:
	/** Bumped when the tree or this interface changes; the compiler ignores readers built against another version. */
	static constexpr int32 ApiVersion = 1;
	static FName GetModularFeatureName() { static const FName Name(TEXT("AniMantisSourceReader")); return Name; }

	virtual ~IAniMantisSourceReader() = default;
	virtual int32 GetApiVersion() const { return ApiVersion; }
	/** e.g. "NodeLang" (diagnostics, logs). */
	virtual FString GetFormatName() const = 0;
	/** True when this reader owns the path (by extension, lowercase, e.g. ".ng"). */
	virtual bool CanRead(const FString& SourcePath) const = 0;
	/** Same contract as the XML reader: true only when no error was added; Line = source line; enforce Limits
	 *  (MaxBytes before parsing, MaxElements / MaxDepth / MaxAttributes while building the tree). */
	virtual bool Read(const FString& SourcePath, TConstArrayView<uint8> Utf8, const FAniMantisCompileLimits& Limits,
		FAniMantisSourceTree& OutTree, FAniMantisDiagnosticList& OutDiagnostics) const = 0;
};
