// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.
//
// AniMantis dialect of NodeLang (`#! nodelang 0.4 animantis`, optional header). The module registers two AniMantis
// extension points at startup:
//  - IAniMantisSourceReader for `.ng` sources: the NodeLang tree maps 1:1 onto the element tree the compiler reads
//      animantis(version: 2)                 -> <animantis version="2">
//      inputs { } / graph(output: X) { }     -> section elements
//      Id = kind(Source, key: value) { .. }  -> <kind id="Id" source="Source" key="value"> ..   (pose ports positional)
//      From -> To (when: .., blend: ..)      -> <transition from="From" to="To" when=".." blend=".."/>
//  - IAniMantisConditionCompiler: `when` text in NLX (`Speed > 3 and not Falling`, `State in [1, 2]`, `x in 0..1`, and the
//    word aliases gt/ge/lt/le/eq/ne of the built-in syntax) lowered to AniMantis terms (an OR of AND groups). The runtime
//    keeps evaluating those terms on worker threads: no NodeLang code runs in the animation update. Text that NLX does
//    not accept and that uses no NLX-only symbol falls back to the built-in parser (NotHandled).
//    it applies to `.ng` graphs only, and to XML graphs that ask for it with <animantis conditions="nlx">; every
//    other XML graph compiles with the built-in parser, the same in every host. AniMantis.NodeLang.Conditions 0
//    switches it off (changing it clears the AniMantis compile cache).

#pragma once

#include "CoreMinimal.h"
#include "Compiler/AniMantisConditionCompiler.h"
#include "Compiler/AniMantisSourceReader.h"

// An AniMantis interface change must be reviewed here, not discovered at runtime (the bridge is copied as source,
// so a runtime version check always sees the same constant).
static_assert(IAniMantisConditionCompiler::ApiVersion == 2, "AniMantisNodeLang implements IAniMantisConditionCompiler v2: review the bridge for the new interface");
static_assert(IAniMantisSourceReader::ApiVersion == 1, "AniMantisNodeLang implements IAniMantisSourceReader v1: review the bridge for the new interface");

namespace AniMantisNodeLang
{
	/** The reader's work without the modular feature (tests, tools). */
	ANIMANTISNODELANG_API bool ReadTree(const FString& SourcePath, TConstArrayView<uint8> Utf8, const FAniMantisCompileLimits& Limits,
		FAniMantisSourceTree& OutTree, FAniMantisDiagnosticList& OutDiagnostics);

	/** The condition compiler's work; ignores the console switch. */
	ANIMANTISNODELANG_API EAniMantisConditionResult CompileCondition(FStringView Source, const FAniMantisConditionEnv& Env,
		TArray<FAniMantisConditionTerm>& OutTerms, FAniMantisConditionError& OutError);

	/** Upper bound on lowered terms: NLX `and` over `or` multiplies groups. */
	inline constexpr int32 MaxTerms = 64;

	class FReader : public IAniMantisSourceReader
	{
	public:
		virtual FString GetFormatName() const override { return TEXT("NodeLang"); }
		virtual bool CanRead(const FString& SourcePath) const override { return SourcePath.EndsWith(TEXT(".ng"), ESearchCase::IgnoreCase); }
		virtual bool Read(const FString& SourcePath, TConstArrayView<uint8> Utf8, const FAniMantisCompileLimits& Limits,
			FAniMantisSourceTree& OutTree, FAniMantisDiagnosticList& OutDiagnostics) const override
		{
			return ReadTree(SourcePath, Utf8, Limits, OutTree, OutDiagnostics);
		}
	};

	class ANIMANTISNODELANG_API FConditionCompiler : public IAniMantisConditionCompiler
	{
	public:
		/** <animantis conditions="nlx"> selects it in any graph. */
		virtual FName GetDialect() const override { return TEXT("nlx"); }
		/** Without the attribute: NodeLang graphs only (`.ng`, e.g. unarmed.anim.ng). */
		virtual bool AppliesByDefault(const FString& SourcePath) const override { return SourcePath.EndsWith(TEXT(".ng"), ESearchCase::IgnoreCase); }
		virtual EAniMantisConditionResult Compile(FStringView Source, const FAniMantisConditionEnv& Env,
			TArray<FAniMantisConditionTerm>& OutTerms, FAniMantisConditionError& OutError) const override;
	};
}
