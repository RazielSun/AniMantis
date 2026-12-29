// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "CQTest.h"
#include "AniMantisNodeLang.h"
#include "AniMantisNodeLangTestUtils.h"
#include "HAL/IConsoleManager.h"

namespace FAniMantisNodeLangSpecPrivate
{
	using namespace AniMantisNodeLangTest;

	FAniMantisDefinitionPtr Compile(const FString& Path, const FString& Text, FAniMantisDiagnosticList& Out)
	{
		return AniMantisCompiler::CompileString(Path, Text, Out);
	}

	const TCHAR* Graph = TEXT(
		"#! nodelang 0.4 animantis\n"
		"animantis(version: 2)\n"
		"inputs {\n"
		"  Speed = float(source: pawn.ground_speed)\n"
		"  Falling = bool(source: pawn.is_falling)\n"
		"}\n"
		"resources {\n"
		"  Idle = sequence(path: \"/Game/Characters/Mannequins/Animations/MM_Rifle_Idle_Hipfire.MM_Rifle_Idle_Hipfire\")\n"
		"  Jog = blendspace(path: \"/Game/Characters/Mannequins/Anims/Rifle/BS_Rifle_Locomotion.BS_Rifle_Locomotion\")\n"
		"}\n"
		"graph(output: Out) {\n"
		"  Out = state_machine(entry: A) {\n"
		"    A = state(IdleP)\n"
		"    B = state(JogP)\n"
		"    A -> B (when: \"{WHEN}\")\n"
		"  }\n"
		"  IdleP = sequence(asset: Idle)\n"
		"  JogP = blendspace(asset: Jog, x: 0, y: Speed)\n"
		"}\n");

	FString GraphWith(const FString& When) { return FString(Graph).Replace(TEXT("{WHEN}"), *When); }

	/** Terms of the single transition of GraphWith(When), as the fingerprint prints them; empty plus diagnostics on failure. */
	FString Terms(const FString& When, FAniMantisDiagnosticList& Out)
	{
		const FAniMantisDefinitionPtr Def = Compile(TEXT("Content/AniMantis/t.anim.ng"), GraphWith(When), Out);
		if (!Def.IsValid()) return FString();
		FString S;
		for (const FAniMantisConditionTerm& C : Def->Machines[0].Transitions[0].Condition)
		{
			S += FString::Printf(TEXT("[%s%s%d:%d:%g:%s %d %d:%d:%g:%s]"), C.bOrBefore ? TEXT("|") : TEXT(""), C.bNot ? TEXT("!") : TEXT(""), int32(C.Left.Kind), C.Left.InputIndex, C.Left.Literal, *C.Left.Name.ToString(),
				int32(C.Compare), int32(C.Right.Kind), C.Right.InputIndex, C.Right.Literal, *C.Right.Name.ToString());
		}
		return S;
	}
}

using namespace FAniMantisNodeLangSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisNodeLangSpec, "AniMantisNodeLang",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	/** Reader: every corpus graph compiles from .anim.ng to the same definition as from its XML (built-in conditions). */
	// Grammar 0.5: the unquoted forms read exactly as the quoted ones they replace.
	TEST_METHOD(UnquotedFormsMatchQuoted)
	{
		const FString Quoted = GraphWith(TEXT("Falling and Speed > 100"));
		const FString Unquoted = Quoted
			.Replace(TEXT("(when: \"Falling and Speed > 100\")"), TEXT("(when: Falling and Speed > 100)"))
			.Replace(TEXT("path: \"/Game/Characters/Mannequins/Animations/MM_Rifle_Idle_Hipfire.MM_Rifle_Idle_Hipfire\""),
				TEXT("path: /Game/Characters/Mannequins/Animations/MM_Rifle_Idle_Hipfire"))
			.Replace(TEXT("#! nodelang 0.4 animantis"), TEXT("#! nodelang 0.5 animantis"));
		ASSERT_THAT(IsFalse(Unquoted.Contains(TEXT("\"Falling"))));
		FAniMantisDiagnosticList QuotedOut, UnquotedOut;
		const FAniMantisDefinitionPtr A = Compile(TEXT("Content/AniMantis/q.anim.ng"), Quoted, QuotedOut);
		const FAniMantisDefinitionPtr B = Compile(TEXT("Content/AniMantis/u.anim.ng"), Unquoted, UnquotedOut);
		ASSERT_THAT(IsTrue(A.IsValid()));
		ASSERT_THAT(IsTrue(B.IsValid()));
		ASSERT_THAT(AreEqual(A->Machines[0].Transitions[0].Condition.Num(), B->Machines[0].Transitions[0].Condition.Num()));
		ASSERT_THAT(AreEqual(A->Resources.Num(), B->Resources.Num()));
		for (int32 I = 0; I < A->Resources.Num(); ++I)
		{
			ASSERT_THAT(AreEqual(A->Resources[I].Path.ToString(), B->Resources[I].Path.ToString()));
		}
	}

	TEST_METHOD(ListArgumentIsRefused)
	{
		FAniMantisDiagnosticList Out;
		const FString Text = GraphWith(TEXT("Falling")).Replace(TEXT("x: 0, y: Speed"), TEXT("x: [0, 1], y: Speed"));
		ASSERT_THAT(IsFalse(Compile(TEXT("Content/AniMantis/l.anim.ng"), Text, Out).IsValid()));
		ASSERT_THAT(IsTrue(Out.Items.ContainsByPredicate([](const FAniMantisDiagnostic& D) { return D.Message.Contains(TEXT("tuple or list")); })));
	}

	TEST_METHOD(CorpusReaderParity)
	{
		const TArray<FString> Names = CorpusNames();
		ASSERT_THAT(IsTrue(Names.Num() >= 15, *FString::Printf(TEXT("corpus in '%s' has %d graphs"), *CorpusDir(), Names.Num())));
		int32 Equal = 0;
		for (const FString& Base : Names)
		{
			const FString Name = FPaths::GetCleanFilename(Base);
			FString Xml, Ng;
			FFileHelper::LoadFileToString(Xml, *(Base + TEXT(".xml")));
			FFileHelper::LoadFileToString(Ng, *(Base + TEXT(".anim.ng")));
			FAniMantisDiagnosticList DX, DN;
			FAniMantisDefinitionPtr A;
			{
				// XML keeps the built-in word comparisons; the .ng source takes its own path (NLX, grammar 0.5 symbols).
				FAniMantisScopedConditionModeForTest BuiltIn(EAniMantisConditionMode::BuiltInOnly);
				A = Compile(TEXT("Content/AniMantis/") + Name + TEXT(".xml"), Xml, DX);
			}
			const FAniMantisDefinitionPtr B = Compile(TEXT("Content/AniMantis/") + Name + TEXT(".anim.ng"), Ng, DN);
			if (!A.IsValid() || !B.IsValid())
			{
				AddError(FString::Printf(TEXT("%s: xml %s, ng %s"), *Name, A ? TEXT("ok") : *Join(DX), B ? TEXT("ok") : *Join(DN)));
				continue;
			}
			if (Fingerprint(*A) != Fingerprint(*B)) { AddError(FString::Printf(TEXT("%s: definitions differ"), *Name)); continue; }
			++Equal;
		}
		AddInfo(FString::Printf(TEXT("%d/%d graphs identical"), Equal, Names.Num()));
	}

	/** Conditions: every corpus graph compiles to the same definition with the NLX condition compiler as with the built-in parser. */
	TEST_METHOD(CorpusConditionParity)
	{
		const AniMantisNodeLang::FConditionCompiler Compiler;
		int32 Equal = 0, Whens = 0;
		const TArray<FString> Names = CorpusNames();
		for (const FString& Base : Names)
		{
			const FString Name = FPaths::GetCleanFilename(Base);
			FString Xml;
			FFileHelper::LoadFileToString(Xml, *(Base + TEXT(".xml")));
			const FString Path = TEXT("Content/AniMantis/") + Name + TEXT(".xml");
			FAniMantisDiagnosticList DA, DB;
			FAniMantisDefinitionPtr A, B;
			{
				FAniMantisScopedConditionModeForTest Scope(EAniMantisConditionMode::BuiltInOnly);
				A = Compile(Path, Xml, DA);
			}
			{
				// An XML graph takes NLX conditions only when it asks for them.
				FAniMantisScopedConditionModeForTest Scope(TArray<const IAniMantisConditionCompiler*>{ &Compiler });
				B = Compile(Path, Xml.Replace(TEXT("<animantis "), TEXT("<animantis conditions=\"nlx\" ")), DB);
			}
			if (!A.IsValid() || !B.IsValid())
			{
				AddError(FString::Printf(TEXT("%s: built-in %s, nlx %s"), *Name, A ? TEXT("ok") : *Join(DA), B ? TEXT("ok") : *Join(DB)));
				continue;
			}
			for (const FAniMantisMachineDesc& M : A->Machines) for (const FAniMantisTransitionDesc& T : M.Transitions) Whens += T.Condition.Num() > 0;
			if (Fingerprint(*A) != Fingerprint(*B))
			{
				AddError(FString::Printf(TEXT("%s: conditions differ\nbuilt-in:\n%s\nnlx:\n%s"), *Name, *Fingerprint(*A), *Fingerprint(*B)));
				continue;
			}
			++Equal;
		}
		AddInfo(FString::Printf(TEXT("%d/%d graphs identical, %d conditioned transitions"), Equal, Names.Num(), Whens));
	}

	/** NLX-only forms lower to the terms the equivalent built-in text produces. */
	TEST_METHOD(NlxFormsLowerToBuiltInTerms)
	{
		const AniMantisNodeLang::FConditionCompiler Compiler;
		const TPair<const TCHAR*, const TCHAR*> Cases[] = {
			{ TEXT("Speed > 3 and not Falling"), TEXT("Speed gt 3 and not Falling") },
			{ TEXT("Speed >= 3 or Falling"), TEXT("Speed ge 3 or Falling") },
			{ TEXT("not (Speed < 3)"), TEXT("not Speed lt 3") },
			{ TEXT("not (Falling or Speed > 1)"), TEXT("not Falling and not Speed gt 1") },
			{ TEXT("Speed in 1..3"), TEXT("Speed ge 1 and Speed le 3") },
			{ TEXT("Speed in [1, 2]"), TEXT("Speed eq 1 or Speed eq 2") },
			{ TEXT("not (Speed in [1, 2])"), TEXT("not Speed eq 1 and not Speed eq 2") },
			{ TEXT("(Speed > 1 or Falling) and state_time > 0.2"), TEXT("Speed gt 1 and state_time gt 0.2 or Falling and state_time gt 0.2") },
			{ TEXT("Speed > -0.5"), TEXT("Speed gt -0.5") },
			{ TEXT("Falling == true"), TEXT("Falling eq true") },
			{ TEXT("sync_valid:Feet and Speed > 1"), TEXT("sync_valid:Feet and Speed gt 1") },
			{ TEXT("(Falling or not sync_valid:Feet) and Speed > 1"), TEXT("Falling and Speed gt 1 or not sync_valid:Feet and Speed gt 1") },
			{ TEXT("sync_valid:Feet-L and Speed > 1"), TEXT("sync_valid:Feet-L and Speed gt 1") },
			{ TEXT("(sync_valid:Feet.L or sync_valid:Hands) and Falling"), TEXT("sync_valid:Feet.L and Falling or sync_valid:Hands and Falling") },
		};
		for (const TPair<const TCHAR*, const TCHAR*>& Case : Cases)
		{
			FAniMantisDiagnosticList DA, DB;
			FString Expected, Actual;
			{
				FAniMantisScopedConditionModeForTest Scope(EAniMantisConditionMode::BuiltInOnly);
				Expected = Terms(Case.Value, DA);
			}
			{
				FAniMantisScopedConditionModeForTest Scope(TArray<const IAniMantisConditionCompiler*>{ &Compiler });
				Actual = Terms(Case.Key, DB);
			}
			ASSERT_THAT(IsFalse(Expected.IsEmpty(), *(FString(Case.Value) + TEXT(": ") + Join(DA))));
			ASSERT_THAT(AreEqual(Expected, Actual, *(FString(Case.Key) + TEXT(": ") + Join(DB))));
		}
	}

	/** NLX text that AniMantis cannot run reports an NLX-quality error; built-in-only text still falls back. */
	TEST_METHOD(ConditionErrors)
	{
		const AniMantisNodeLang::FConditionCompiler Compiler;
		FAniMantisScopedConditionModeForTest Scope(TArray<const IAniMantisConditionCompiler*>{ &Compiler });
		const TPair<const TCHAR*, const TCHAR*> Errors[] = {
			{ TEXT("Sped > 3"), TEXT("NLX0008") },
			{ TEXT("Speed * 2 > 3"), TEXT("compare inputs") },
			{ TEXT("Speed > 3 &&"), TEXT("NLX0004") },
			{ TEXT("Speed + 1"), TEXT("bool expression") },
			{ TEXT("sync_valid: and Speed > 1"), TEXT("NLX") },
			{ TEXT("sync_valid:Feet-L and sync_valid:Feet_L and Speed > 1"), TEXT("read the same") },
			// A constant a float cannot hold.
			{ TEXT("Speed > 1e39"), TEXT("out of a float's range") },
		};
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(Errors); ++Index)
		{
			FAniMantisDiagnosticList Out;
			const FString Result = Terms(Errors[Index].Key, Out);
			ASSERT_THAT(IsTrue(Result.IsEmpty() && Out.HasErrors(), Errors[Index].Key));
			ASSERT_THAT(IsTrue(Join(Out).Contains(Errors[Index].Value), *(FString(Errors[Index].Key) + TEXT(" -> ") + Join(Out))));
		}
		// time_remaining is valid here (state A plays a sequence) and lowers to the TimeRemaining operand.
		FAniMantisDiagnosticList Ok;
		ASSERT_THAT(IsTrue(Terms(TEXT("time_remaining < 0.2"), Ok).Contains(TEXT("[3:")), *Join(Ok)));
		// Built-in-only text (a bool input compared with a number) is NotHandled by NLX and still compiles.
		FAniMantisDiagnosticList Fallback;
		ASSERT_THAT(IsFalse(Terms(TEXT("Falling eq 1"), Fallback).IsEmpty(), *Join(Fallback)));
	}

	/** Reader diagnostics point at .ng lines; header and @pos are checked. */
	TEST_METHOD(ReaderDiagnostics)
	{
		FAniMantisDiagnosticList Unknown;
		ASSERT_THAT(IsFalse(Compile(TEXT("Content/AniMantis/t.anim.ng"), GraphWith(TEXT("Speed gt 3")).Replace(TEXT("A = state(IdleP)"), TEXT("A = state(IdlP)")), Unknown).IsValid()));
		ASSERT_THAT(AreEqual(13, Unknown.Items[0].Line, *Join(Unknown)));

		FAniMantisDiagnosticList Syntax;
		ASSERT_THAT(IsFalse(Compile(TEXT("Content/AniMantis/t.anim.ng"), GraphWith(TEXT("Speed gt 3")).Replace(TEXT("B = state(JogP)"), TEXT("B = state(JogP")), Syntax).IsValid()));
		ASSERT_THAT(IsTrue(Syntax.Items[0].Line >= 14, *Join(Syntax)));

		FAniMantisDiagnosticList Dialect;
		ASSERT_THAT(IsFalse(Compile(TEXT("Content/AniMantis/t.anim.ng"), GraphWith(TEXT("Speed gt 3")).Replace(TEXT("0.4 animantis"), TEXT("0.4 directorlab")), Dialect).IsValid()));
		ASSERT_THAT(IsTrue(Join(Dialect).Contains(TEXT("wrong dialect")), *Join(Dialect)));

		FAniMantisDiagnosticList Pos;
		ASSERT_THAT(IsFalse(Compile(TEXT("Content/AniMantis/t.anim.ng"), GraphWith(TEXT("Speed gt 3")).Replace(TEXT("IdleP = sequence(asset: Idle)"), TEXT("IdleP = sequence(asset: Idle) @pos(1, 2)")), Pos).IsValid()));
		ASSERT_THAT(IsTrue(Join(Pos).Contains(TEXT("@pos")), *Join(Pos)));

		// No header is fine (the corpus files carry one).
		FAniMantisDiagnosticList NoHeader;
		ASSERT_THAT(IsTrue(Compile(TEXT("Content/AniMantis/t.anim.ng"), GraphWith(TEXT("Speed gt 3")).Replace(TEXT("#! nodelang 0.4 animantis\n"), TEXT("")), NoHeader).IsValid(), *Join(NoHeader)));
	}

	/** Reader diagnostics keep the NodeLang code and column, and NodeLang errors are told apart from XML ones. */
	TEST_METHOD(ReaderDiagnosticsKeepCodeAndColumn)
	{
		FAniMantisDiagnosticList Syntax;
		ASSERT_THAT(IsFalse(Compile(TEXT("Content/AniMantis/t.anim.ng"), GraphWith(TEXT("Speed gt 3")).Replace(TEXT("B = state(JogP)"), TEXT("B = state(JogP ?)")), Syntax).IsValid()));
		ASSERT_THAT(IsTrue(Syntax.Items.Num() > 0 && Syntax.Items[0].Code == EAniMantisDiagnosticCode::XmlMalformed, *Join(Syntax)));
		// `    B = state(JogP ?)`: the '?' is byte column 20
		ASSERT_THAT(IsTrue(Syntax.Items[0].Message.StartsWith(TEXT("NodeLang NL0003 col 20:")), *Join(Syntax)));

		FAniMantisDiagnosticList Dialect;
		ASSERT_THAT(IsFalse(Compile(TEXT("Content/AniMantis/t.anim.ng"), GraphWith(TEXT("Speed gt 3")).Replace(TEXT("0.4 animantis"), TEXT("0.4 directorlab")), Dialect).IsValid()));
		ASSERT_THAT(IsTrue(Dialect.Items[0].Code == EAniMantisDiagnosticCode::InvalidVersion, *Join(Dialect)));

		FAniMantisDiagnosticList Future;
		ASSERT_THAT(IsFalse(Compile(TEXT("Content/AniMantis/t.anim.ng"), GraphWith(TEXT("Speed gt 3")).Replace(TEXT("0.4 animantis"), TEXT("9.9 animantis")), Future).IsValid()));
		ASSERT_THAT(IsTrue(Future.Items[0].Code == EAniMantisDiagnosticCode::InvalidVersion && Future.Items[0].Message.Contains(TEXT("NL0001")), *Join(Future)));
	}

	/**
	 * With the bridge registered (no test override), an XML graph compiles its conditions with the built-in parser,
	 * the same as in a host without the bridge; `conditions="nlx"` or a .ng source selects NLX.
	 */
	TEST_METHOD(XmlGraphsTakeNlxOnlyWhenTheyAskForIt)
	{
		const FString Xml = FString::Printf(TEXT(R"(<animantis version="2">
  <inputs>
    <float id="Speed" source="pawn.ground_speed"/>
  </inputs>
  <resources>
    <sequence id="Idle" path="%s"/>
  </resources>
  <graph output="Out">
    <state_machine id="Out">
      <state id="A" pose="P"/>
      <state id="B" pose="Q"/>
      <transition from="A" to="B" when="Speed &gt; 3"/>
    </state_machine>
    <sequence id="P" asset="Idle"/>
    <sequence id="Q" asset="Idle"/>
  </graph>
</animantis>
)"), TEXT("/Game/Characters/Mannequins/Animations/MM_Rifle_Idle_Hipfire.MM_Rifle_Idle_Hipfire"));
		FAniMantisDiagnosticList Plain;
		ASSERT_THAT(IsFalse(Compile(TEXT("Content/AniMantis/t.xml"), Xml, Plain).IsValid(), TEXT("NLX-only text in a plain XML graph is a built-in parser error")));
		FAniMantisDiagnosticList Asked;
		const FAniMantisDefinitionPtr Nlx = Compile(TEXT("Content/AniMantis/t.xml"), Xml.Replace(TEXT("<animantis "), TEXT("<animantis conditions=\"nlx\" ")), Asked);
		ASSERT_THAT(IsTrue(Nlx.IsValid(), *Join(Asked)));
		ASSERT_THAT(AreEqual(1, Nlx->Machines[0].Transitions[0].Condition.Num()));
		FAniMantisDiagnosticList Ng;
		ASSERT_THAT(IsFalse(Terms(TEXT("Speed > 3"), Ng).IsEmpty(), *Join(Ng)));
	}

	/** Switching AniMantis.NodeLang.Conditions invalidates what AniMantis compiled under the old value. */
	TEST_METHOD(ConditionsSwitchClearsTheCompileCache)
	{
		IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(TEXT("AniMantis.NodeLang.Conditions"));
		ASSERT_THAT(IsNotNull(Variable));
		const bool bWas = Variable->GetBool();
		const uint32 Before = AniMantisCompiler::EnvironmentStamp();
		Variable->Set(!bWas, ECVF_SetByCode);
		const uint32 Toggled = AniMantisCompiler::EnvironmentStamp();
		Variable->Set(bWas, ECVF_SetByCode);
		ASSERT_THAT(IsTrue(Before != Toggled, TEXT("the compile environment changed with the switch")));
		ASSERT_THAT(AreEqual(0, AniMantisCompiler::GetCacheSize(), TEXT("the file cache was dropped")));
	}

	/** `or` chains and `in [...]` lists are bounded by MaxTerms like `and` over `or`. */
	TEST_METHOD(TermLimitCoversOrAndLists)
	{
		FAniMantisConditionEnv Env;
		Env.Inputs.Add({ FName(TEXT("Speed")), false });
		FString List, Chain;
		for (int32 Index = 0; Index <= AniMantisNodeLang::MaxTerms; ++Index)
		{
			List += FString::Printf(TEXT("%s%d"), Index ? TEXT(", ") : TEXT(""), Index);
			Chain += FString::Printf(TEXT("%sSpeed == %d"), Index ? TEXT(" or ") : TEXT(""), Index);
		}
		for (const FString& Source : { FString::Printf(TEXT("Speed in [%s]"), *List), Chain })
		{
			TArray<FAniMantisConditionTerm> Terms;
			FAniMantisConditionError Error;
			ASSERT_THAT(IsTrue(AniMantisNodeLang::CompileCondition(Source, Env, Terms, Error) == EAniMantisConditionResult::Error, *Source.Left(40)));
			ASSERT_THAT(IsTrue(Error.Message.Contains(TEXT("terms")), *Error.Message));
		}
		TArray<FAniMantisConditionTerm> Terms;
		FAniMantisConditionError Error;
		ASSERT_THAT(IsTrue(AniMantisNodeLang::CompileCondition(TEXT("Speed in [1, 2, 3]"), Env, Terms, Error) == EAniMantisConditionResult::Compiled, *Error.Message));
	}

	/** NodeLang API 2.3: an input NLX cannot name (kebab-case) compiles, with a warning that says so. */
	TEST_METHOD(UnwritableInputNamesWarn)
	{
		FAniMantisConditionEnv Env;
		Env.Inputs.Add({ FName(TEXT("is-falling")), true });
		Env.Inputs.Add({ FName(TEXT("Speed")), false });
		TArray<FAniMantisConditionTerm> Terms;
		FAniMantisConditionError Error;
		ASSERT_THAT(IsTrue(AniMantisNodeLang::CompileCondition(TEXT("Speed > 1"), Env, Terms, Error) == EAniMantisConditionResult::Compiled, *Error.Message));
		ASSERT_THAT(IsTrue(Error.Warnings.Num() > 0 && Error.Warnings[0].Contains(TEXT("is-falling")), Error.Warnings.Num() ? *Error.Warnings[0] : TEXT("no warning")));
	}

	/** A positional header argument is an error of its own, not an attribute without a name. */
	TEST_METHOD(HeaderTakesNamedArgumentsOnly)
	{
		FAniMantisDiagnosticList Out;
		ASSERT_THAT(IsFalse(Compile(TEXT("Content/AniMantis/t.anim.ng"), GraphWith(TEXT("Speed gt 3")).Replace(TEXT("animantis(version: 2)"), TEXT("animantis(2)")), Out).IsValid()));
		ASSERT_THAT(IsTrue(Out.Items.Num() > 0 && Out.Items[0].Message.Contains(TEXT("named arguments")), *Join(Out)));
	}

	/** An input declared `speed` (the spelling a cooked game may return for the FName) and the text `Speed > 1`. */
	TEST_METHOD(InputNamesIgnoreCase)
	{
		FAniMantisConditionEnv Env;
		Env.Inputs.Add({ FName(TEXT("speed")), false });
		Env.Inputs.Add({ FName(TEXT("Falling")), true });
		TArray<FAniMantisConditionTerm> Terms;
		FAniMantisConditionError Error;
		ASSERT_THAT(IsTrue(AniMantisNodeLang::CompileCondition(TEXT("Speed > 1 and not falling"), Env, Terms, Error) == EAniMantisConditionResult::Compiled, *Error.Message));
		ASSERT_THAT(AreEqual(2, Terms.Num()));
		ASSERT_THAT(IsTrue(Terms[0].Left.Kind == EAniMantisOperandKind::Input && Terms[0].Left.InputIndex == 0 && Terms[0].Compare == EAniMantisCompare::Greater
			&& Terms[0].Right.Kind == EAniMantisOperandKind::Literal && Terms[0].Right.Literal == 1.f));
		ASSERT_THAT(IsTrue(Terms[1].Left.Kind == EAniMantisOperandKind::Input && Terms[1].Left.InputIndex == 1 && Terms[1].bNot));
	}

	/** Condition error spans are characters of the `when` text, not UTF-8 bytes. */
	TEST_METHOD(ConditionErrorSpansAreCharacters)
	{
		FAniMantisConditionEnv Env;
		Env.Inputs.Add({ FName(TEXT("Speed")), false });
		const FString Source = FString(TEXT("'ждать' == 'x' or Sped > 3"));
		TArray<FAniMantisConditionTerm> Terms;
		FAniMantisConditionError Error;
		ASSERT_THAT(IsTrue(AniMantisNodeLang::CompileCondition(Source, Env, Terms, Error) == EAniMantisConditionResult::Error));
		ASSERT_THAT(IsTrue(Error.Message.Contains(TEXT("NLX0008")), *Error.Message));
		ASSERT_THAT(AreEqual(Source.Find(TEXT("Sped")), Error.Offset));
		ASSERT_THAT(AreEqual(4, Error.Length));
	}
};

#endif
