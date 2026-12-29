// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "CoreMinimal.h"
#include "Features/IModularFeature.h"
#include "Compiler/AniMantisDefinition.h"

/** NotHandled: the built-in parser compiles. Compiled and Error are final. */
enum class EAniMantisConditionResult : uint8
{
	NotHandled,
	Compiled,
	Error,
};

/** One declared input, in definition order: a Compiled operand's InputIndex indexes this array. */
struct FAniMantisConditionInputDesc
{
	FName Name;
	bool bBool = false;
};

struct FAniMantisConditionEnv
{
	TArray<FAniMantisConditionInputDesc> Inputs;
	/** The transition's source state is a sequence or blendspace, so time_remaining is readable. */
	bool bSourceHasTimeRemaining = false;
	/** The graph being compiled (its definition's SourcePath, e.g. Content/AniMantis/unarmed.anim.ng). */
	FString SourcePath;
	/** The graph's <animantis conditions="..."> (lowercase); None without the attribute. */
	FName Dialect;
};

/** A character span inside the `when` text. */
struct FAniMantisConditionError
{
	int32 Offset = 0;
	int32 Length = 0;
	FString Message;
	/** Whatever the result: notes for the author (e.g. an input name the condition language cannot write). AniMantis
	 *  lists each distinct one once per graph as a warning; the definition still compiles. */
	TArray<FString> Warnings;
};

/**
 * An external `when=` compiler (modular feature). It runs only while a definition compiles; worker threads read the
 * resulting FAniMantisConditionTerm arrays and never call it.
 *
 * Several may be registered. For a graph with <animantis conditions="name"> the compilers whose GetDialect() is
 * that name are used ("builtin": none, the built-in parser only; a name nobody registered is a compile error). For a
 * graph without the attribute, the compilers whose AppliesByDefault(SourcePath) is true are used. The candidates are
 * tried highest GetPriority() first (registration order on ties): Compiled and Error are final, NotHandled passes the
 * text to the next one and finally to the built-in parser.
 */
class ANIMANTIS_API IAniMantisConditionCompiler : public IModularFeature
{
public:
	static FName GetModularFeatureName() { return TEXT("AniMantisConditionCompiler"); }

	/** Interface version: a compiler built against another one is ignored (with a warning), like a source reader.
	 *  v2: Env.SourcePath / Env.Dialect, GetDialect, AppliesByDefault, GetPriority. */
	static constexpr int32 ApiVersion = 2;
	virtual int32 GetApiVersion() const { return ApiVersion; }

	/** The name a graph selects this compiler with (<animantis conditions="name">, lowercase); None: never by name. */
	virtual FName GetDialect() const { return NAME_None; }
	/** Whether this compiler takes the conditions of a graph that has no `conditions` attribute. */
	virtual bool AppliesByDefault(const FString& SourcePath) const { return true; }
	/** Order among the compilers that apply to a graph: higher first. */
	virtual int32 GetPriority() const { return 0; }

	virtual EAniMantisConditionResult Compile(FStringView Source, const FAniMantisConditionEnv& Env,
		TArray<FAniMantisConditionTerm>& OutTerms, FAniMantisConditionError& OutError) const = 0;
};

enum class EAniMantisConditionMode : uint8
{
	Auto,
	/** Ignore registered compilers. */
	BuiltInOnly,
	/** Never fall back to the built-in parser: no compiler or NotHandled is an error. */
	ExternalOnly,
};

#if WITH_DEV_AUTOMATION_TESTS
/**
 * Selects the condition mode for the current thread until destroyed. Other threads are unaffected, and no registered
 * feature is touched. The second form replaces the registered compilers with exactly this list (mode Auto).
 */
class ANIMANTIS_API FAniMantisScopedConditionModeForTest
{
public:
	explicit FAniMantisScopedConditionModeForTest(EAniMantisConditionMode Mode);
	explicit FAniMantisScopedConditionModeForTest(TConstArrayView<const IAniMantisConditionCompiler*> Compilers);
	~FAniMantisScopedConditionModeForTest();
	FAniMantisScopedConditionModeForTest(const FAniMantisScopedConditionModeForTest&) = delete;
	FAniMantisScopedConditionModeForTest& operator=(const FAniMantisScopedConditionModeForTest&) = delete;

private:
	EAniMantisConditionMode SavedMode;
	const TArray<const IAniMantisConditionCompiler*>* SavedList;
	TArray<const IAniMantisConditionCompiler*> List;
};
#endif
