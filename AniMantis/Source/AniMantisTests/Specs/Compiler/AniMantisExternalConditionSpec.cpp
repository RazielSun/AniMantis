// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "CQTest.h"
#include "Compiler/AniMantisConditionCompiler.h"
#include "Async/Async.h"
#include "Support/AniMantisCompileTestUtils.h"

namespace FAniMantisExternalConditionSpecPrivate
{
	using namespace AniMantisTest;

	/** In-test double: returns a fixed result, marking compiled terms with a recognisable literal. */
	class FDoubleCompiler : public IAniMantisConditionCompiler
	{
	public:
		explicit FDoubleCompiler(const EAniMantisConditionResult InResult, const float InMarker = 0.75f) : Result(InResult), Marker(InMarker) {}

		virtual FName GetDialect() const override { return Dialect; }
		virtual bool AppliesByDefault(const FString& SourcePath) const override { return bByDefault; }
		virtual int32 GetPriority() const override { return Priority; }

		virtual EAniMantisConditionResult Compile(FStringView Source, const FAniMantisConditionEnv& Env,
			TArray<FAniMantisConditionTerm>& OutTerms, FAniMantisConditionError& OutError) const override
		{
			++Calls;
			LastInputs = Env.Inputs.Num();
			LastPath = Env.SourcePath;
			LastDialect = Env.Dialect;
			if (Result == EAniMantisConditionResult::Compiled)
			{
				FAniMantisConditionTerm Term;
				Term.Left.Kind = BadInputIndex != INDEX_NONE ? EAniMantisOperandKind::Input : EAniMantisOperandKind::Literal;
				Term.Left.InputIndex = BadInputIndex;
				Term.Left.Literal = Marker;
				OutTerms.Add(Term);
			}
			if (!Warning.IsEmpty())
			{
				OutError.Warnings.Add(Warning);
			}
			if (Result == EAniMantisConditionResult::Error)
			{
				OutError.Offset = 2;
				OutError.Length = 3;
				OutError.Message = TEXT("double says no");
			}
			return Result;
		}

		EAniMantisConditionResult Result;
		/** Not INDEX_NONE: the compiled term reads this (out of range) input. */
		int32 BadInputIndex = INDEX_NONE;
		float Marker = 0.75f;
		/** Not empty: added to every Compile's warnings. */
		FString Warning;
		FName Dialect;
		bool bByDefault = true;
		int32 Priority = 0;
		mutable int32 Calls = 0;
		mutable int32 LastInputs = 0;
		mutable FString LastPath;
		mutable FName LastDialect;
	};

	/** Replaces the registered compilers on this thread only; nothing process-global is touched. */
	struct FRegistered
	{
		explicit FRegistered(FDoubleCompiler& A, FDoubleCompiler* B = nullptr)
			: Scope(MakeList(A, B)) {}
		static TArray<const IAniMantisConditionCompiler*> MakeList(FDoubleCompiler& A, FDoubleCompiler* B)
		{
			TArray<const IAniMantisConditionCompiler*> List{&A};
			if (B)
			{
				List.Add(B);
			}
			return List;
		}
		FAniMantisScopedConditionModeForTest Scope;
	};

	FString Document(const TCHAR* RootAttributes = TEXT(""))
	{
		return FString::Printf(TEXT(
			"<animantis version=\"2\"%s>\n  <inputs>\n    <float id=\"Speed\" source=\"pawn.ground_speed\"/>\n    <bool id=\"Falling\" source=\"pawn.is_falling\"/>\n  </inputs>\n"
			"  <resources>\n    <sequence id=\"Idle\" path=\"%s\"/>\n    <blendspace id=\"Jog\" path=\"%s\"/>\n  </resources>\n"
			"  <graph output=\"Out\">\n    <state_machine id=\"Out\">\n      <state id=\"A\" pose=\"IdleP\"/>\n      <state id=\"B\" pose=\"JogP\"/>\n"
			"      <transition from=\"A\" to=\"B\" when=\"Speed gt 3 and not Falling\"/>\n    </state_machine>\n"
			"    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <blendspace id=\"JogP\" asset=\"Jog\" x=\"0\" y=\"Speed\"/>\n  </graph>\n</animantis>\n"),
			RootAttributes, IdlePath, JogPath);
	}

	const FAniMantisTransitionDesc& FirstTransition(const FAniMantisDefinitionPtr& Def)
	{
		return Def->Machines[0].Transitions[0];
	}
}

using namespace FAniMantisExternalConditionSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisExternalConditionSpec, "AniMantis.Compiler.ExternalCondition",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TEST_METHOD(NoneUsesBuiltIn)
	{
		FAniMantisScopedConditionModeForTest Mode(EAniMantisConditionMode::BuiltInOnly);
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Document(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid()));
		ASSERT_THAT(AreEqual(2, FirstTransition(Def).Condition.Num()));
	}

	TEST_METHOD(CompiledIsFinal)
	{
		FDoubleCompiler Double(EAniMantisConditionResult::Compiled);
		FRegistered Scope(Double);
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Document(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid()));
		ASSERT_THAT(AreEqual(1, FirstTransition(Def).Condition.Num()));
		ASSERT_THAT(IsTrue(FirstTransition(Def).Condition[0].Left.Literal == Double.Marker));
		ASSERT_THAT(AreEqual(FString(TEXT("test.xml")), Double.LastPath));
		ASSERT_THAT(AreEqual(2, Double.LastInputs));
	}

	TEST_METHOD(ErrorDoesNotFallBack)
	{
		FDoubleCompiler Double(EAniMantisConditionResult::Error);
		FRegistered Scope(Double);
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Document(), Out);
		ASSERT_THAT(IsFalse(Def.IsValid()));
		ASSERT_THAT(AreEqual(1, Out.Items.Num()));
		ASSERT_THAT(IsTrue(Out.Items[0].Code == EAniMantisDiagnosticCode::InvalidCondition));
		ASSERT_THAT(IsTrue(Out.Items[0].Message.Contains(TEXT("double says no"))));
		ASSERT_THAT(IsTrue(Out.Items[0].Message.Contains(TEXT("2..5"))));
	}

	TEST_METHOD(InvalidTermRejected)
	{
		FDoubleCompiler Double(EAniMantisConditionResult::Compiled);
		Double.BadInputIndex = 99;
		FRegistered Scope(Double);
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Document(), Out);
		ASSERT_THAT(IsFalse(Def.IsValid()));
		ASSERT_THAT(AreEqual(1, Out.Items.Num()));
		ASSERT_THAT(IsTrue(Out.Items[0].Code == EAniMantisDiagnosticCode::InvalidCondition));
	}

	TEST_METHOD(NotHandledFallsBack)
	{
		FDoubleCompiler Double(EAniMantisConditionResult::NotHandled);
		FRegistered Scope(Double);
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Document(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid()));
		ASSERT_THAT(AreEqual(2, FirstTransition(Def).Condition.Num()));
		ASSERT_THAT(AreEqual(1, Double.Calls));
	}

	/** Two compilers coexist; the higher priority one compiles, a NotHandled one passes the text on. */
	TEST_METHOD(TwoCompilersByPriority)
	{
		FDoubleCompiler Low(EAniMantisConditionResult::Compiled, 0.25f);
		FDoubleCompiler High(EAniMantisConditionResult::Compiled, 0.5f);
		High.Priority = 10;
		FRegistered Scope(Low, &High);
		FAniMantisDiagnosticList Out;
		FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Document(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid()));
		ASSERT_THAT(IsTrue(FirstTransition(Def).Condition[0].Left.Literal == 0.5f, TEXT("the higher priority compiler wins")));
		ASSERT_THAT(AreEqual(0, Low.Calls));

		High.Result = EAniMantisConditionResult::NotHandled;
		Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Document(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid()));
		ASSERT_THAT(IsTrue(FirstTransition(Def).Condition[0].Left.Literal == 0.25f, TEXT("NotHandled passes to the next one")));
	}

	/** A compiler that does not apply by default is used only by graphs naming its dialect. */
	TEST_METHOD(DialectSelectsTheCompiler)
	{
		FDoubleCompiler Nlx(EAniMantisConditionResult::Compiled);
		Nlx.Dialect = TEXT("nlx");
		Nlx.bByDefault = false;
		FRegistered Scope(Nlx);
		FAniMantisDiagnosticList Out;
		FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Document(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid()));
		ASSERT_THAT(AreEqual(2, FirstTransition(Def).Condition.Num(), TEXT("without the attribute: the built-in parser")));
		ASSERT_THAT(AreEqual(0, Nlx.Calls));

		Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Document(TEXT(" conditions=\"NLX\"")), Out);
		ASSERT_THAT(IsTrue(Def.IsValid()));
		ASSERT_THAT(AreEqual(1, FirstTransition(Def).Condition.Num(), TEXT("conditions=\"nlx\" selects it")));
		ASSERT_THAT(IsTrue(Nlx.LastDialect == FName(TEXT("nlx"))));

		Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Document(TEXT(" conditions=\"other\"")), Out);
		ASSERT_THAT(IsFalse(Def.IsValid(), TEXT("a dialect nobody registered is an error")));
		ASSERT_THAT(IsTrue(Out.Items.Num() > 0 && Out.Items[0].Message.Contains(TEXT("other"))));
	}

	/** A compiler's warnings become warning diagnostics (each once per graph); the definition still compiles. */
	TEST_METHOD(CompilerWarningsAreListedOnce)
	{
		FDoubleCompiler Double(EAniMantisConditionResult::Compiled);
		Double.Warning = TEXT("input 'is-falling' cannot be written in this language");
		FRegistered Scope(Double);
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Document(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid()));
		ASSERT_THAT(IsFalse(Out.HasErrors()));
		ASSERT_THAT(AreEqual(1, Out.Items.Num()));
		ASSERT_THAT(IsTrue(Out.Items[0].Severity == EAniMantisSeverity::Warning && Out.Items[0].Message.Contains(TEXT("is-falling"))));
	}

	/** conditions="builtin" ignores every registered compiler. */
	TEST_METHOD(BuiltInDialectIgnoresCompilers)
	{
		FDoubleCompiler Double(EAniMantisConditionResult::Compiled);
		FRegistered Scope(Double);
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Document(TEXT(" conditions=\"builtin\"")), Out);
		ASSERT_THAT(IsTrue(Def.IsValid()));
		ASSERT_THAT(AreEqual(2, FirstTransition(Def).Condition.Num()));
		ASSERT_THAT(AreEqual(0, Double.Calls));
	}

	TEST_METHOD(ModeOverrideIsolated)
	{
		FDoubleCompiler Double(EAniMantisConditionResult::Compiled);
		FRegistered Scope(Double);
		int32 OtherCalls = -1;
		{
			FAniMantisScopedConditionModeForTest Mode(EAniMantisConditionMode::BuiltInOnly);
			FAniMantisDiagnosticList Out;
			const FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Document(), Out);
			ASSERT_THAT(IsTrue(Def.IsValid()));
			ASSERT_THAT(AreEqual(2, FirstTransition(Def).Condition.Num()));
			ASSERT_THAT(AreEqual(0, Double.Calls));

			// Another thread does not see this thread's mode: with no override of its own it never reaches the double.
			Async(EAsyncExecution::Thread, [&OtherCalls, &Double]
			{
				FAniMantisDiagnosticList OtherOut;
				AniMantisCompiler::CompileString(TEXT("test.xml"), Document(), OtherOut);
				OtherCalls = Double.Calls;
			}).Wait();
			ASSERT_THAT(AreEqual(0, OtherCalls));
		}
		// The scope restored the outer list: the double is used again.
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Document(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid()));
		ASSERT_THAT(AreEqual(1, FirstTransition(Def).Condition.Num()));
	}
};
#endif
