// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "CoreMinimal.h"
#include "Compiler/AniMantisDefinition.h"

/**
 * One row per EAniMantisNodeKind: what the compiler, the runtime and the garbage collector need to
 * know about a node kind, in one place instead of a switch in each. Adding a kind means adding its row here (a
 * static_assert counts them and AniMantis.Compiler.NodeKinds checks every row), then its parse (CompileNode) and its
 * build (FAniMantisGraphInstance::Build), which refuse a kind they do not handle instead of shifting node indices.
 */
struct FAniMantisNodeKindInfo
{
	EAniMantisNodeKind Kind;
	/** The XML element (and NodeLang node) name. */
	const TCHAR* Element;
	/** The first format version (<animantis version="N">) that has it. */
	int32 FormatVersion;
	/**
	 * The stock node struct the node built for this kind is, or derives from: the garbage collector reaches the node's
	 * object references (clips, rigs, the UControlRig a rig node creates) through it. Null only for nodes AniMantis
	 * implements itself, which hold no UObject references; stock helper nodes they own (warp controls, the matcher) are
	 * registered with their own struct when built.
	 */
	const TCHAR* StockStruct;
	/** A sequence or blend space player (time_remaining, carry-over of the play time). */
	bool bAssetPlayer;
};

namespace AniMantisNodeKinds
{
	inline constexpr int32 Count = static_cast<int32>(EAniMantisNodeKind::SteadyBone) + 1;

	/** All rows, indexed by the kind. */
	ANIMANTIS_API TConstArrayView<FAniMantisNodeKindInfo> All();
	ANIMANTIS_API const FAniMantisNodeKindInfo& Of(EAniMantisNodeKind Kind);
	/** The row of an XML element name (exact case); null when it is no node element. */
	ANIMANTIS_API const FAniMantisNodeKindInfo* FindElement(FStringView Element);
	/** Whether a source element name is known at this format version (node kinds and the syntax around them). */
	ANIMANTIS_API bool IsSourceElement(FStringView Element, int32 Version);
	/** Every source element name, all versions (for tools that must cover the whole vocabulary). */
	ANIMANTIS_API TArray<FString> SourceElements();
}
