// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.
// Adapted from AdamskAI ADSKXmlReader (MIT)

#pragma once

#include "CoreMinimal.h"
#include "Compiler/AniMantisDiagnostic.h"
#include "Misc/SecureHash.h"

struct FAniMantisXmlAttribute
{
	FString Name;
	FString Value;
};

struct FAniMantisXmlElement
{
	FString Name;
	int32 Line = 0;
	int32 Parent = INDEX_NONE;
	TArray<int32> Children;
	/** Authored order. Expat has already rejected duplicates. */
	TArray<FAniMantisXmlAttribute> Attributes;

	/** Exact-case attribute lookup; null when absent. */
	const FString* FindAttribute(FStringView AttributeName) const;
};

/** Element zero is the single root after a successful read. */
struct FAniMantisXmlDocument
{
	TArray<FAniMantisXmlElement> Elements;
	/** SHA-1 of the exact UTF-8 bytes handed to the parser. */
	FSHAHash SourceHash;
};

/** Private mirror of the matching FAniMantisCompileLimits fields; the compiler maps them. */
struct FAniMantisReadLimits
{
	int32 MaxBytes = 256 * 1024;
	int32 MaxElements = 1024;
	int32 MaxDepth = 8;
	int32 MaxAttributes = 16;
	int32 MaxDiagnostics = 32;
};

namespace AniMantisXml
{
	/** Works on the exact byte buffer. True only when no diagnostic was added. Does not reset the list. */
	bool Read(const FString& SourcePath, TConstArrayView<uint8> Bytes, const FAniMantisReadLimits& Limits,
		FAniMantisXmlDocument& OutDocument, FAniMantisDiagnosticList& OutDiagnostics);
}
