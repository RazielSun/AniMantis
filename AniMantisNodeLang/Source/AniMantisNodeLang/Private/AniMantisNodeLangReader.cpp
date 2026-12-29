// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "AniMantisNodeLang.h"

#include "NodeLang.h"
#include "NodeLangVersion.h"

// The shared header check (FNodeLang::CheckHeader with a rule) is NodeLang API 2.3; grammar 0.5 values
// (Expr, Map, Path) are API 2.4.
NODELANG_REQUIRE_API(2, 4);

namespace AniMantisNodeLangReaderPrivate
{
	const TArray<FString>* PosePorts(const FString& Kind)
	{
		// Pose inputs per node kind, in positional order (AniMantis docs/xml_v1.md + xml_v2.md; Tools/am_convert.py POSE_PORTS).
		static const TMap<FString, TArray<FString>> Ports = {
			{ TEXT("slot"), { TEXT("source") } }, { TEXT("inertialize"), { TEXT("source") } }, { TEXT("control_rig"), { TEXT("source") } },
			{ TEXT("look_at"), { TEXT("source") } }, { TEXT("cache"), { TEXT("source") } }, { TEXT("stride_warp"), { TEXT("source") } },
			{ TEXT("orientation_warp"), { TEXT("source") } }, { TEXT("leg_ik"), { TEXT("source") } }, { TEXT("two_bone_ik"), { TEXT("source") } },
			{ TEXT("foot_placement"), { TEXT("source") } }, { TEXT("modify_bone"), { TEXT("source") } }, { TEXT("copy_bone"), { TEXT("source") } }, { TEXT("aim_weapon"), { TEXT("source") } }, { TEXT("steady_bone"), { TEXT("source") } }, { TEXT("hand_ik_retarget"), { TEXT("source") } },
			{ TEXT("rotate_root"), { TEXT("source") } }, { TEXT("rigid_body"), { TEXT("source") } }, { TEXT("mirror"), { TEXT("source") } },
			{ TEXT("layer"), { TEXT("source") } }, { TEXT("layered"), { TEXT("base"), TEXT("layer") } },
			{ TEXT("additive"), { TEXT("base"), TEXT("additive") } }, { TEXT("aim_offset"), { TEXT("base") } },
			{ TEXT("blend2"), { TEXT("a"), TEXT("b") } }, { TEXT("state"), { TEXT("pose") } },
		};
		return Ports.Find(Kind);
	}

	bool IsScalar(const FNodeLangValue& V)
	{
		return V.Kind == ENodeLangValueKind::Ident || V.Kind == ENodeLangValueKind::Number || V.Kind == ENodeLangValueKind::String
			|| V.Kind == ENodeLangValueKind::Bool;
	}

	/** Grammar 0.5 values as the attribute strings the AniMantis compiler reads (the XML attribute model):
	 *  an Expr is its source (an NLX condition), a Path gains its object name, a Map `{K: V, ...}` is `K=V K=V`
	 *  (the `vars:` format). Tuples and lists have no AniMantis attribute yet; OutError names the problem. */
	bool AttributeText(const FNodeLangValue& V, FString& Out, FString& OutError)
	{
		switch (V.Kind)
		{
		case ENodeLangValueKind::Path:
			Out = FNodeLang::ResolveObjectPath(V.Text);
			return true;
		case ENodeLangValueKind::Map:
			Out.Reset();
			for (int32 I = 0; I < V.Items.Num(); ++I)
			{
				if (!IsScalar(V.Items[I]) || V.Items[I].Text.Contains(TEXT(" ")))
				{
					OutError = FString::Printf(TEXT("map value of '%s' must be one word (name: value)"), *V.Keys[I]);
					return false;
				}
				Out += (I ? TEXT(" ") : TEXT("")) + V.Keys[I] + TEXT("=") + V.Items[I].Text;
			}
			return true;
		case ENodeLangValueKind::Tuple:
		case ENodeLangValueKind::List:
			OutError = TEXT("a tuple or list is not an AniMantis argument value");
			return false;
		default:
			Out = V.Text;
			return true;
		}
	}
}

bool AniMantisNodeLang::ReadTree(const FString& SourcePath, TConstArrayView<uint8> Utf8, const FAniMantisCompileLimits& Limits,
	FAniMantisSourceTree& Tree, FAniMantisDiagnosticList& Out)
{
	using namespace AniMantisNodeLangReaderPrivate;
	const int32 Before = Out.Items.Num();
	auto Diag = [&](EAniMantisDiagnosticCode Code, int32 Line, const FString& Message)
	{
		FAniMantisDiagnostic D;
		D.SourcePath = SourcePath;
		D.Line = Line;
		D.Severity = EAniMantisSeverity::Error;
		D.Code = Code;
		D.Message = Message;
		Out.Add(MoveTemp(D));
	};
	// Byte limit before parsing (the parser's own depth limit protects the stack; MaxDepth is checked on the tree).
	if (Utf8.Num() > Limits.MaxBytes)
	{
		Diag(EAniMantisDiagnosticCode::LimitBytes, 0, FString::Printf(TEXT("source exceeds %d bytes"), Limits.MaxBytes));
		return false;
	}
	FNodeLangDocument Doc;
	TArray<FNodeLangDiagnostic> Parse;
	FNodeLang::Parse(Utf8, SourcePath, Doc, Parse);
	// The header is optional for .ng graphs; when present it must name the animantis dialect (version 1). One check and
	// one wording for every NodeLang dialect (NodeLang API 2.3); its NL0001 becomes InvalidVersion below.
	int32 DialectVersion = 1;
	FNodeLang::CheckHeader(Doc, FNodeLangHeaderRule(TEXT("animantis"), /*bRequired*/ false), SourcePath, Parse, &DialectVersion);
	for (const FNodeLangDiagnostic& D : Parse)
	{
		if (D.Severity != ENodeLangSeverity::Error) continue;
		// FAniMantisDiagnostic has a line but no column and only XML-flavoured syntax codes: the message carries the
		// NodeLang code and the column (UTF-8 bytes, as the NodeLang tools print it), and the code is the closest AniMantis
		// one: the header (NL0001) is a version error, invalid UTF-8 its own code, other NodeLang syntax XmlMalformed.
		EAniMantisDiagnosticCode Code = EAniMantisDiagnosticCode::XmlMalformed;
		if (D.Code == 1) Code = EAniMantisDiagnosticCode::InvalidVersion;
		else if (D.Code == 3 && D.Message.Contains(TEXT("UTF-8"))) Code = EAniMantisDiagnosticCode::XmlInvalidUtf8;
		Diag(Code, D.Line, FString::Printf(TEXT("NodeLang NL%04d col %d: %s"), D.Code, D.ByteColumn, *D.Message));
	}
	if (Out.Items.Num() != Before) return false;
	if (Doc.Params.Num() || Doc.InputPins.Num() || Doc.OutputPins.Num() || Doc.Outputs.Num())
	{
		const int32 Line = Doc.Params.Num() ? Doc.Params[0].Line : Doc.InputPins.Num() ? Doc.InputPins[0].Line : Doc.OutputPins.Num() ? Doc.OutputPins[0].Line : Doc.Outputs[0].Line;
		Diag(EAniMantisDiagnosticCode::XmlForbiddenConstruct, Line, TEXT("param / input / output declarations are not AniMantis syntax (use inputs { } and graph(output: X) { })"));
		return false;
	}
	if (!Doc.Decls.Num() || Doc.Decls[0].Kind != ENodeLangDeclKind::Anonymous || Doc.Decls[0].Children.Num())
	{
		Diag(EAniMantisDiagnosticCode::XmlMalformed, Doc.Decls.Num() ? Doc.Decls[0].Line : 1, TEXT("the file must start with a header statement such as animantis(version: 2)"));
		return false;
	}

	auto Add = [&](const FString& Name, int32 Line, int32 Parent, int32 Depth) -> int32
	{
		if (Tree.Nodes.Num() >= Limits.MaxElements) { Diag(EAniMantisDiagnosticCode::LimitElements, Line, TEXT("too many elements")); return INDEX_NONE; }
		if (Depth >= Limits.MaxDepth) { Diag(EAniMantisDiagnosticCode::LimitDepth, Line, TEXT("nesting is too deep")); return INDEX_NONE; }
		FAniMantisSourceNode& N = Tree.Nodes.AddDefaulted_GetRef();
		N.Name = Name;
		N.Line = Line;
		N.Parent = Parent;
		const int32 Index = Tree.Nodes.Num() - 1;
		if (Parent != INDEX_NONE) Tree.Nodes[Parent].Children.Add(Index);
		return Index;
	};
	auto Set = [&](int32 Node, const FString& Key, const FString& Value, int32 Line)
	{
		TArray<TPair<FString, FString>>& A = Tree.Nodes[Node].Attributes;
		if (A.ContainsByPredicate([&](const TPair<FString, FString>& P) { return P.Key == Key; }))
		{
			Diag(EAniMantisDiagnosticCode::XmlDuplicateAttribute, Line, FString::Printf(TEXT("duplicate argument '%s'"), *Key));
			return;
		}
		if (A.Num() >= Limits.MaxAttributes) { Diag(EAniMantisDiagnosticCode::LimitAttributes, Line, TEXT("too many arguments")); return; }
		A.Add({ Key, Value });
	};
	TFunction<void(const FNodeLangDecl&, int32, int32)> Emit = [&](const FNodeLangDecl& S, int32 Parent, int32 Depth)
	{
		if (Out.Items.Num() != Before) return;  // first error wins: later ones would be noise
		int32 N = INDEX_NONE;
		if (S.Kind == ENodeLangDeclKind::Edge)
		{
			if ((N = Add(TEXT("transition"), S.Line, Parent, Depth)) == INDEX_NONE) return;
			Set(N, TEXT("from"), S.Name, S.Line);
			Set(N, TEXT("to"), S.To, S.Line);
		}
		else
		{
			if ((N = Add(S.Callee, S.Line, Parent, Depth)) == INDEX_NONE) return;
			if (S.Kind == ENodeLangDeclKind::Node) Set(N, TEXT("id"), S.Name, S.Line);
		}
		if (S.Pos) Diag(EAniMantisDiagnosticCode::XmlForbiddenConstruct, S.Line, TEXT("@pos is not supported (AniMantis graphs have no canvas)"));
		if (S.Body.bPresent) Diag(EAniMantisDiagnosticCode::XmlForbiddenConstruct, S.Body.BodyLine, TEXT("a \"\"\" body is not AniMantis syntax"));
		const TArray<FString>* Ports = PosePorts(Tree.Nodes[N].Name);
		int32 Positional = 0;
		for (const FNodeLangArg& A : S.Args)
		{
			FString Text, Error;
			if (!AttributeText(A.Value, Text, Error))
			{
				Diag(EAniMantisDiagnosticCode::XmlForbiddenConstruct, A.Line, FString::Printf(TEXT("'%s': %s"), *A.Name, *Error));
				continue;
			}
			if (A.IsNamed()) { Set(N, A.Name, Text, A.Line); continue; }
			if (!Ports || !Ports->IsValidIndex(Positional))
			{
				Diag(EAniMantisDiagnosticCode::XmlForbiddenConstruct, A.Line, FString::Printf(TEXT("'%s' takes no positional input here; use name: value"), *Tree.Nodes[N].Name));
				continue;
			}
			Set(N, (*Ports)[Positional++], Text, A.Line);
		}
		for (const FNodeLangDecl& C : S.Children) Emit(C, N, Depth + 1);
	};

	const FNodeLangDecl& Header = Doc.Decls[0];
	const int32 Root = Add(Header.Callee, Header.Line, INDEX_NONE, 0);
	if (Root == INDEX_NONE) return false;
	for (const FNodeLangArg& A : Header.Args)
	{
		// `animantis(2)` is not `version: 2`; an unnamed attribute would surface as a puzzling AniMantis error.
		if (!A.IsNamed())
		{
			Diag(EAniMantisDiagnosticCode::XmlForbiddenConstruct, A.Line,
				FString::Printf(TEXT("'%s' header takes named arguments only (e.g. %s(version: 2))"), *Header.Callee, *Header.Callee));
			continue;
		}
		FString Text, Error;
		if (!AttributeText(A.Value, Text, Error))
		{
			Diag(EAniMantisDiagnosticCode::XmlForbiddenConstruct, A.Line, FString::Printf(TEXT("'%s': %s"), *A.Name, *Error));
			continue;
		}
		Set(Root, A.Name, Text, A.Line);
	}
	for (int32 i = 1; i < Doc.Decls.Num(); ++i) Emit(Doc.Decls[i], Root, 1);
	return Out.Items.Num() == Before;
}
