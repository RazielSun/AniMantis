// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "AniMantisNodeLang.h"

#include "HAL/IConsoleManager.h"
#include "NodeLangExprCompiler.h"
#include "NodeLangVersion.h"

// Case-insensitive names (input `speed`, condition `Speed > 1`) and CharOffset spans need NodeLang API 2.2; the
// shared header check (reader) 2.3. another MAJOR or an older MINOR does not compile.
NODELANG_REQUIRE_API(2, 4);

namespace AniMantisNodeLangConditionsPrivate
{
	/** Cached definitions hold conditions compiled under the old value; AniMantis compiles them again on next use. */
	void OnConditionsChanged(IConsoleVariable*)
	{
		AniMantisCompiler::ClearCache();
	}

	TAutoConsoleVariable<bool> CVarConditions(TEXT("AniMantis.NodeLang.Conditions"), true,
		TEXT("Compile AniMantis 'when' conditions with NLX (AniMantisNodeLang) in .ng graphs and graphs with conditions=\"nlx\". Off: the built-in parser handles every condition. Changing it clears the AniMantis compile cache."),
		FConsoleVariableDelegate::CreateStatic(&OnConditionsChanged));

	/** A disjunction of conjunctions: the shape FAniMantisConditionTerm arrays encode (bOrBefore starts a group). */
	using FGroups = TArray<TArray<FAniMantisConditionTerm>>;

	struct FLowering
	{
		const FNodeLangExprTree& Tree;
		/** Slot -> operand (an input, state_time or time_remaining). */
		TArray<FAniMantisOperand> Slots;
		bool bSourceHasTimeRemaining = false;
		FAniMantisConditionError Error;
		bool bFailed = false;

		bool Fail(const FNodeLangExprNode& Node, const FString& Message)
		{
			if (!bFailed)
			{
				bFailed = true;
				// FAniMantisConditionError is a character span of the `when` text; Offset/Length are UTF-8 bytes.
				Error.Offset = Node.CharOffset;
				Error.Length = Node.CharLength;
				Error.Message = Message;
			}
			return false;
		}

		const FNodeLangExprNode& Kid(const FNodeLangExprNode& Node, int32 Index) const { return Tree.Nodes[Node.Kids[Index]]; }

		/** Constant number arithmetic (list members, range bounds, `-3`). */
		bool Fold(const FNodeLangExprNode& Node, double& Out) const
		{
			double A = 0, B = 0;
			switch (Node.Kind)
			{
			case ENodeLangExprNodeKind::Number: Out = Node.Number; return true;
			case ENodeLangExprNodeKind::Boolean: Out = Node.bBool ? 1.0 : 0.0; return true;
			case ENodeLangExprNodeKind::Neg: if (!Fold(Kid(Node, 0), A)) return false; Out = -A; return true;
			case ENodeLangExprNodeKind::Add: if (!Fold(Kid(Node, 0), A) || !Fold(Kid(Node, 1), B)) return false; Out = A + B; return true;
			case ENodeLangExprNodeKind::Sub: if (!Fold(Kid(Node, 0), A) || !Fold(Kid(Node, 1), B)) return false; Out = A - B; return true;
			case ENodeLangExprNodeKind::Mul: if (!Fold(Kid(Node, 0), A) || !Fold(Kid(Node, 1), B)) return false; Out = A * B; return true;
			case ENodeLangExprNodeKind::Div: if (!Fold(Kid(Node, 0), A) || !Fold(Kid(Node, 1), B) || B == 0) return false; Out = A / B; return true;
			default: return false;
			}
		}

		bool Operand(const FNodeLangExprNode& Node, FAniMantisOperand& Out)
		{
			double Constant = 0;
			if (Fold(Node, Constant))
			{
				// The operand is a float: a constant past its range would turn into infinity without a word.
				if (!FMath::IsFinite(Constant) || FMath::Abs(Constant) > static_cast<double>(TNumericLimits<float>::Max()))
				{
					return Fail(Node, TEXT("the constant is out of a float's range"));
				}
				Out.Kind = EAniMantisOperandKind::Literal;
				Out.Literal = static_cast<float>(Constant);
				return true;
			}
			if (Node.Kind == ENodeLangExprNodeKind::Name && Slots.IsValidIndex(Node.Index))
			{
				Out = Slots[Node.Index];
				if (Out.Kind == EAniMantisOperandKind::TimeRemaining && !bSourceHasTimeRemaining)
				{
					return Fail(Node, TEXT("time_remaining needs a source state whose pose is a sequence or blendspace"));
				}
				return true;
			}
			return Fail(Node, TEXT("AniMantis conditions compare inputs, state_time, time_remaining and constants only (no arithmetic on inputs, no calls)"));
		}

		static FGroups Atom(const FAniMantisConditionTerm& Term) { FGroups G; G.AddDefaulted_GetRef().Add(Term); return G; }

		bool Concat(FGroups&& A, FGroups&& B, FGroups& Out) const
		{
			Out = MoveTemp(A);
			Out.Append(MoveTemp(B));
			return true;
		}

		bool Cross(const FNodeLangExprNode& Where, const FGroups& A, const FGroups& B, FGroups& Out)
		{
			Out.Reset();
			int32 Terms = 0;
			for (const TArray<FAniMantisConditionTerm>& X : A)
			{
				for (const TArray<FAniMantisConditionTerm>& Y : B)
				{
					TArray<FAniMantisConditionTerm>& G = Out.AddDefaulted_GetRef();
					G = X;
					G.Append(Y);
					Terms += G.Num();
					if (Terms > AniMantisNodeLang::MaxTerms)
					{
						return Fail(Where, FString::Printf(TEXT("condition expands to more than %d AniMantis terms; simplify it"), AniMantisNodeLang::MaxTerms));
					}
				}
			}
			return true;
		}

		/** `a and b` under negation is `not a or not b` (De Morgan); the same with or/and swapped. */
		bool Junction(const FNodeLangExprNode& Node, bool bAnd, bool bNegate, FGroups& Out)
		{
			FGroups L, R;
			if (!Lower(Kid(Node, 0), bNegate, L) || !Lower(Kid(Node, 1), bNegate, R)) return false;
			const bool bConjunction = bAnd != bNegate;
			return bConjunction ? Cross(Node, L, R, Out) : Concat(MoveTemp(L), MoveTemp(R), Out);
		}

		bool Compare(const FNodeLangExprNode& Node, EAniMantisCompare Compare, bool bNegate, FGroups& Out)
		{
			FAniMantisConditionTerm Term;
			Term.Compare = Compare;
			Term.bNot = bNegate;
			if (!Operand(Kid(Node, 0), Term.Left) || !Operand(Kid(Node, 1), Term.Right)) return false;
			Out = Atom(Term);
			return true;
		}

		/** The membership tests as plain comparisons: `x in [a, b]` = x == a or x == b; `x in a..b` = x >= a and x <= b. */
		bool Membership(const FNodeLangExprNode& Node, bool bNegate, FGroups& Out)
		{
			FAniMantisOperand Value;
			if (!Operand(Kid(Node, 0), Value)) return false;
			TArray<FAniMantisConditionTerm> Members;
			auto Member = [&](const FNodeLangExprNode& Bound, EAniMantisCompare Compare) -> bool
			{
				FAniMantisConditionTerm Term;
				Term.Left = Value;
				Term.Compare = Compare;
				Term.bNot = bNegate;
				if (!Operand(Bound, Term.Right)) return false;
				Members.Add(Term);
				return true;
			};
			bool bAll = false;  // the members combine with and (range) or with or (list); negation swaps
			if (Node.Kind == ENodeLangExprNodeKind::InRange)
			{
				if (!Member(Kid(Node, 1), EAniMantisCompare::GreaterEqual) || !Member(Kid(Node, 2), EAniMantisCompare::LessEqual)) return false;
				bAll = !bNegate;
			}
			else
			{
				const FNodeLangExprNode& List = Kid(Node, 1);
				for (const int32 Index : List.Kids)
				{
					if (!Member(Tree.Nodes[Index], EAniMantisCompare::Equal)) return false;
				}
				if (Members.IsEmpty())
				{
					// `x in []` is false; its negation is true.
					FAniMantisConditionTerm Constant;
					Constant.Left.Kind = EAniMantisOperandKind::Literal;
					Constant.Left.Literal = bNegate ? 1.f : 0.f;
					Out = Atom(Constant);
					return true;
				}
				bAll = bNegate;
			}
			Out.Reset();
			if (bAll)
			{
				Out.AddDefaulted_GetRef() = MoveTemp(Members);
			}
			else
			{
				for (const FAniMantisConditionTerm& Term : Members) Out.AddDefaulted_GetRef().Add(Term);
			}
			return true;
		}

		bool Lower(const FNodeLangExprNode& Node, bool bNegate, FGroups& Out)
		{
			if (bFailed) return false;
			switch (Node.Kind)
			{
			case ENodeLangExprNodeKind::Not: return Lower(Kid(Node, 0), !bNegate, Out);
			case ENodeLangExprNodeKind::And: return Junction(Node, true, bNegate, Out);
			case ENodeLangExprNodeKind::Or: return Junction(Node, false, bNegate, Out);
			case ENodeLangExprNodeKind::Gt: return Compare(Node, EAniMantisCompare::Greater, bNegate, Out);
			case ENodeLangExprNodeKind::Ge: return Compare(Node, EAniMantisCompare::GreaterEqual, bNegate, Out);
			case ENodeLangExprNodeKind::Lt: return Compare(Node, EAniMantisCompare::Less, bNegate, Out);
			case ENodeLangExprNodeKind::Le: return Compare(Node, EAniMantisCompare::LessEqual, bNegate, Out);
			case ENodeLangExprNodeKind::Eq: return Compare(Node, EAniMantisCompare::Equal, bNegate, Out);
			case ENodeLangExprNodeKind::Ne: return Compare(Node, EAniMantisCompare::NotEqual, bNegate, Out);
			case ENodeLangExprNodeKind::InList:
			case ENodeLangExprNodeKind::InRange: return Membership(Node, bNegate, Out);
			case ENodeLangExprNodeKind::Name:
			case ENodeLangExprNodeKind::Boolean:
			{
				FAniMantisConditionTerm Term;
				Term.bNot = bNegate;
				if (!Operand(Node, Term.Left)) return false;
				Out = Atom(Term);
				return true;
			}
			default:
				return Fail(Node, TEXT("not expressible as an AniMantis condition (calls, strings, enums and none are not supported)"));
			}
		}
	};

	struct FSyncValidName
	{
		FName Group;
		/** What NLX reads instead. */
		FName Name;
	};

	/** `sync_valid:<group>` has no NLX spelling (':'), so NLX reads each as the name `sync_valid_<group>`, with `_` for
	 *  every character a name cannot hold (`Feet-L`): same length, so every span still points into the author's text. As
	 *  in the built-in syntax a group ends at a space; also at an NLX symbol. */
	TArray<FSyncValidName> ReplaceSyncValid(FString& Text)
	{
		const FString Prefix = TEXT("sync_valid:");
		auto IsWord = [](TCHAR C) { return FChar::IsAlnum(C) || C == TEXT('_'); };
		auto EndsGroup = [](TCHAR C) { return FChar::IsWhitespace(C) || FCString::Strchr(TEXT("()[]<>=!&|,+*/%'\""), C) != nullptr; };
		TArray<FSyncValidName> Names;
		for (int32 At = Text.Find(Prefix, ESearchCase::CaseSensitive); At != INDEX_NONE; At = Text.Find(Prefix, ESearchCase::CaseSensitive, ESearchDir::FromStart, At + 1))
		{
			const int32 First = At + Prefix.Len();
			int32 End = First;
			while (End < Text.Len() && !EndsGroup(Text[End])) ++End;
			if (End == First || (At > 0 && IsWord(Text[At - 1]))) continue;
			const FName Group(*Text.Mid(First, End - First));
			Text[First - 1] = TEXT('_');
			for (int32 Index = First; Index < End; ++Index)
			{
				if (!IsWord(Text[Index])) Text[Index] = TEXT('_');
			}
			if (!Names.ContainsByPredicate([Group](const FSyncValidName& Item) { return Item.Group == Group; }))
			{
				Names.Add({Group, FName(*Text.Mid(At, End - At))});
			}
		}
		return Names;
	}

	/** Text with a symbol only NLX gives meaning to: the author wrote NLX, so an NLX error is the useful one. */
	bool LooksLikeNlx(FStringView Source)
	{
		for (const TCHAR C : Source)
		{
			if (FCString::Strchr(TEXT("<>=!()[]+*/%'"), C)) return true;
		}
		return Source.Contains(TEXT(".."));
	}
}

EAniMantisConditionResult AniMantisNodeLang::CompileCondition(FStringView Source, const FAniMantisConditionEnv& Env,
	TArray<FAniMantisConditionTerm>& OutTerms, FAniMantisConditionError& OutError)
{
	using namespace AniMantisNodeLangConditionsPrivate;
	FNodeLangEnvironment NlxEnv;
	NlxEnv.SetWordCompareAliases(true);  // the built-in syntax (gt ge lt le eq ne) reads the same in NLX
	// Inputs are FNames; a cooked game returns whichever spelling was registered first (`speed` for `Speed`), so
	// names match ignoring case, as the built-in parser's FName comparison does. On by default since API 2.2; explicit here.
	NlxEnv.SetCaseInsensitiveNames(true);
	// Slot order = AddName order. As in the built-in parser, state_time and time_remaining win over an input of that name.
	TArray<FAniMantisOperand> Slots;
	TSet<FName> Taken;
	auto Declare = [&](FName Name, ENodeLangExprType Type, EAniMantisOperandKind Kind, int32 InputIndex)
	{
		bool bDuplicate = false;
		Taken.Add(Name, &bDuplicate);
		if (bDuplicate) return;
		NlxEnv.AddName(Name, FNodeLangTypeDesc::Of(Type), false);
		FAniMantisOperand& Operand = Slots.AddDefaulted_GetRef();
		Operand.Kind = Kind;
		Operand.InputIndex = InputIndex;
	};
	Declare(TEXT("state_time"), ENodeLangExprType::Number, EAniMantisOperandKind::StateTime, INDEX_NONE);
	Declare(TEXT("time_remaining"), ENodeLangExprType::Number, EAniMantisOperandKind::TimeRemaining, INDEX_NONE);
	FString Text(Source);
	TSet<FName> SyncNames;
	for (const FSyncValidName& Item : ReplaceSyncValid(Text))
	{
		const FName Name = Item.Name;
		const FName Group = Item.Group;
		bool bSameName = false;
		SyncNames.Add(Name, &bSameName);
		if (bSameName)
		{
			OutError.Offset = 0;
			OutError.Length = Source.Len();
			OutError.Message = FString::Printf(TEXT("sync_valid:%s and another sync group of this condition read the same in NLX (%s); rename the group"), *Group.ToString(), *Name.ToString());
			return EAniMantisConditionResult::Error;
		}
		if (Env.Inputs.ContainsByPredicate([Name](const FAniMantisConditionInputDesc& Input) { return Input.Name == Name; }))
		{
			OutError.Offset = 0;
			OutError.Length = Source.Len();
			OutError.Message = FString::Printf(TEXT("the input '%s' and sync_valid:%s read the same in NLX; rename the input"), *Name.ToString(), *Group.ToString());
			return EAniMantisConditionResult::Error;
		}
		Declare(Name, ENodeLangExprType::Bool, EAniMantisOperandKind::SyncValid, INDEX_NONE);
		Slots.Last().Name = Group;
	}
	for (int32 Index = 0; Index < Env.Inputs.Num(); ++Index)
	{
		const FAniMantisConditionInputDesc& Input = Env.Inputs[Index];
		Declare(Input.Name, Input.bBool ? ENodeLangExprType::Bool : ENodeLangExprType::Number, EAniMantisOperandKind::Input, Index);
	}
	// NodeLang API 2.3: a name NLX text cannot write (kebab-case `is-falling`) is kept; the author hears about it.
	for (const FString& Warning : NlxEnv.GetWarnings())
	{
		OutError.Warnings.Add(TEXT("NLX: ") + Warning);
	}
	// A declaration the environment rejected (an invalid name, too many inputs) is an error of the graph, not of the text.
	if (NlxEnv.HasErrors())
	{
		OutError.Offset = 0;
		OutError.Length = Source.Len();
		OutError.Message = TEXT("condition environment: ") + FString(NlxEnv.GetErrors()[0]);
		return EAniMantisConditionResult::Error;
	}

	FNodeLangExprTree Tree;
	TArray<FNodeLangExprDiagnostic> Diags;
	if (!NodeLangParseExprTree(Text, NlxEnv, Tree, Diags))
	{
		if (!LooksLikeNlx(Source)) return EAniMantisConditionResult::NotHandled;
		const FNodeLangExprDiagnostic First = Diags.Num() ? Diags[0] : FNodeLangExprDiagnostic();
		OutError.Offset = First.CharOffset;
		OutError.Length = First.CharLength;
		OutError.Message = FString::Printf(TEXT("NLX%04d %s"), First.Code, *First.Message);
		return EAniMantisConditionResult::Error;
	}
	const FNodeLangExprNode& Root = Tree.Nodes[Tree.Root];
	if (Root.Type != ENodeLangExprType::Bool || Root.bOptional)
	{
		OutError.Offset = Root.CharOffset;
		OutError.Length = Root.CharLength;
		OutError.Message = TEXT("a condition must be a bool expression");
		return EAniMantisConditionResult::Error;
	}
	FLowering Lowering{ Tree, MoveTemp(Slots), Env.bSourceHasTimeRemaining };
	FGroups Groups;
	if (!Lowering.Lower(Root, false, Groups))
	{
		OutError = Lowering.Error;
		return EAniMantisConditionResult::Error;
	}
	// `or` chains and `x in [...]` lists add terms without crossing; the bound is on the whole lowered condition
	// (workers evaluate every term of it on every update, per character).
	int32 TermCount = 0;
	for (const TArray<FAniMantisConditionTerm>& Group : Groups)
	{
		TermCount += Group.Num();
	}
	if (TermCount > AniMantisNodeLang::MaxTerms)
	{
		OutError.Offset = Root.CharOffset;
		OutError.Length = Root.CharLength;
		OutError.Message = FString::Printf(TEXT("condition expands to %d AniMantis terms, more than %d; simplify it"), TermCount, AniMantisNodeLang::MaxTerms);
		return EAniMantisConditionResult::Error;
	}
	OutTerms.Reset();
	for (TArray<FAniMantisConditionTerm>& Group : Groups)
	{
		for (int32 Index = 0; Index < Group.Num(); ++Index)
		{
			Group[Index].bOrBefore = Index == 0 && OutTerms.Num() > 0;
			OutTerms.Add(Group[Index]);
		}
	}
	return EAniMantisConditionResult::Compiled;
}

EAniMantisConditionResult AniMantisNodeLang::FConditionCompiler::Compile(FStringView Source, const FAniMantisConditionEnv& Env,
	TArray<FAniMantisConditionTerm>& OutTerms, FAniMantisConditionError& OutError) const
{
	if (!AniMantisNodeLangConditionsPrivate::CVarConditions.GetValueOnAnyThread()) return EAniMantisConditionResult::NotHandled;
	return CompileCondition(Source, Env, OutTerms, OutError);
}
