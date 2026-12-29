// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Compiler/AniMantisCompiler.h"

#include "AniMantisLog.h"

#include "Compiler/AniMantisConditionCompiler.h"
#include "Compiler/AniMantisNodeKinds.h"
#include "Compiler/AniMantisSourcePath.h"
#include "Compiler/AniMantisSourceReader.h"
#include <atomic>

#include "Algo/Find.h"
#include "Algo/StableSort.h"
#include "AlphaBlend.h"
#include "Containers/StringConv.h"
#include "Misc/SecureHash.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Features/IModularFeatures.h"
#include "Runtime/Launch/Resources/Version.h"
#include "Xml/AniMantisXmlReader.h"


namespace
{
	thread_local FAniMantisAttributeRecorder* GAttributeRecorder = nullptr;
}

FAniMantisAttributeRecorder::FAniMantisAttributeRecorder() : Previous(GAttributeRecorder) { GAttributeRecorder = this; }
FAniMantisAttributeRecorder::~FAniMantisAttributeRecorder() { GAttributeRecorder = Previous; }

namespace AniMantisConditionPrivate
{
	/** Thread-local: only automation tests change these, through an RAII scope, and only for their own thread. */
	thread_local EAniMantisConditionMode GMode = EAniMantisConditionMode::Auto;
	thread_local const TArray<const IAniMantisConditionCompiler*>* GList = nullptr;

	EAniMantisConditionMode GetMode() { return GMode; }

	void GatherCompilers(TArray<const IAniMantisConditionCompiler*>& Out)
	{
		if (GList)
		{
			Out = *GList;
			return;
		}
		// The same lock as the source readers (another thread may register a feature meanwhile).
		IModularFeatures::FScopedLockModularFeatureList Lock;
		for (IAniMantisConditionCompiler* Compiler : IModularFeatures::Get().GetModularFeatureImplementations<IAniMantisConditionCompiler>(IAniMantisConditionCompiler::GetModularFeatureName()))
		{
			if (Compiler->GetApiVersion() == IAniMantisConditionCompiler::ApiVersion)
			{
				Out.Add(Compiler);
			}
			else
			{
				UE_LOG(LogAniMantis, Warning, TEXT("AniMantis: a condition compiler with interface version %d is ignored (AniMantis has %d)"), Compiler->GetApiVersion(), IAniMantisConditionCompiler::ApiVersion);
			}
		}
	}

	/** "builtin": the built-in parser only, whatever is registered. */
	FName BuiltInDialect() { static const FName Name(TEXT("builtin")); return Name; }

	/** The compilers that take a graph (by its dialect, else by source path), highest priority first. */
	void SelectCompilers(const FString& SourcePath, const FName Dialect, TArray<const IAniMantisConditionCompiler*>& Out)
	{
		Out.Reset();
		if (Dialect == BuiltInDialect())
		{
			return;
		}
		TArray<const IAniMantisConditionCompiler*> All;
		GatherCompilers(All);
		for (const IAniMantisConditionCompiler* Compiler : All)
		{
			if (Dialect.IsNone() ? Compiler->AppliesByDefault(SourcePath) : Compiler->GetDialect() == Dialect)
			{
				Out.Add(Compiler);
			}
		}
		Algo::StableSortBy(Out, [](const IAniMantisConditionCompiler* Compiler) { return -Compiler->GetPriority(); });
	}
}

#if WITH_DEV_AUTOMATION_TESTS
FAniMantisScopedConditionModeForTest::FAniMantisScopedConditionModeForTest(const EAniMantisConditionMode Mode)
	: SavedMode(AniMantisConditionPrivate::GMode), SavedList(AniMantisConditionPrivate::GList)
{
	AniMantisConditionPrivate::GMode = Mode;
}

FAniMantisScopedConditionModeForTest::FAniMantisScopedConditionModeForTest(TConstArrayView<const IAniMantisConditionCompiler*> Compilers)
	: SavedMode(AniMantisConditionPrivate::GMode), SavedList(AniMantisConditionPrivate::GList), List(Compilers)
{
	AniMantisConditionPrivate::GMode = EAniMantisConditionMode::Auto;
	AniMantisConditionPrivate::GList = &List;
}

FAniMantisScopedConditionModeForTest::~FAniMantisScopedConditionModeForTest()
{
	AniMantisConditionPrivate::GMode = SavedMode;
	AniMantisConditionPrivate::GList = SavedList;
}
#endif

namespace AniMantisCompilerPrivate
{
	struct FRawBinding
	{
		bool bPresent = false;
		FString Text;
	};

	struct FRawState
	{
		FString Id;
		FString Pose;
		int32 Line = 0;
	};

	struct FRawTransition
	{
		FName Profile;
		FString From;
		FString To;
		FString When;
		float Blend = 0.2f;
		uint8 Curve = 0;
		bool bInertialize = false;
		int32 Line = 0;
	};

	struct FRawVariable
	{
		FName Name;
		FRawBinding Value;
	};

	/** Raw ids and bindings of one node, resolved to indices once every section has been read. */
	struct FNodeScratch
	{
		FString Asset;
		FString A;
		FString B;
		FRawBinding PlayRate;
		FRawBinding X;
		FRawBinding Y;
		FRawBinding Alpha;
		float LookAtBlend = 0.f;
		FString Entry;
		TArray<FRawState> States;
		TArray<FRawTransition> Transitions;
		/** state_machine: conduits (decision points without a pose), by id and line. */
		TArray<FRawState> Conduits;
		TArray<FRawVariable> Variables;
		TArray<FString> Databases;
		/** two_bone_ik effector and joint target, look_at target: a <vector> id or "x y z". */
		FRawBinding Effector;
		FRawBinding JointTarget;
		/** aim_weapon: axis, up, pivot, kick, chain share, roll. */
		FRawBinding AimAxis;
		FRawBinding AimUp;
		FRawBinding AimPivot;
		FRawBinding AimKickLocation;
		FRawBinding AimKickRotation;
		FRawBinding AimChainShare;
		FRawBinding AimRoll;
		/** steady_bone: amount, side amount, height, height alpha. */
		FRawBinding SteadyAmount;
		FRawBinding SteadySide;
		FRawBinding SteadyHeight;
		FRawBinding SteadyHeightAlpha;
		/** motion_matching search: true, false, or an input. */
		FRawBinding Search;
		/** motion_matching database_mask inputs, interrupt, blend as an input. */
		TArray<FRawBinding> Mask;
		FRawBinding Interrupt;
		FRawBinding Blend;
		/** clip_player: speed to match; start time. */
		FRawBinding Speed;
		FRawBinding StartAt;
		/** foot_placement stops; motion_matching / blend_stack clip graph inputs. */
		FRawBinding FootStops;
		FRawBinding ClipWarpDirection;
		FRawBinding ClipSteer;
		FRawBinding ClipSteerOn;
		FRawBinding ClipTurnOn;
		FRawBinding ClipSpeed;
		/** orientation_warp interp as an input. */
		FRawBinding WarpInterp;
	};

	/** FString's == is case-insensitive; the grammar is exact-case. */
	bool Is(const FString& Text, const TCHAR* Literal)
	{
		return Text.Equals(Literal, ESearchCase::CaseSensitive);
	}

	bool IsAnyOf(const FString& Text, std::initializer_list<const TCHAR*> Names)
	{
		for (const TCHAR* Name : Names)
		{
			if (Is(Text, Name))
			{
				return true;
			}
		}
		return false;
	}

	/** The whole string must be a finite decimal float: [+-]digits[.digits][e[+-]digits], no spaces, hex, nan or inf. */
	bool ParseFloatStrict(const FString& Text, float& OutValue)
	{
		const int32 Len = Text.Len();
		int32 At = 0;
		if (At < Len && (Text[At] == TEXT('+') || Text[At] == TEXT('-')))
		{
			++At;
		}
		int32 Digits = 0;
		while (At < Len && FChar::IsDigit(Text[At]))
		{
			++At;
			++Digits;
		}
		if (At < Len && Text[At] == TEXT('.'))
		{
			++At;
			while (At < Len && FChar::IsDigit(Text[At]))
			{
				++At;
				++Digits;
			}
		}
		if (Digits == 0)
		{
			return false;
		}
		if (At < Len && (Text[At] == TEXT('e') || Text[At] == TEXT('E')))
		{
			++At;
			if (At < Len && (Text[At] == TEXT('+') || Text[At] == TEXT('-')))
			{
				++At;
			}
			int32 ExponentDigits = 0;
			while (At < Len && FChar::IsDigit(Text[At]))
			{
				++At;
				++ExponentDigits;
			}
			if (ExponentDigits == 0)
			{
				return false;
			}
		}
		if (At != Len)
		{
			return false;
		}
		const float Value = static_cast<float>(FCString::Atod(*Text));
		if (!FMath::IsFinite(Value))
		{
			return false;
		}
		OutValue = Value;
		return true;
	}

	/** Upper bounds of the counts that size per-instance work (contract: docs/xml_v2.md). */
	namespace AniMantisLimits
	{
		constexpr int32 MaxBlendStackBlends = 16;
		constexpr int32 MaxTrajectorySamples = 64;
	}

	/** Non-negative decimal integer, at most 6 digits. */
	bool ParseCountStrict(const FString& Text, int32& OutValue)
	{
		if (Text.IsEmpty() || Text.Len() > 6)
		{
			return false;
		}
		for (const TCHAR C : Text)
		{
			if (!FChar::IsDigit(C))
			{
				return false;
			}
		}
		OutValue = FCString::Atoi(*Text);
		return true;
	}

	/** True when the text was meant as a number (so a failed parse is InvalidNumber, not an unknown id). */
	bool LooksNumeric(const FString& Text)
	{
		if (Text.IsEmpty())
		{
			return false;
		}
		const TCHAR First = Text[0];
		if (FChar::IsDigit(First) || First == TEXT('+') || First == TEXT('-') || First == TEXT('.'))
		{
			return true;
		}
		return Text.StartsWith(TEXT("nan"), ESearchCase::IgnoreCase) || Text.StartsWith(TEXT("inf"), ESearchCase::IgnoreCase);
	}

	bool HasWhitespaceOrComma(const FString& Text)
	{
		for (const TCHAR C : Text)
		{
			if (FChar::IsWhitespace(C) || C == TEXT(','))
			{
				return true;
			}
		}
		return false;
	}

	/** [A-Za-z_][A-Za-z0-9_]*: a C++ member, control rig variable or bone-like name. */
	bool IsIdentifier(const FString& Text)
	{
		if (Text.IsEmpty() || !(FChar::IsAlpha(Text[0]) || Text[0] == TEXT('_')))
		{
			return false;
		}
		for (const TCHAR C : Text)
		{
			if (!(FChar::IsAlnum(C) || C == TEXT('_')))
			{
				return false;
			}
		}
		return true;
	}

	EAniMantisNodeKind KindOf(const FString& Name)
	{
		// The element names live in AniMantisNodeKinds.
		if (const FAniMantisNodeKindInfo* Row = AniMantisNodeKinds::FindElement(Name))
		{
			return Row->Kind;
		}
		return EAniMantisNodeKind::Sequence;
	}

	const TCHAR* ElementOf(EAniMantisResourceKind Kind)
	{
		switch (Kind)
		{
		case EAniMantisResourceKind::BlendSpace: return TEXT("blendspace");
		case EAniMantisResourceKind::ControlRig: return TEXT("control_rig");
		case EAniMantisResourceKind::PoseDatabase: return TEXT("pose_database");
		case EAniMantisResourceKind::PhysicsAsset: return TEXT("physics_asset");
		case EAniMantisResourceKind::MirrorTable: return TEXT("mirror_table");
		case EAniMantisResourceKind::Graph: return TEXT("layer_graph");
		case EAniMantisResourceKind::Retargeter: return TEXT("retargeter");
		default: return TEXT("sequence");
		}
	}

	class FBuilder
	{
	public:
		FBuilder(const FString& InPath, const FAniMantisCompileLimits& InLimits, FAniMantisDiagnosticList& InOut,
			const FAniMantisXmlDocument& InDoc)
			: Path(InPath), Limits(InLimits), Out(InOut), Doc(InDoc), Def(MakeShared<FAniMantisDefinition, ESPMode::ThreadSafe>())
		{
		}

		TSharedRef<FAniMantisDefinition, ESPMode::ThreadSafe> Run();
		int32 ErrorCount() const { return Errors; }

	private:
		const FString& Path;
		const FAniMantisCompileLimits& Limits;
		FAniMantisDiagnosticList& Out;
		const FAniMantisXmlDocument& Doc;
		TSharedRef<FAniMantisDefinition, ESPMode::ThreadSafe> Def;
		TArray<FNodeScratch> Scratch;
		int32 Errors = 0;
		int32 Version = 1;
		/** <animantis conditions="...">, lowercase; None without it. */
		FName ConditionDialect;
		/** Condition compiler warnings already listed (each once per graph). */
		TSet<FString> ConditionWarnings;
		bool bStop = false;
		bool bSawInputs = false;
		bool bSawResources = false;
		bool bSawGraph = false;
		FString OutputText;
		int32 OutputLine = 0;

		bool IsV2() const { return Version >= 2; }
		bool IsKnownElement(const FString& Name) const
		{
			return AniMantisNodeKinds::IsSourceElement(Name, Version);
		}
		bool IsNodeElement(const FString& Name) const
		{
			// The node elements and the version that introduced each are rows of AniMantisNodeKinds.
			const FAniMantisNodeKindInfo* Row = AniMantisNodeKinds::FindElement(Name);
			return Row && Row->FormatVersion <= Version;
		}

		void Report(EAniMantisDiagnosticCode Code, int32 Line, const FString& Message, FName NodeId = NAME_None);
		/** A warning: listed with the diagnostics, the definition still compiles. */
		void Warn(EAniMantisDiagnosticCode Code, int32 Line, const FString& Message, FName NodeId = NAME_None);
		void ReportChildren(const FAniMantisXmlElement& Element);
		void ReportBadChild(const FAniMantisXmlElement& Child);
		void CheckAttributes(const FAniMantisXmlElement& Element, TConstArrayView<const TCHAR*> Allowed);
		const FString* Require(const FAniMantisXmlElement& Element, const TCHAR* Name, FName NodeId = NAME_None);
		bool ReadId(const FAniMantisXmlElement& Element, FName& OutId, TFunctionRef<bool(FName)> Exists, bool bIsNode);
		bool ReadBool(const FAniMantisXmlElement& Element, const TCHAR* Name, bool bDefault, bool& OutValue, FName NodeId);
		bool ReadRange(const FAniMantisXmlElement& Element, const TCHAR* Name, const FString& Text, FVector2f& OutRange);
		bool ReadFloatLiteral(const FAniMantisXmlElement& Element, const TCHAR* Name, float Min, float& OutValue, FName NodeId);
		void ReadClipGraph(const FAniMantisXmlElement& Element, FAniMantisNodeDesc& Node, FNodeScratch& Raw);
		void ReadSyncRole(const FAniMantisXmlElement& Element, FAniMantisNodeDesc& Node);
		bool ReadCount(const FAniMantisXmlElement& Element, const TCHAR* Name, int32& OutValue, FName NodeId, int32 Max = MAX_int32);
		/** "a..b" (a <= b, both within [Min, Max]) or one number x: x..x with bSingleIsPoint, else 0..x. */
		bool ReadInterval(const FAniMantisXmlElement& Element, const TCHAR* Name, bool bSingleIsPoint, float Min, float Max, FVector2f& OutRange, FName NodeId);
		/** A number in [0, 1]. */
		bool ReadUnitFloat(const FAniMantisXmlElement& Element, const TCHAR* Name, float& OutValue, FName NodeId);
		/** true / false literals or an input (bool or float, > 0.5 is true). */
		bool ResolveBoolBinding(const FRawBinding& Raw, int32 Line, FName NodeId, FAniMantisFloatBinding& Binding);

		void CompileRoot();
		void CompileInputs(const FAniMantisXmlElement& Element);
		void CompileInput(const FAniMantisXmlElement& Element, bool bBool);
		void CompileVectorInput(const FAniMantisXmlElement& Element);
		bool ReadSpace(const FAniMantisXmlElement& Element, const TCHAR* Name, EAniMantisSpace& OutSpace, FName NodeId);
		bool ResolveVector(const FRawBinding& Raw, int32 Line, FName NodeId, FAniMantisVectorBinding& Binding);
		void CompileResources(const FAniMantisXmlElement& Element);
		void CompileResource(const FAniMantisXmlElement& Element);
		void CompileGraph(const FAniMantisXmlElement& Element);
		void CompileNode(const FAniMantisXmlElement& Element);
		void CompileMachineChildren(const FAniMantisXmlElement& Element, FNodeScratch& Raw, FName NodeId);
		void Resolve();
		void ResolveClipGraph(const FNodeScratch& Raw, FAniMantisNodeDesc& Node);
		void ResolveMachine(int32 NodeIndex);
		bool ResolveBinding(const FRawBinding& Raw, int32 Line, FName NodeId, FAniMantisFloatBinding& Binding);
		int32 ResolveLink(const FString& Text, int32 Line, FName NodeId);
		bool ParseOperand(const FString& Token, int32 Line, FName NodeId, FAniMantisOperand& OutOperand);
		bool ParseCondition(const FRawTransition& Raw, FName NodeId, FAniMantisTransitionDesc& OutTransition, const FAniMantisMachineDesc& Machine);
		bool ParseExternalCondition(const FRawTransition& Raw, FName NodeId, FAniMantisTransitionDesc& OutTransition, const FAniMantisMachineDesc& Machine, bool& bOutFinal);
		void ValidateTopology();

		int32 FindResource(const FString& Text) const;
		int32 FindNodeByText(const FString& Text) const;
		int32 FindInputByText(const FString& Text) const;
		bool IsNameable(const FString& Text) const { return !Text.IsEmpty() && Text.Len() <= Limits.MaxIdLength; }
	};

	void FBuilder::Report(EAniMantisDiagnosticCode Code, int32 Line, const FString& Message, FName NodeId)
	{
		++Errors;
		FAniMantisDiagnostic Diagnostic;
		Diagnostic.SourcePath = Path;
		Diagnostic.Line = Line;
		Diagnostic.NodeId = NodeId;
		Diagnostic.Severity = EAniMantisSeverity::Error;
		Diagnostic.Code = Code;
		Diagnostic.Message = Message;
		Out.Add(MoveTemp(Diagnostic));
	}

	void FBuilder::Warn(EAniMantisDiagnosticCode Code, int32 Line, const FString& Message, FName NodeId)
	{
		FAniMantisDiagnostic Diagnostic;
		Diagnostic.SourcePath = Path;
		Diagnostic.Line = Line;
		Diagnostic.NodeId = NodeId;
		Diagnostic.Severity = EAniMantisSeverity::Warning;
		Diagnostic.Code = Code;
		Diagnostic.Message = Message;
		Out.Add(MoveTemp(Diagnostic));
	}

	void FBuilder::ReportBadChild(const FAniMantisXmlElement& Child)
	{
		if (IsKnownElement(Child.Name))
		{
			Report(EAniMantisDiagnosticCode::MisplacedElement, Child.Line, FString::Printf(TEXT("<%s> is not allowed here"), *Child.Name));
		}
		else
		{
			Report(EAniMantisDiagnosticCode::UnknownElement, Child.Line, FString::Printf(TEXT("unknown element <%s>"), *Child.Name));
		}
	}

	void FBuilder::ReportChildren(const FAniMantisXmlElement& Element)
	{
		for (const int32 ChildIndex : Element.Children)
		{
			ReportBadChild(Doc.Elements[ChildIndex]);
		}
	}

	void FBuilder::CheckAttributes(const FAniMantisXmlElement& Element, TConstArrayView<const TCHAR*> Allowed)
	{
		if (GAttributeRecorder)
		{
			TSet<FString>& Names = GAttributeRecorder->Accepted.FindOrAdd(Element.Name);
			for (const TCHAR* Name : Allowed) Names.Add(Name);
		}
		for (const FAniMantisXmlAttribute& Attribute : Element.Attributes)
		{
			bool bFound = false;
			for (const TCHAR* Name : Allowed)
			{
				if (Is(Attribute.Name, Name))
				{
					bFound = true;
					break;
				}
			}
			if (!bFound)
			{
				Report(EAniMantisDiagnosticCode::UnknownAttribute, Element.Line,
					FString::Printf(TEXT("unknown attribute '%s' on <%s>"), *Attribute.Name, *Element.Name));
			}
		}
	}

	const FString* FBuilder::Require(const FAniMantisXmlElement& Element, const TCHAR* Name, FName NodeId)
	{
		const FString* Value = Element.FindAttribute(Name);
		if (!Value)
		{
			Report(EAniMantisDiagnosticCode::MissingAttribute, Element.Line,
				FString::Printf(TEXT("<%s> needs attribute '%s'"), *Element.Name, Name), NodeId);
		}
		return Value;
	}

	bool FBuilder::ReadId(const FAniMantisXmlElement& Element, FName& OutId, TFunctionRef<bool(FName)> Exists, bool bIsNode)
	{
		const FString* Text = Require(Element, TEXT("id"));
		if (!Text)
		{
			return false;
		}
		if (Text->IsEmpty())
		{
			Report(EAniMantisDiagnosticCode::EmptyId, Element.Line, TEXT("id is empty"));
			return false;
		}
		if (Text->Len() > Limits.MaxIdLength)
		{
			Report(EAniMantisDiagnosticCode::LimitIdLength, Element.Line,
				FString::Printf(TEXT("id is longer than %d characters"), Limits.MaxIdLength));
			return false;
		}
		// FName comparison is case-insensitive, so ids that differ only in case collide.
		const FName Id(**Text);
		if (Exists(Id))
		{
			Report(EAniMantisDiagnosticCode::DuplicateId, Element.Line, FString::Printf(TEXT("duplicate id '%s'"), **Text),
				bIsNode ? Id : FName(NAME_None));
			return false;
		}
		OutId = Id;
		return true;
	}

	bool FBuilder::ReadBool(const FAniMantisXmlElement& Element, const TCHAR* Name, bool bDefault, bool& OutValue, FName NodeId)
	{
		const FString* Text = Element.FindAttribute(Name);
		if (!Text)
		{
			OutValue = bDefault;
			return true;
		}
		if (Is(*Text, TEXT("true")) || Is(*Text, TEXT("false")))
		{
			OutValue = (Is(*Text, TEXT("true")));
			return true;
		}
		Report(EAniMantisDiagnosticCode::InvalidBool, Element.Line,
			FString::Printf(TEXT("'%s' must be exactly true or false"), Name), NodeId);
		return false;
	}

	bool FBuilder::ReadRange(const FAniMantisXmlElement& Element, const TCHAR* Name, const FString& Text, FVector2f& OutRange)
	{
		TArray<FString> Tokens;
		Text.ParseIntoArrayWS(Tokens);
		if (Tokens.Num() != 2)
		{
			Report(EAniMantisDiagnosticCode::InvalidRemap, Element.Line, FString::Printf(TEXT("'%s' needs two numbers"), Name));
			return false;
		}
		float A = 0.f;
		float B = 0.f;
		if (!ParseFloatStrict(Tokens[0], A) || !ParseFloatStrict(Tokens[1], B))
		{
			Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line, FString::Printf(TEXT("'%s' holds a non-finite or malformed number"), Name));
			return false;
		}
		OutRange = FVector2f(A, B);
		return true;
	}

	bool HasRemainingTimeOf(const FAniMantisDefinition& Def, int32 Pose);

	bool FBuilder::ReadFloatLiteral(const FAniMantisXmlElement& Element, const TCHAR* Name, const float Min, float& OutValue, FName NodeId)
	{
		const FString* Text = Element.FindAttribute(Name);
		if (!Text)
		{
			return true;
		}
		float Value = 0.f;
		if (!ParseFloatStrict(*Text, Value) || Value < Min)
		{
			Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line,
				FString::Printf(TEXT("'%s' must be a finite number not below %g"), Name, Min), NodeId);
			return false;
		}
		OutValue = Value;
		return true;
	}

	void FBuilder::ReadClipGraph(const FAniMantisXmlElement& Element, FAniMantisNodeDesc& Node, FNodeScratch& Raw)
	{
		// The clip graph: see FAniMantisNodeDesc::ClipWarpCurve.
		auto Names = [&Element](const TCHAR* Name, TArray<FName>& Out)
		{
			if (const FString* Text = Element.FindAttribute(Name))
			{
				TArray<FString> Parts;
				Text->ParseIntoArrayWS(Parts);
				for (const FString& Part : Parts)
				{
					Out.Add(FName(*Part));
				}
			}
		};
		auto Bind = [&Element](const TCHAR* Name, FRawBinding& Binding)
		{
			if (const FString* Text = Element.FindAttribute(Name))
			{
				Binding.bPresent = true;
				Binding.Text = *Text;
			}
		};
		if (const FString* Curve = Element.FindAttribute(TEXT("clip_warp")))
		{
			Node.ClipWarpCurve = FName(**Curve);
		}
		Bind(TEXT("clip_warp_direction"), Raw.ClipWarpDirection);
		Names(TEXT("clip_warp_spine"), Node.ClipWarpSpine);
		if (const FString* FootRoot = Element.FindAttribute(TEXT("clip_warp_foot_root")))
		{
			Node.ClipWarpFootRoot = FName(**FootRoot);
		}
		Names(TEXT("clip_warp_feet"), Node.ClipWarpFeet);
		ReadFloatLiteral(Element, TEXT("clip_warp_interp"), 0.f, Node.ClipWarpInterp, Node.Id);
		ReadFloatLiteral(Element, TEXT("clip_warp_threshold"), 0.f, Node.ClipWarpThreshold, Node.Id);
		Bind(TEXT("clip_steer"), Raw.ClipSteer);
		Bind(TEXT("clip_steer_on"), Raw.ClipSteerOn);
		Node.bClipSteer = Raw.ClipSteer.bPresent;
		ReadFloatLiteral(Element, TEXT("clip_steer_time"), 0.001f, Node.ClipSteerTime, Node.Id);
		ReadFloatLiteral(Element, TEXT("clip_steer_lookahead"), 0.f, Node.ClipSteerLookAhead, Node.Id);
		ReadFloatLiteral(Element, TEXT("clip_steer_min_speed"), -1.f, Node.ClipSteerMinSpeed, Node.Id);
		ReadFloatLiteral(Element, TEXT("clip_steer_blend"), 0.f, Node.ClipSteerBlend, Node.Id);
		Bind(TEXT("clip_turn_on"), Raw.ClipTurnOn);
		if (const FString* Curve = Element.FindAttribute(TEXT("clip_turn_curve")))
		{
			Node.ClipTurnCurve = FName(**Curve);
		}
		Node.bClipTurn = Raw.ClipTurnOn.bPresent || !Node.ClipTurnCurve.IsNone();
		ReadFloatLiteral(Element, TEXT("clip_turn_lookahead"), 0.f, Node.ClipTurnLookAhead, Node.Id);
		Bind(TEXT("clip_speed"), Raw.ClipSpeed);
		Node.bClipRate = Raw.ClipSpeed.bPresent;
		const FString* SpeedCurve = Element.FindAttribute(TEXT("clip_speed_curve"));
		Node.ClipSpeedCurve = FName(SpeedCurve ? **SpeedCurve : TEXT("MoveData_Speed"));
		const FString* SpeedAlpha = Element.FindAttribute(TEXT("clip_speed_alpha"));
		Node.ClipSpeedAlphaCurve = FName(SpeedAlpha ? **SpeedAlpha : TEXT("Enable_Warping"));
		if ((Raw.ClipWarpDirection.bPresent || Element.FindAttribute(TEXT("clip_warp_spine")) || Element.FindAttribute(TEXT("clip_warp_foot_root"))
			|| Element.FindAttribute(TEXT("clip_warp_feet"))) && Node.ClipWarpCurve.IsNone())
		{
			Report(EAniMantisDiagnosticCode::MissingAttribute, Element.Line, TEXT("clip_warp_* attributes need clip_warp (the alpha curve)"), Node.Id);
		}
		if (Raw.ClipSteerOn.bPresent && !Node.bClipSteer)
		{
			Report(EAniMantisDiagnosticCode::MissingAttribute, Element.Line, TEXT("clip_steer_on needs clip_steer (the target yaw)"), Node.Id);
		}
		if (Node.bClipTurn && !Node.bClipSteer)
		{
			Report(EAniMantisDiagnosticCode::MissingAttribute, Element.Line, TEXT("clip_turn_* needs clip_steer (the target yaw)"), Node.Id);
		}
		if (!Node.ClipWarpCurve.IsNone() && Node.ClipWarpSpine.IsEmpty())
		{
			for (const TCHAR* Bone : {TEXT("spine_01"), TEXT("spine_02"), TEXT("spine_03"), TEXT("spine_04"), TEXT("spine_05")})
			{
				Node.ClipWarpSpine.Add(FName(Bone));
			}
		}
		if (!Node.ClipWarpCurve.IsNone() && Node.ClipWarpFootRoot.IsNone())
		{
			Node.ClipWarpFootRoot = TEXT("ik_foot_root");
		}
		if (!Node.ClipWarpCurve.IsNone() && Node.ClipWarpFeet.IsEmpty())
		{
			Node.ClipWarpFeet = {TEXT("ik_foot_l"), TEXT("ik_foot_r")};
		}
	}

	void FBuilder::ReadSyncRole(const FAniMantisXmlElement& Element, FAniMantisNodeDesc& Node)
	{
		// The stock group roles (EAnimGroupRole order).
		const FString* Role = Element.FindAttribute(TEXT("sync_role"));
		if (!Role)
		{
			return;
		}
		const TCHAR* Roles[] = {TEXT("can_be_leader"), TEXT("always_follower"), TEXT("always_leader"), TEXT("transition_leader"), TEXT("transition_follower")};
		for (uint8 At = 0; At < UE_ARRAY_COUNT(Roles); ++At)
		{
			if (Is(*Role, Roles[At]))
			{
				Node.SyncRole = At;
				if (Node.SyncGroup.IsNone())
				{
					Report(EAniMantisDiagnosticCode::MissingAttribute, Element.Line, TEXT("'sync_role' needs 'sync'"), Node.Id);
				}
				return;
			}
		}
		Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line,
			TEXT("'sync_role' must be can_be_leader, always_follower, always_leader, transition_leader or transition_follower"), Node.Id);
	}

	void FBuilder::ResolveClipGraph(const FNodeScratch& Raw, FAniMantisNodeDesc& Node)
	{
		ResolveVector(Raw.ClipWarpDirection, Node.Line, Node.Id, Node.ClipWarpDirection);
		ResolveBinding(Raw.ClipSteer, Node.Line, Node.Id, Node.ClipSteer);
		ResolveBoolBinding(Raw.ClipSteerOn, Node.Line, Node.Id, Node.ClipSteerOn);
		ResolveBoolBinding(Raw.ClipTurnOn, Node.Line, Node.Id, Node.ClipTurnOn);
		ResolveBinding(Raw.ClipSpeed, Node.Line, Node.Id, Node.ClipSpeed);
		if (Node.bClipTurn && !Raw.ClipTurnOn.bPresent)
		{
			// Curve only: on, the curve is the alpha.
			Node.ClipTurnOn = {INDEX_NONE, 1.f};
		}
	}

	bool FBuilder::ReadCount(const FAniMantisXmlElement& Element, const TCHAR* Name, int32& OutValue, FName NodeId, const int32 Max)
	{
		const FString* Text = Element.FindAttribute(Name);
		if (!Text)
		{
			return true;
		}
		if (!ParseCountStrict(*Text, OutValue))
		{
			Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line,
				FString::Printf(TEXT("'%s' must be a non-negative integer"), Name), NodeId);
			return false;
		}
		// Counts that size per-instance work (clip graphs, trajectory samples) are bounded, so a typo fails the
		// compile instead of stalling the editor at activation.
		if (OutValue > Max)
		{
			Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line,
				FString::Printf(TEXT("'%s' must be at most %d"), Name, Max), NodeId);
			return false;
		}
		return true;
	}

	bool FBuilder::ReadInterval(const FAniMantisXmlElement& Element, const TCHAR* Name, const bool bSingleIsPoint, const float Min, const float Max,
		FVector2f& OutRange, FName NodeId)
	{
		const FString* Text = Element.FindAttribute(Name);
		if (!Text)
		{
			return true;
		}
		FString Left;
		FString Right;
		FVector2f Range = FVector2f::ZeroVector;
		bool bParsed = false;
		if (Text->Split(TEXT(".."), &Left, &Right))
		{
			bParsed = ParseFloatStrict(Left, Range.X) && ParseFloatStrict(Right, Range.Y);
		}
		else if (ParseFloatStrict(*Text, Range.Y))
		{
			Range.X = bSingleIsPoint ? Range.Y : 0.f;
			bParsed = true;
		}
		if (!bParsed || Range.X > Range.Y || Range.X < Min || Range.Y > Max)
		{
			Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line,
				FString::Printf(TEXT("'%s' must be \"a..b\" (a <= b) or one number, within %g..%g"), Name, Min, Max), NodeId);
			return false;
		}
		OutRange = Range;
		return true;
	}

	bool FBuilder::ReadUnitFloat(const FAniMantisXmlElement& Element, const TCHAR* Name, float& OutValue, FName NodeId)
	{
		float Value = OutValue;
		if (!ReadFloatLiteral(Element, Name, 0.f, Value, NodeId))
		{
			return false;
		}
		if (Value > 1.f)
		{
			Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line, FString::Printf(TEXT("'%s' must be within 0..1"), Name), NodeId);
			return false;
		}
		OutValue = Value;
		return true;
	}

	void FBuilder::CompileInputs(const FAniMantisXmlElement& Element)
	{
		CheckAttributes(Element, {});
		for (const int32 ChildIndex : Element.Children)
		{
			if (bStop)
			{
				return;
			}
			const FAniMantisXmlElement& Child = Doc.Elements[ChildIndex];
			if (Is(Child.Name, TEXT("float")))
			{
				CompileInput(Child, false);
			}
			else if (IsV2() && Is(Child.Name, TEXT("bool")))
			{
				CompileInput(Child, true);
			}
			else if (IsV2() && Is(Child.Name, TEXT("vector")))
			{
				CompileVectorInput(Child);
			}
			else
			{
				ReportBadChild(Child);
			}
		}
	}

	void FBuilder::CompileInput(const FAniMantisXmlElement& Element, const bool bBool)
	{
		if (Def->Inputs.Num() >= Limits.MaxInputs)
		{
			Report(EAniMantisDiagnosticCode::LimitInputs, Element.Line, FString::Printf(TEXT("more than %d inputs"), Limits.MaxInputs));
			bStop = true;
			return;
		}
		const int32 ErrorsBefore = Errors;
		FAniMantisInputDesc Input;
		Input.Line = Element.Line;
		Input.bBool = bBool;

		struct FSourceName
		{
			const TCHAR* Name;
			EAniMantisInputSource Source;
			bool bV2;
		};
		static const FSourceName Sources[] = {
			{TEXT("pawn.ground_speed"), EAniMantisInputSource::PawnGroundSpeed, false},
			{TEXT("pawn.velocity_yaw"), EAniMantisInputSource::PawnVelocityYaw, false},
			{TEXT("host"), EAniMantisInputSource::Host, false},
			{TEXT("pawn.is_falling"), EAniMantisInputSource::PawnIsFalling, true},
			{TEXT("pawn.vertical_speed"), EAniMantisInputSource::PawnVerticalSpeed, true},
			{TEXT("pawn.speed"), EAniMantisInputSource::PawnSpeed, true},
			{TEXT("pawn.has_acceleration"), EAniMantisInputSource::PawnHasAcceleration, true},
			{TEXT("pawn.should_move"), EAniMantisInputSource::PawnShouldMove, true},
			{TEXT("pawn.is_crouching"), EAniMantisInputSource::PawnIsCrouching, true},
			{TEXT("pawn.aim_pitch"), EAniMantisInputSource::PawnAimPitch, true},
			{TEXT("pawn.aim_yaw"), EAniMantisInputSource::PawnAimYaw, true},
			{TEXT("pawn.yaw_rate"), EAniMantisInputSource::PawnYawRate, true},
			{TEXT("anim.montage_playing"), EAniMantisInputSource::AnimMontagePlaying, true},
			{TEXT("pawn.root_yaw_offset"), EAniMantisInputSource::PawnRootYawOffset, true},
			{TEXT("pawn.stop_distance"), EAniMantisInputSource::PawnStopDistance, true},
			{TEXT("pawn.distance_traveled"), EAniMantisInputSource::PawnDistanceTraveled, true},
			{TEXT("pawn.facing_yaw"), EAniMantisInputSource::PawnFacingYaw, true},
		};

		bool bSourceKnown = false;
		if (const FString* Source = Require(Element, TEXT("source")))
		{
			for (const FSourceName& Item : Sources)
			{
				if (Is(*Source, Item.Name) && (!Item.bV2 || IsV2()))
				{
					Input.Source = Item.Source;
					bSourceKnown = true;
					break;
				}
			}
			if (!bSourceKnown && IsV2() && Source->StartsWith(TEXT("owner."), ESearchCase::CaseSensitive))
			{
				const FString Member = Source->RightChop(6);
				TArray<FString> Segments;
				Member.ParseIntoArray(Segments, TEXT("."), false);
				const bool bPath = !Segments.IsEmpty() && !Segments.ContainsByPredicate([](const FString& Segment) { return !IsIdentifier(Segment); });
				if (bPath && Member.Len() <= Limits.MaxIdLength * 4)
				{
					Input.Source = EAniMantisInputSource::OwnerMember;
					Input.OwnerMember = FName(*Member);
					bSourceKnown = true;
				}
			}
			if (!bSourceKnown)
			{
				Report(EAniMantisDiagnosticCode::InvalidSource, Element.Line, FString::Printf(TEXT("unknown source '%s'"), **Source));
			}
		}
		const bool bAllowDefault = !bSourceKnown || Input.Source == EAniMantisInputSource::Host;
		if (bBool)
		{
			if (bAllowDefault)
			{
				CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("default"), TEXT("edge")});
			}
			else
			{
				CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("edge")});
			}
			if (const FString* EdgeText = Element.FindAttribute(TEXT("edge")))
			{
				if (Is(*EdgeText, TEXT("rise")))
				{
					Input.Edge = EAniMantisEdge::Rise;
				}
				else if (Is(*EdgeText, TEXT("fall")))
				{
					Input.Edge = EAniMantisEdge::Fall;
				}
				else
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'edge' must be rise or fall"));
				}
			}
		}
		else if (IsV2())
		{
			// v2 floats may smooth their source (rise / fall half-lives).
			if (bAllowDefault)
			{
				CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("default"), TEXT("range_in"), TEXT("range_out"), TEXT("rise"), TEXT("fall")});
			}
			else
			{
				CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("range_in"), TEXT("range_out"), TEXT("rise"), TEXT("fall")});
			}
			const bool bRise = Element.FindAttribute(TEXT("rise")) != nullptr;
			const bool bFall = Element.FindAttribute(TEXT("fall")) != nullptr;
			ReadFloatLiteral(Element, TEXT("rise"), 0.f, Input.RiseHalfLife, NAME_None);
			ReadFloatLiteral(Element, TEXT("fall"), 0.f, Input.FallHalfLife, NAME_None);
			Input.bSmoothed = (bRise || bFall) && (Input.RiseHalfLife > 0.f || Input.FallHalfLife > 0.f);
		}
		else if (bAllowDefault)
		{
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("default"), TEXT("range_in"), TEXT("range_out")});
		}
		else
		{
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("range_in"), TEXT("range_out")});
		}
		ReadId(Element, Input.Id, [this](FName Id) { return Def->FindInput(Id) != INDEX_NONE || Def->FindVector(Id) != INDEX_NONE; }, false);

		if (const FString* Default = Element.FindAttribute(TEXT("default")); Default && bAllowDefault)
		{
			if (bBool)
			{
				bool bValue = false;
				if (ReadBool(Element, TEXT("default"), false, bValue, NAME_None))
				{
					Input.Default = bValue ? 1.f : 0.f;
				}
			}
			else if (!ParseFloatStrict(*Default, Input.Default))
			{
				Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line, TEXT("'default' is not a finite number"));
			}
		}

		if (!bBool)
		{
			const FString* RangeIn = Element.FindAttribute(TEXT("range_in"));
			const FString* RangeOut = Element.FindAttribute(TEXT("range_out"));
			if ((RangeIn != nullptr) != (RangeOut != nullptr))
			{
				Report(EAniMantisDiagnosticCode::InvalidRemap, Element.Line, TEXT("range_in and range_out must appear together"));
			}
			else if (RangeIn && RangeOut)
			{
				const int32 Before = Errors;
				ReadRange(Element, TEXT("range_in"), *RangeIn, Input.RangeIn);
				ReadRange(Element, TEXT("range_out"), *RangeOut, Input.RangeOut);
				if (Errors == Before)
				{
					if (Input.RangeIn.X == Input.RangeIn.Y)
					{
						Report(EAniMantisDiagnosticCode::InvalidRemap, Element.Line, TEXT("range_in endpoints must differ"));
					}
					Input.bRemap = true;
				}
			}
		}
		ReportChildren(Element);

		if (Errors == ErrorsBefore)
		{
			Def->Inputs.Add(Input);
		}
	}

	void FBuilder::CompileVectorInput(const FAniMantisXmlElement& Element)
	{
		if (Def->Inputs.Num() + 3 > Limits.MaxInputs)
		{
			Report(EAniMantisDiagnosticCode::LimitInputs, Element.Line, FString::Printf(TEXT("more than %d inputs (a vector takes three)"), Limits.MaxInputs));
			bStop = true;
			return;
		}
		const int32 ErrorsBefore = Errors;
		static const TPair<const TCHAR*, EAniMantisInputSource> Sources[] = {
			{TEXT("pawn.velocity"), EAniMantisInputSource::PawnVelocityVector},
			{TEXT("pawn.acceleration"), EAniMantisInputSource::PawnAccelerationVector},
			{TEXT("pawn.location"), EAniMantisInputSource::PawnLocation},
			{TEXT("pawn.aim_point"), EAniMantisInputSource::PawnAimPoint},
			{TEXT("host"), EAniMantisInputSource::Host},
		};
		EAniMantisInputSource Source = EAniMantisInputSource::Host;
		FString Owner;
		bool bKnown = false;
		if (const FString* Text = Require(Element, TEXT("source")))
		{
			for (const TPair<const TCHAR*, EAniMantisInputSource>& Item : Sources)
			{
				if (Is(*Text, Item.Key))
				{
					Source = Item.Value;
					bKnown = true;
					break;
				}
			}
			if (!bKnown && Text->StartsWith(TEXT("owner."), ESearchCase::CaseSensitive))
			{
				// An FVector property (or a dotted path ending in one): its X, Y, Z members are read as three inputs.
				Owner = Text->RightChop(6);
				TArray<FString> Segments;
				Owner.ParseIntoArray(Segments, TEXT("."), false);
				bKnown = !Segments.IsEmpty() && !Segments.ContainsByPredicate([](const FString& Segment) { return !IsIdentifier(Segment); })
					&& Owner.Len() <= Limits.MaxIdLength * 4;
				Source = EAniMantisInputSource::OwnerMember;
			}
			if (!bKnown)
			{
				Report(EAniMantisDiagnosticCode::InvalidSource, Element.Line, FString::Printf(TEXT("unknown vector source '%s'"), **Text));
			}
		}
		const bool bHost = !bKnown || Source == EAniMantisInputSource::Host;
		if (bHost)
		{
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("default")});
		}
		else
		{
			CheckAttributes(Element, {TEXT("id"), TEXT("source")});
		}
		FName Id;
		ReadId(Element, Id, [this](FName Candidate) { return Def->FindInput(Candidate) != INDEX_NONE || Def->FindVector(Candidate) != INDEX_NONE; }, false);
		FVector3f Default = FVector3f::ZeroVector;
		if (const FString* Text = Element.FindAttribute(TEXT("default")); Text && bHost)
		{
			TArray<FString> Parts;
			Text->ParseIntoArrayWS(Parts);
			if (Parts.Num() != 3 || !ParseFloatStrict(Parts[0], Default.X) || !ParseFloatStrict(Parts[1], Default.Y) || !ParseFloatStrict(Parts[2], Default.Z))
			{
				Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line, TEXT("a vector 'default' is three finite numbers: \"x y z\""));
			}
		}
		ReportChildren(Element);
		if (Errors != ErrorsBefore || Id.IsNone())
		{
			return;
		}
		static const TCHAR* const Suffix[] = {TEXT(".x"), TEXT(".y"), TEXT(".z")};
		static const TCHAR* const Member[] = {TEXT(".X"), TEXT(".Y"), TEXT(".Z")};
		Def->Vectors.Add({Id, Def->Inputs.Num()});
		for (int32 Component = 0; Component < 3; ++Component)
		{
			FAniMantisInputDesc Input;
			Input.Id = FName(Id.ToString() + Suffix[Component]);
			Input.Source = Source;
			Input.VectorComponent = Component;
			Input.Default = Default[Component];
			Input.Line = Element.Line;
			if (Source == EAniMantisInputSource::OwnerMember)
			{
				Input.OwnerMember = FName(Owner + Member[Component]);
			}
			Def->Inputs.Add(Input);
		}
	}

	bool FBuilder::ReadSpace(const FAniMantisXmlElement& Element, const TCHAR* Name, EAniMantisSpace& OutSpace, FName NodeId)
	{
		const FString* Text = Element.FindAttribute(Name);
		if (!Text)
		{
			return true;
		}
		if (Is(*Text, TEXT("world")))
		{
			OutSpace = EAniMantisSpace::World;
		}
		else if (Is(*Text, TEXT("component")))
		{
			OutSpace = EAniMantisSpace::Component;
		}
		else if (Is(*Text, TEXT("bone")))
		{
			OutSpace = EAniMantisSpace::Bone;
		}
		else
		{
			Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, FString::Printf(TEXT("'%s' must be world, component or bone"), Name), NodeId);
			return false;
		}
		return true;
	}

	bool FBuilder::ResolveVector(const FRawBinding& Raw, int32 Line, FName NodeId, FAniMantisVectorBinding& Binding)
	{
		if (!Raw.bPresent)
		{
			return true;
		}
		const int32 First = IsNameable(Raw.Text) ? Def->FindVector(FName(*Raw.Text)) : INDEX_NONE;
		if (First != INDEX_NONE)
		{
			Binding.FirstInput = First;
			return true;
		}
		TArray<FString> Parts;
		Raw.Text.ParseIntoArrayWS(Parts);
		if (Parts.Num() == 3 && ParseFloatStrict(Parts[0], Binding.Literal.X) && ParseFloatStrict(Parts[1], Binding.Literal.Y) && ParseFloatStrict(Parts[2], Binding.Literal.Z))
		{
			return true;
		}
		Report(EAniMantisDiagnosticCode::UnresolvedReference, Line, FString::Printf(TEXT("'%s' is neither a <vector> input nor \"x y z\""), *Raw.Text), NodeId);
		return false;
	}

	void FBuilder::CompileResources(const FAniMantisXmlElement& Element)
	{
		CheckAttributes(Element, {});
		for (const int32 ChildIndex : Element.Children)
		{
			if (bStop)
			{
				return;
			}
			const FAniMantisXmlElement& Child = Doc.Elements[ChildIndex];
			if (Is(Child.Name, TEXT("sequence")) || Is(Child.Name, TEXT("blendspace")) || (IsV2() && (Is(Child.Name, TEXT("control_rig")) || Is(Child.Name, TEXT("pose_database")) || Is(Child.Name, TEXT("physics_asset")) || Is(Child.Name, TEXT("mirror_table")) || Is(Child.Name, TEXT("layer_graph")) || Is(Child.Name, TEXT("retargeter")))))
			{
				CompileResource(Child);
			}
			else
			{
				ReportBadChild(Child);
			}
		}
	}

	void FBuilder::CompileResource(const FAniMantisXmlElement& Element)
	{
		if (Def->Resources.Num() >= Limits.MaxResources)
		{
			Report(EAniMantisDiagnosticCode::LimitResources, Element.Line, FString::Printf(TEXT("more than %d resources"), Limits.MaxResources));
			bStop = true;
			return;
		}
		const int32 ErrorsBefore = Errors;
		FAniMantisResourceDesc Resource;
		Resource.Line = Element.Line;
		Resource.Kind = Is(Element.Name, TEXT("sequence")) ? EAniMantisResourceKind::Sequence
			: Is(Element.Name, TEXT("blendspace")) ? EAniMantisResourceKind::BlendSpace
			: Is(Element.Name, TEXT("pose_database")) ? EAniMantisResourceKind::PoseDatabase
			: Is(Element.Name, TEXT("physics_asset")) ? EAniMantisResourceKind::PhysicsAsset
			: Is(Element.Name, TEXT("mirror_table")) ? EAniMantisResourceKind::MirrorTable
			: Is(Element.Name, TEXT("retargeter")) ? EAniMantisResourceKind::Retargeter
			: Is(Element.Name, TEXT("layer_graph")) ? EAniMantisResourceKind::Graph : EAniMantisResourceKind::ControlRig;
		CheckAttributes(Element, {TEXT("id"), TEXT("path")});
		ReadId(Element, Resource.Id, [this](FName Id) { return Def->Resources.ContainsByPredicate([Id](const FAniMantisResourceDesc& R) { return R.Id == Id; }); }, false);
		if (Resource.Kind == EAniMantisResourceKind::Graph)
		{
			// A graph asset object path (/Game/...) or a project-relative XML file, checked as a graph path is.
			if (const FString* PathText = Require(Element, TEXT("path")))
			{
				Resource.GraphPath = *PathText;
				if (!PathText->StartsWith(TEXT("/")))
				{
					FAniMantisDiagnosticList PathDiagnostics;
					FString Relative;
					FString Absolute;
					if (!AniMantisSourcePath::Normalize(*PathText, FPaths::ProjectDir(), Relative, Absolute, PathDiagnostics))
					{
						const FAniMantisDiagnostic* First = PathDiagnostics.Items.Num() ? &PathDiagnostics.Items[0] : nullptr;
						Report(First ? First->Code : EAniMantisDiagnosticCode::PathEmpty, Element.Line,
							FString::Printf(TEXT("layer graph path '%s': %s"), **PathText, First ? *First->Message : TEXT("invalid")));
					}
					else
					{
						Resource.GraphPath = Relative;
					}
				}
			}
		}
		else if (const FString* PathText = Require(Element, TEXT("path")))
		{
			Resource.Path = FSoftObjectPath(*PathText);
			if (PathText->IsEmpty() || Resource.Path.IsNull())
			{
				Report(EAniMantisDiagnosticCode::MissingAttribute, Element.Line, TEXT("'path' must be a non-empty object path"));
			}
		}
		ReportChildren(Element);
		if (Errors == ErrorsBefore)
		{
			Def->Resources.Add(Resource);
		}
	}

	void FBuilder::CompileGraph(const FAniMantisXmlElement& Element)
	{
		CheckAttributes(Element, {TEXT("output"), TEXT("inertializer")});
		OutputLine = Element.Line;
		if (const FString* Inertializer = Element.FindAttribute(TEXT("inertializer")))
		{
			if (Is(*Inertializer, TEXT("host")))
			{
				Def->bHostInertializer = true;
			}
			else
			{
				Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'inertializer' must be host"));
			}
		}
		if (const FString* Output = Element.FindAttribute(TEXT("output")))
		{
			OutputText = *Output;
		}
		else
		{
			Report(EAniMantisDiagnosticCode::MissingOutput, Element.Line, TEXT("<graph> needs attribute 'output'"));
		}
		for (const int32 ChildIndex : Element.Children)
		{
			if (bStop)
			{
				return;
			}
			const FAniMantisXmlElement& Child = Doc.Elements[ChildIndex];
			if (IsNodeElement(Child.Name))
			{
				CompileNode(Child);
			}
			else
			{
				ReportBadChild(Child);
			}
		}
	}

	void FBuilder::CompileNode(const FAniMantisXmlElement& Element)
	{
		if (Def->Nodes.Num() >= Limits.MaxNodes)
		{
			Report(EAniMantisDiagnosticCode::LimitNodes, Element.Line, FString::Printf(TEXT("more than %d nodes"), Limits.MaxNodes));
			bStop = true;
			return;
		}
		const int32 ErrorsBefore = Errors;
		FAniMantisNodeDesc Node;
		FNodeScratch Raw;
		Node.Line = Element.Line;
		Node.Kind = KindOf(Element.Name);

		auto Optional = [&Element](const TCHAR* Name, FRawBinding& Binding)
		{
			if (const FString* Text = Element.FindAttribute(Name))
			{
				Binding.bPresent = true;
				Binding.Text = *Text;
			}
		};
		auto Needed = [this, &Element, &Node](const TCHAR* Name, FRawBinding& Binding)
		{
			if (const FString* Text = Require(Element, Name, Node.Id))
			{
				Binding.bPresent = true;
				Binding.Text = *Text;
			}
		};
		auto NeededText = [this, &Element, &Node](const TCHAR* Name, FString& OutText)
		{
			if (const FString* Text = Require(Element, Name, Node.Id))
			{
				OutText = *Text;
			}
		};

		switch (Node.Kind)
		{
		case EAniMantisNodeKind::Blend2:
			CheckAttributes(Element, {TEXT("id"), TEXT("a"), TEXT("b"), TEXT("alpha")});
			break;
		case EAniMantisNodeKind::BlendSpace:
			if (IsV2())
			{
				CheckAttributes(Element, {TEXT("id"), TEXT("asset"), TEXT("x"), TEXT("y"), TEXT("loop"), TEXT("play_rate"), TEXT("sync"), TEXT("sync_role")});
			}
			else
			{
				CheckAttributes(Element, {TEXT("id"), TEXT("asset"), TEXT("x"), TEXT("y"), TEXT("loop"), TEXT("play_rate")});
			}
			break;
		case EAniMantisNodeKind::Sequence:
			if (IsV2())
			{
				CheckAttributes(Element, {TEXT("id"), TEXT("asset"), TEXT("loop"), TEXT("play_rate"), TEXT("sync"), TEXT("sync_role"), TEXT("start"), TEXT("distance"), TEXT("curve")});
			}
			else
			{
				CheckAttributes(Element, {TEXT("id"), TEXT("asset"), TEXT("loop"), TEXT("play_rate")});
			}
			break;
		case EAniMantisNodeKind::StateMachine:
			CheckAttributes(Element, {TEXT("id"), TEXT("entry")});
			break;
		case EAniMantisNodeKind::Slot:
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("name")});
			break;
		case EAniMantisNodeKind::Layered:
			CheckAttributes(Element, {TEXT("id"), TEXT("base"), TEXT("layer"), TEXT("bone"), TEXT("mask"), TEXT("depth"), TEXT("alpha"), TEXT("mesh_space_rotation"), TEXT("lod")});
			break;
		case EAniMantisNodeKind::Additive:
			CheckAttributes(Element, {TEXT("id"), TEXT("base"), TEXT("additive"), TEXT("alpha"), TEXT("lod")});
			break;
		case EAniMantisNodeKind::AimOffset:
			CheckAttributes(Element, {TEXT("id"), TEXT("asset"), TEXT("base"), TEXT("x"), TEXT("y"), TEXT("alpha"), TEXT("lod")});
			break;
		case EAniMantisNodeKind::Inertialize:
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("kind")});
			break;
		case EAniMantisNodeKind::ControlRig:
			CheckAttributes(Element, {TEXT("id"), TEXT("asset"), TEXT("source"), TEXT("alpha"), TEXT("vars"), TEXT("lod")});
			break;
		case EAniMantisNodeKind::CopyPose:
			CheckAttributes(Element, {TEXT("id"), TEXT("component"), TEXT("curves")});
			break;
		case EAniMantisNodeKind::Retarget:
			CheckAttributes(Element, {TEXT("id"), TEXT("retargeter"), TEXT("component"), TEXT("lod")});
			break;
		case EAniMantisNodeKind::AdditiveIdentity:
			CheckAttributes(Element, {TEXT("id")});
			break;
		case EAniMantisNodeKind::LookAt:
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("bone"), TEXT("yaw"), TEXT("pitch"), TEXT("target"), TEXT("alpha"), TEXT("blend"), TEXT("limit"), TEXT("forward"), TEXT("lod")});
			break;
		case EAniMantisNodeKind::RotateRoot:
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("yaw"), TEXT("pitch")});
			break;
		case EAniMantisNodeKind::AimWeapon:
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("bone"), TEXT("muzzle"), TEXT("axis"), TEXT("up"), TEXT("pivot"),
				TEXT("target"), TEXT("target_space"), TEXT("chain"), TEXT("chain_share"), TEXT("limit"), TEXT("roll"), TEXT("kick_location"),
				TEXT("kick_rotation"), TEXT("alpha"), TEXT("lod")});
			break;
		case EAniMantisNodeKind::SteadyBone:
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("bone"), TEXT("amount"), TEXT("side_amount"), TEXT("height"),
				TEXT("height_alpha"), TEXT("half_life"), TEXT("range"), TEXT("alpha"), TEXT("lod")});
			break;
		case EAniMantisNodeKind::Mirror:
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("table"), TEXT("mirror"), TEXT("blend")});
			break;
		case EAniMantisNodeKind::Layer:
			CheckAttributes(Element, {TEXT("id"), TEXT("graph"), TEXT("source"), TEXT("blend")});
			break;
		case EAniMantisNodeKind::InputPose:
			CheckAttributes(Element, {TEXT("id")});
			break;
		case EAniMantisNodeKind::RigidBody:
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("asset"), TEXT("space"), TEXT("base_bone"), TEXT("world_geometry"), TEXT("simulate_all"), TEXT("force"), TEXT("alpha"), TEXT("lod")});
			break;
		case EAniMantisNodeKind::TwoBoneIK:
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("bone"), TEXT("effector"), TEXT("effector_space"), TEXT("effector_bone"),
				TEXT("joint_target"), TEXT("joint_space"), TEXT("joint_bone"), TEXT("allow_stretch"), TEXT("take_rotation"), TEXT("alpha"), TEXT("alpha_curve"),
				TEXT("alpha_scale_bias"), TEXT("lod")});
			break;
		case EAniMantisNodeKind::ModifyBone:
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("bone"), TEXT("translation"), TEXT("rotation"), TEXT("scale"), TEXT("mode"), TEXT("space"),
				TEXT("alpha"), TEXT("alpha_curve"), TEXT("alpha_scale_bias"), TEXT("lod")});
			break;
		case EAniMantisNodeKind::CopyBone:
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("from"), TEXT("bone"), TEXT("alpha"), TEXT("alpha_curve"), TEXT("alpha_scale_bias"), TEXT("lod")});
			break;
		case EAniMantisNodeKind::ClipPlayer:
			CheckAttributes(Element, {TEXT("id"), TEXT("clips"), TEXT("pick"), TEXT("repick"), TEXT("repick_blend"), TEXT("loop"), TEXT("play_rate"),
				TEXT("speed"), TEXT("target"), TEXT("advance"), TEXT("play_rate_clamp"), TEXT("curve"), TEXT("sync"), TEXT("sync_role"), TEXT("start")});
			break;
		case EAniMantisNodeKind::HandIKRetarget:
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("fk"), TEXT("ik"), TEXT("move"), TEXT("fk_weight"), TEXT("alpha"), TEXT("alpha_curve"),
				TEXT("alpha_scale_bias"), TEXT("lod")});
			break;
		case EAniMantisNodeKind::Cache:
			CheckAttributes(Element, {TEXT("id"), TEXT("source")});
			break;
		case EAniMantisNodeKind::FootPlacement:
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("feet"), TEXT("pelvis"), TEXT("foot_root"), TEXT("speed_threshold"),
				TEXT("unplant_radius"), TEXT("unplant_angle"), TEXT("traces"), TEXT("alpha"), TEXT("lod"), TEXT("replant_radius"), TEXT("replant_angle"),
				TEXT("unalign_speed"), TEXT("unplant_stiffness"), TEXT("pelvis_max_offset"), TEXT("pelvis_stiffness"), TEXT("max_penetration"),
				TEXT("stops"), TEXT("stop_unplant_radius"), TEXT("stop_replant_radius"), TEXT("stop_unplant_stiffness"), TEXT("contact_curves")});
			break;
		case EAniMantisNodeKind::MotionMatching:
			CheckAttributes(Element, {TEXT("id"), TEXT("database"), TEXT("database_input"), TEXT("blend"), TEXT("prediction_samples"), TEXT("prediction_interval"), TEXT("history_samples"),
				TEXT("controller_yaw_rate"), TEXT("pose_jump"), TEXT("reselect_history"), TEXT("throttle"), TEXT("play_rate"), TEXT("inertial"), TEXT("blend_profile"), TEXT("search"),
				TEXT("reset_on_relevant"), TEXT("warp"), TEXT("warp_translation"), TEXT("warp_rotation"), TEXT("trajectory"),
				TEXT("offset_root"), TEXT("offset_root_hold"), TEXT("offset_root_mode"), TEXT("offset_root_half_life"), TEXT("offset_root_hold_half_life"), TEXT("offset_root_max"),
				TEXT("offset_root_translation_half_life"), TEXT("offset_root_translation_hold_half_life"), TEXT("offset_root_max_translation"), TEXT("offset_root_release"),
				TEXT("set_blend"), TEXT("database_mask"), TEXT("interrupt"), TEXT("history_bones"), TEXT("history_curves"), TEXT("history_interval"),
				TEXT("clip_warp"), TEXT("clip_warp_direction"), TEXT("clip_warp_spine"), TEXT("clip_warp_foot_root"), TEXT("clip_warp_feet"), TEXT("clip_warp_interp"), TEXT("clip_warp_threshold"),
				TEXT("clip_steer"), TEXT("clip_steer_on"), TEXT("clip_steer_time"), TEXT("clip_steer_lookahead"), TEXT("clip_steer_min_speed"), TEXT("clip_steer_blend"),
				TEXT("clip_turn_on"), TEXT("clip_turn_curve"), TEXT("clip_turn_lookahead"), TEXT("clip_speed"), TEXT("clip_speed_curve"), TEXT("clip_speed_alpha"),
				TEXT("blend_option"), TEXT("blend_override"), TEXT("blend_depth_multiplier")});
			break;
		case EAniMantisNodeKind::BlendStack:
			CheckAttributes(Element, {TEXT("id"), TEXT("mirror_table"), TEXT("play_rate"), TEXT("max_blends"), TEXT("blend_option"),
				TEXT("prediction_samples"), TEXT("prediction_interval"), TEXT("history_samples"), TEXT("controller_yaw_rate"), TEXT("trajectory"),
				TEXT("offset_root"), TEXT("offset_root_hold"), TEXT("offset_root_mode"), TEXT("offset_root_half_life"), TEXT("offset_root_hold_half_life"), TEXT("offset_root_max"),
				TEXT("offset_root_release"), TEXT("history_bones"), TEXT("history_curves"), TEXT("history_interval"),
				TEXT("clip_warp"), TEXT("clip_warp_direction"), TEXT("clip_warp_spine"), TEXT("clip_warp_foot_root"), TEXT("clip_warp_feet"), TEXT("clip_warp_interp"), TEXT("clip_warp_threshold"),
				TEXT("clip_steer"), TEXT("clip_steer_on"), TEXT("clip_steer_time"), TEXT("clip_steer_lookahead"), TEXT("clip_steer_min_speed"), TEXT("clip_steer_blend"),
				TEXT("clip_turn_on"), TEXT("clip_turn_curve"), TEXT("clip_turn_lookahead"), TEXT("clip_speed"), TEXT("clip_speed_curve"), TEXT("clip_speed_alpha"),
				TEXT("blend_option"), TEXT("blend_override"), TEXT("blend_depth_multiplier")});
			break;
		case EAniMantisNodeKind::StrideWarp:
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("mode"), TEXT("scale"), TEXT("speed"), TEXT("forward"), TEXT("pelvis"), TEXT("foot_root"), TEXT("feet"),
				TEXT("scale_min"), TEXT("scale_max"), TEXT("scale_interp"), TEXT("alpha"), TEXT("lod")});
			break;
		case EAniMantisNodeKind::LegIK:
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("feet"), TEXT("alpha_curve"), TEXT("alpha_scale_bias"), TEXT("lod")});
			break;
		case EAniMantisNodeKind::OrientationWarp:
			CheckAttributes(Element, {TEXT("id"), TEXT("source"), TEXT("mode"), TEXT("angle"), TEXT("spine"), TEXT("foot_root"), TEXT("feet"), TEXT("alpha"),
				TEXT("min_speed"), TEXT("distributed_alpha"), TEXT("interp"), TEXT("lod")});
			break;
		}
		ReadId(Element, Node.Id, [this](FName Id) { return Def->FindNode(Id) != INDEX_NONE; }, true);

		const bool bHasAlphaDefaultOne = Node.Kind == EAniMantisNodeKind::Layered || Node.Kind == EAniMantisNodeKind::Additive
			|| Node.Kind == EAniMantisNodeKind::AimOffset || Node.Kind == EAniMantisNodeKind::ControlRig || Node.Kind == EAniMantisNodeKind::LookAt
			|| Node.Kind == EAniMantisNodeKind::TwoBoneIK || Node.Kind == EAniMantisNodeKind::RigidBody || Node.Kind == EAniMantisNodeKind::ModifyBone
			|| Node.Kind == EAniMantisNodeKind::CopyBone || Node.Kind == EAniMantisNodeKind::HandIKRetarget
			|| Node.Kind == EAniMantisNodeKind::AimWeapon || Node.Kind == EAniMantisNodeKind::SteadyBone;
		if (bHasAlphaDefaultOne)
		{
			Node.Alpha.Literal = 1.f;
			Optional(TEXT("alpha"), Raw.Alpha);
			ReadCount(Element, TEXT("lod"), Node.LodThreshold, Node.Id);
		}
		// Skeletal controls may take their alpha from an animation curve.
		if (const FString* Curve = Element.FindAttribute(TEXT("alpha_curve")))
		{
			Node.AlphaCurve = FName(**Curve);
		}
		if (const FString* ScaleBias = Element.FindAttribute(TEXT("alpha_scale_bias")))
		{
			TArray<FString> Parts;
			ScaleBias->ParseIntoArrayWS(Parts);
			float Scale = 0.f;
			float Bias = 0.f;
			if (Parts.Num() != 2 || !ParseFloatStrict(Parts[0], Scale) || !ParseFloatStrict(Parts[1], Bias))
			{
				Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line, TEXT("alpha_scale_bias is two numbers: scale bias"), Node.Id);
			}
			else if (Node.AlphaCurve.IsNone())
			{
				Report(EAniMantisDiagnosticCode::MissingAttribute, Element.Line, TEXT("alpha_scale_bias applies to alpha_curve"), Node.Id);
			}
			Node.AlphaScaleBias = FVector2f(Scale, Bias);
		}

		switch (Node.Kind)
		{
		case EAniMantisNodeKind::Blend2:
		{
			FRawBinding A;
			FRawBinding B;
			Needed(TEXT("a"), A);
			Needed(TEXT("b"), B);
			Raw.A = A.Text;
			Raw.B = B.Text;
			Needed(TEXT("alpha"), Raw.Alpha);
			break;
		}
		case EAniMantisNodeKind::Sequence:
		case EAniMantisNodeKind::BlendSpace:
		{
			FRawBinding Asset;
			Needed(TEXT("asset"), Asset);
			Raw.Asset = Asset.Text;
			ReadBool(Element, TEXT("loop"), true, Node.bLoop, Node.Id);
			Optional(TEXT("play_rate"), Raw.PlayRate);
			if (Node.Kind == EAniMantisNodeKind::BlendSpace)
			{
				Needed(TEXT("x"), Raw.X);
				Needed(TEXT("y"), Raw.Y);
			}
			else
			{
				ReadFloatLiteral(Element, TEXT("start"), 0.f, Node.StartPosition, Node.Id);
				if (IsV2() && Element.FindAttribute(TEXT("distance")))
				{
					// Distance matching: the time follows a distance input through the clip's distance curve.
					Needed(TEXT("distance"), Raw.X);
					Node.bDistanceMatched = true;
					Node.Name = FName(TEXT("Distance"));
					if (const FString* Curve = Element.FindAttribute(TEXT("curve")))
					{
						Node.Name = FName(**Curve);
					}
				}
				else if (Element.FindAttribute(TEXT("curve")))
				{
					Report(EAniMantisDiagnosticCode::MissingAttribute, Element.Line, TEXT("'curve' needs 'distance'"), Node.Id);
				}
			}
			if (const FString* Sync = Element.FindAttribute(TEXT("sync")))
			{
				if (!IsIdentifier(*Sync) || Sync->Len() > Limits.MaxIdLength)
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'sync' must be a group name"), Node.Id);
				}
				else
				{
					Node.SyncGroup = FName(**Sync);
				}
			}
			ReadSyncRole(Element, Node);
			break;
		}
		case EAniMantisNodeKind::StateMachine:
			if (const FString* Entry = Element.FindAttribute(TEXT("entry")))
			{
				Raw.Entry = *Entry;
			}
			break;
		case EAniMantisNodeKind::Slot:
		{
			NeededText(TEXT("source"), Raw.A);
			Node.Name = FName(TEXT("DefaultSlot"));
			if (const FString* SlotName = Element.FindAttribute(TEXT("name")))
			{
				if (!IsIdentifier(*SlotName) || SlotName->Len() > Limits.MaxIdLength)
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'name' must be a slot name"), Node.Id);
				}
				else
				{
					Node.Name = FName(**SlotName);
				}
			}
			break;
		}
		case EAniMantisNodeKind::Layered:
		{
			NeededText(TEXT("base"), Raw.A);
			NeededText(TEXT("layer"), Raw.B);
			// An upper / lower split: a blend mask (a blend profile in blend-mask mode) instead of branch bones.
			if (const FString* Mask = Element.FindAttribute(TEXT("mask")))
			{
				if (Element.FindAttribute(TEXT("bone")))
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("layered takes bone (with depth) or a mask, not both"), Node.Id);
				}
				Node.BlendMask = FName(**Mask);
			}
			else if (const FString* BoneText = Require(Element, TEXT("bone"), Node.Id))
			{
				TArray<FString> Tokens;
				BoneText->ParseIntoArrayWS(Tokens);
				if (Tokens.IsEmpty())
				{
					Report(EAniMantisDiagnosticCode::EmptyList, Element.Line, TEXT("'bone' names no bone"), Node.Id);
				}
				for (const FString& Token : Tokens)
				{
					Node.Bones.Add(FName(*Token));
				}
			}
			ReadCount(Element, TEXT("depth"), Node.BlendDepth, Node.Id);
			ReadBool(Element, TEXT("mesh_space_rotation"), true, Node.bMeshSpaceRotation, Node.Id);
			break;
		}
		case EAniMantisNodeKind::Additive:
			NeededText(TEXT("base"), Raw.A);
			NeededText(TEXT("additive"), Raw.B);
			break;
		case EAniMantisNodeKind::AimOffset:
			NeededText(TEXT("asset"), Raw.Asset);
			NeededText(TEXT("base"), Raw.A);
			Needed(TEXT("x"), Raw.X);
			Needed(TEXT("y"), Raw.Y);
			break;
		case EAniMantisNodeKind::Inertialize:
			NeededText(TEXT("source"), Raw.A);
			if (const FString* KindText = Element.FindAttribute(TEXT("kind")))
			{
				if (Is(*KindText, TEXT("dead")))
				{
					Node.InertialKind = EAniMantisInertialKind::Dead;
				}
				else if (Is(*KindText, TEXT("freeze")))
				{
					Node.InertialKind = EAniMantisInertialKind::Freeze;
				}
				else if (Is(*KindText, TEXT("inertialization")))
				{
					Node.InertialKind = EAniMantisInertialKind::Stock;
				}
				else
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'kind' must be dead, freeze or inertialization"), Node.Id);
				}
			}
			break;
		case EAniMantisNodeKind::ControlRig:
			NeededText(TEXT("asset"), Raw.Asset);
			NeededText(TEXT("source"), Raw.A);
			if (const FString* Vars = Element.FindAttribute(TEXT("vars")))
			{
				TArray<FString> Tokens;
				Vars->ParseIntoArrayWS(Tokens);
				for (const FString& Token : Tokens)
				{
					FString Name;
					FString Value;
					if (!Token.Split(TEXT("="), &Name, &Value) || !IsIdentifier(Name) || Value.IsEmpty())
					{
						Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line,
							FString::Printf(TEXT("'%s' in 'vars' is not name=value"), *Token), Node.Id);
						continue;
					}
					const FName VariableName(*Name);
					if (Raw.Variables.ContainsByPredicate([VariableName](const FRawVariable& Item) { return Item.Name == VariableName; }))
					{
						Report(EAniMantisDiagnosticCode::DuplicateId, Element.Line, FString::Printf(TEXT("variable '%s' is set twice"), *Name), Node.Id);
						continue;
					}
					FRawVariable& Variable = Raw.Variables.AddDefaulted_GetRef();
					Variable.Name = VariableName;
					Variable.Value.bPresent = true;
					Variable.Value.Text = Value;
				}
			}
			break;
		case EAniMantisNodeKind::LookAt:
		{
			NeededText(TEXT("source"), Raw.A);
			Optional(TEXT("yaw"), Raw.X);
			Optional(TEXT("pitch"), Raw.Y);
			Optional(TEXT("target"), Raw.Effector);
			ReadFloatLiteral(Element, TEXT("blend"), 0.f, Raw.LookAtBlend, Node.Id);
			if (Raw.Effector.bPresent && (Raw.X.bPresent || Raw.Y.bPresent))
			{
				Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("look_at takes yaw / pitch or a target, not both"), Node.Id);
			}
			ReadFloatLiteral(Element, TEXT("limit"), 0.f, Node.Limit, Node.Id);
			if (const FString* BoneText = Require(Element, TEXT("bone"), Node.Id))
			{
				TArray<FString> Tokens;
				BoneText->ParseIntoArrayWS(Tokens);
				if (Tokens.IsEmpty())
				{
					Report(EAniMantisDiagnosticCode::EmptyList, Element.Line, TEXT("'bone' names no bone"), Node.Id);
				}
				for (const FString& Token : Tokens)
				{
					Node.Bones.Add(FName(*Token));
				}
			}
			if (const FString* Forward = Element.FindAttribute(TEXT("forward")))
			{
				static const TCHAR* const Axes[] = {TEXT("y"), TEXT("x"), TEXT("-y"), TEXT("-x")};
				int32 Found = INDEX_NONE;
				for (int32 Axis = 0; Axis < 4; ++Axis)
				{
					Found = Is(*Forward, Axes[Axis]) ? Axis : Found;
				}
				if (Found == INDEX_NONE)
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'forward' must be y, x, -y or -x"), Node.Id);
				}
				else
				{
					Node.ForwardAxis = static_cast<uint8>(Found);
				}
			}
			break;
		}
		case EAniMantisNodeKind::Cache:
			NeededText(TEXT("source"), Raw.A);
			break;
		case EAniMantisNodeKind::RotateRoot:
			NeededText(TEXT("source"), Raw.A);
			Optional(TEXT("yaw"), Raw.X);
			Optional(TEXT("pitch"), Raw.Y);
			break;
		case EAniMantisNodeKind::Mirror:
			NeededText(TEXT("source"), Raw.A);
			NeededText(TEXT("table"), Raw.Asset);
			Node.X.Literal = 1.f;
			Optional(TEXT("mirror"), Raw.X);
			Node.BlendTime = 0.f;
			ReadFloatLiteral(Element, TEXT("blend"), 0.f, Node.BlendTime, Node.Id);
			break;
		case EAniMantisNodeKind::Layer:
			// Both optional: no graph passes the input pose through (or gives the reference pose) until one is linked.
			if (const FString* Source = Element.FindAttribute(TEXT("source")))
			{
				Raw.A = *Source;
			}
			if (const FString* Graph = Element.FindAttribute(TEXT("graph")))
			{
				Raw.Asset = *Graph;
			}
			Node.BlendTime = 0.f;
			ReadFloatLiteral(Element, TEXT("blend"), 0.f, Node.BlendTime, Node.Id);
			break;
		case EAniMantisNodeKind::InputPose:
			if (Def->FindInputPose() != INDEX_NONE)
			{
				Report(EAniMantisDiagnosticCode::FanOut, Element.Line, TEXT("a graph has at most one <input_pose> (use a <cache> to share it)"), Node.Id);
			}
			break;
		case EAniMantisNodeKind::RigidBody:
			NeededText(TEXT("source"), Raw.A);
			if (const FString* Asset = Element.FindAttribute(TEXT("asset")))
			{
				Raw.Asset = *Asset;
			}
			Node.EffectorSpace = EAniMantisSpace::Component;
			ReadSpace(Element, TEXT("space"), Node.EffectorSpace, Node.Id);
			if (const FString* Bone = Element.FindAttribute(TEXT("base_bone")))
			{
				Node.EffectorBone = FName(**Bone);
			}
			if (Node.EffectorSpace == EAniMantisSpace::Bone && Node.EffectorBone.IsNone())
			{
				Report(EAniMantisDiagnosticCode::MissingAttribute, Element.Line, TEXT("space=\"bone\" needs base_bone"), Node.Id);
			}
			ReadBool(Element, TEXT("world_geometry"), false, Node.bWorldGeometry, Node.Id);
			ReadBool(Element, TEXT("simulate_all"), false, Node.bSimulateAll, Node.Id);
			Optional(TEXT("force"), Raw.Effector);
			break;
		case EAniMantisNodeKind::TwoBoneIK:
		{
			NeededText(TEXT("source"), Raw.A);
			Optional(TEXT("joint_target"), Raw.JointTarget);
			if (const FString* Bone = Require(Element, TEXT("bone"), Node.Id))
			{
				Node.Name = FName(**Bone);
			}
			ReadSpace(Element, TEXT("effector_space"), Node.EffectorSpace, Node.Id);
			// In bone space the effector is an offset from effector_bone: optional, the bone itself by default.
			if (Node.EffectorSpace == EAniMantisSpace::Bone)
			{
				Optional(TEXT("effector"), Raw.Effector);
			}
			else
			{
				Needed(TEXT("effector"), Raw.Effector);
			}
			Node.JointSpace = EAniMantisSpace::Bone;
			ReadSpace(Element, TEXT("joint_space"), Node.JointSpace, Node.Id);
			for (const TPair<const TCHAR*, FName*>& Pair : {TPair<const TCHAR*, FName*>(TEXT("effector_bone"), &Node.EffectorBone), TPair<const TCHAR*, FName*>(TEXT("joint_bone"), &Node.JointBone)})
			{
				if (const FString* Bone = Element.FindAttribute(Pair.Key))
				{
					*Pair.Value = FName(**Bone);
				}
			}
			if (Node.EffectorSpace == EAniMantisSpace::Bone && Node.EffectorBone.IsNone())
			{
				Report(EAniMantisDiagnosticCode::MissingAttribute, Element.Line, TEXT("effector_space=\"bone\" needs effector_bone"), Node.Id);
			}
			if (Node.JointSpace != EAniMantisSpace::Bone && !Raw.JointTarget.bPresent)
			{
				Report(EAniMantisDiagnosticCode::MissingAttribute, Element.Line, TEXT("a world or component joint_space needs joint_target"), Node.Id);
			}
			ReadBool(Element, TEXT("allow_stretch"), false, Node.bAllowStretch, Node.Id);
			ReadBool(Element, TEXT("take_rotation"), false, Node.bTakeRotation, Node.Id);
			break;
		}
		case EAniMantisNodeKind::AimWeapon:
		{
			NeededText(TEXT("source"), Raw.A);
			if (const FString* Bone = Require(Element, TEXT("bone"), Node.Id))
			{
				Node.Name = FName(**Bone);
			}
			if (!Element.FindAttribute(TEXT("target")))
			{
				Report(EAniMantisDiagnosticCode::MissingAttribute, Element.Line, TEXT("aim_weapon needs a target"), Node.Id);
			}
			if (!Element.FindAttribute(TEXT("axis")))
			{
				Report(EAniMantisDiagnosticCode::MissingAttribute, Element.Line, TEXT("aim_weapon needs the bore's axis"), Node.Id);
			}
			Optional(TEXT("target"), Raw.Effector);
			Optional(TEXT("muzzle"), Raw.JointTarget);
			Optional(TEXT("axis"), Raw.AimAxis);
			Optional(TEXT("up"), Raw.AimUp);
			Optional(TEXT("pivot"), Raw.AimPivot);
			Optional(TEXT("kick_location"), Raw.AimKickLocation);
			Optional(TEXT("kick_rotation"), Raw.AimKickRotation);
			Optional(TEXT("chain_share"), Raw.AimChainShare);
			Optional(TEXT("roll"), Raw.AimRoll);
			Node.EffectorSpace = EAniMantisSpace::World;
			ReadSpace(Element, TEXT("target_space"), Node.EffectorSpace, Node.Id);
			if (Node.EffectorSpace == EAniMantisSpace::Bone)
			{
				Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("aim_weapon target_space is world or component"), Node.Id);
			}
			Node.Limit = 30.f;
			ReadFloatLiteral(Element, TEXT("limit"), 0.f, Node.Limit, Node.Id);
			if (const FString* ChainText = Element.FindAttribute(TEXT("chain")))
			{
				TArray<FString> Tokens;
				ChainText->ParseIntoArrayWS(Tokens);
				if (Tokens.IsEmpty())
				{
					Report(EAniMantisDiagnosticCode::EmptyList, Element.Line, TEXT("'chain' names no bone"), Node.Id);
				}
				for (const FString& Token : Tokens)
				{
					Node.Bones.Add(FName(*Token));
				}
			}
			break;
		}
		case EAniMantisNodeKind::SteadyBone:
		{
			NeededText(TEXT("source"), Raw.A);
			if (const FString* Bone = Require(Element, TEXT("bone"), Node.Id))
			{
				Node.Name = FName(**Bone);
			}
			Optional(TEXT("amount"), Raw.SteadyAmount);
			Optional(TEXT("side_amount"), Raw.SteadySide);
			Optional(TEXT("height"), Raw.SteadyHeight);
			Optional(TEXT("height_alpha"), Raw.SteadyHeightAlpha);
			if (Element.FindAttribute(TEXT("height_alpha")) && !Element.FindAttribute(TEXT("height")))
			{
				Report(EAniMantisDiagnosticCode::MissingAttribute, Element.Line, TEXT("steady_bone height_alpha needs a height"), Node.Id);
			}
			ReadFloatLiteral(Element, TEXT("half_life"), 0.f, Node.SteadyHalfLife, Node.Id);
			ReadFloatLiteral(Element, TEXT("range"), 0.f, Node.SteadyRange, Node.Id);
			break;
		}
		case EAniMantisNodeKind::ModifyBone:
		{
			NeededText(TEXT("source"), Raw.A);
			if (const FString* Bone = Require(Element, TEXT("bone"), Node.Id))
			{
				Node.Name = FName(**Bone);
			}
			Optional(TEXT("translation"), Raw.Effector);
			Optional(TEXT("rotation"), Raw.JointTarget);
			if (const FString* ScaleText = Element.FindAttribute(TEXT("scale")))
			{
				TArray<FString> Parts;
				ScaleText->ParseIntoArrayWS(Parts);
				Node.bScale = Parts.Num() == 3 && ParseFloatStrict(Parts[0], Node.Scale.X) && ParseFloatStrict(Parts[1], Node.Scale.Y)
					&& ParseFloatStrict(Parts[2], Node.Scale.Z);
				if (!Node.bScale)
				{
					Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line, TEXT("modify_bone scale is three numbers: x y z"), Node.Id);
				}
			}
			if (!Raw.Effector.bPresent && !Raw.JointTarget.bPresent && !Element.FindAttribute(TEXT("scale")))
			{
				Report(EAniMantisDiagnosticCode::MissingAttribute, Element.Line, TEXT("modify_bone needs translation, rotation or scale"), Node.Id);
			}
			Node.EffectorSpace = EAniMantisSpace::Bone;
			ReadSpace(Element, TEXT("space"), Node.EffectorSpace, Node.Id);
			if (const FString* Mode = Element.FindAttribute(TEXT("mode")))
			{
				if (Is(*Mode, TEXT("replace")))
				{
					Node.bReplace = true;
				}
				else if (!Is(*Mode, TEXT("additive")))
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("modify_bone mode is additive or replace"), Node.Id);
				}
			}
			break;
		}
		case EAniMantisNodeKind::CopyBone:
		{
			NeededText(TEXT("source"), Raw.A);
			if (const FString* Bone = Require(Element, TEXT("bone"), Node.Id))
			{
				Node.Name = FName(**Bone);
			}
			if (const FString* From = Require(Element, TEXT("from"), Node.Id))
			{
				Node.EffectorBone = FName(**From);
			}
			break;
		}
		case EAniMantisNodeKind::ClipPlayer:
		{
			// The clip list resolves with the resources (ExtraResources); Raw.Asset carries it until then.
			NeededText(TEXT("clips"), Raw.Asset);
			Optional(TEXT("pick"), Raw.X);
			Optional(TEXT("target"), Raw.Y);
			Optional(TEXT("advance"), Raw.Alpha);
			Optional(TEXT("speed"), Raw.Speed);
			Optional(TEXT("play_rate"), Raw.PlayRate);
			Node.bClipTarget = Raw.Y.bPresent;
			Node.bClipAdvance = Raw.Alpha.bPresent;
			Node.bClipSpeed = Raw.Speed.bPresent;
			if (Node.bClipSpeed && (Node.bClipTarget || Node.bClipAdvance))
			{
				Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("clip_player matches speed or distance, not both"), Node.Id);
			}
			ReadBool(Element, TEXT("loop"), false, Node.bLoop, Node.Id);
			ReadBool(Element, TEXT("repick"), false, Node.bRepick, Node.Id);
			ReadFloatLiteral(Element, TEXT("repick_blend"), 0.f, Node.RepickBlend, Node.Id);
			Optional(TEXT("start"), Raw.StartAt);
			if (const FString* Clamp = Element.FindAttribute(TEXT("play_rate_clamp")))
			{
				TArray<FString> Parts;
				Clamp->ParseIntoArrayWS(Parts);
				if (Parts.Num() != 2 || !ParseFloatStrict(Parts[0], Node.PlayRateClamp.X) || !ParseFloatStrict(Parts[1], Node.PlayRateClamp.Y)
					|| Node.PlayRateClamp.X < 0.f || Node.PlayRateClamp.X >= Node.PlayRateClamp.Y)
				{
					Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line, TEXT("play_rate_clamp is two numbers: min max (0 <= min < max)"), Node.Id);
				}
			}
			Node.Name = FName(TEXT("Distance"));
			if (const FString* Curve = Element.FindAttribute(TEXT("curve")))
			{
				Node.Name = FName(**Curve);
			}
			if (const FString* Sync = Element.FindAttribute(TEXT("sync")))
			{
				Node.SyncGroup = FName(**Sync);
			}
			ReadSyncRole(Element, Node);
			break;
		}
		case EAniMantisNodeKind::HandIKRetarget:
		{
			NeededText(TEXT("source"), Raw.A);
			auto Pair = [&](const TCHAR* Name)
			{
				TArray<FString> Parts;
				if (const FString* Text = Require(Element, Name, Node.Id))
				{
					Text->ParseIntoArrayWS(Parts);
					if (Parts.Num() != 2)
					{
						Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, FString::Printf(TEXT("%s is two bones: right left"), Name), Node.Id);
					}
				}
				for (int32 Index = 0; Index < 2; ++Index)
				{
					Node.SecondaryBones.Add(Parts.IsValidIndex(Index) ? FName(*Parts[Index]) : NAME_None);
				}
			};
			Pair(TEXT("fk"));
			Pair(TEXT("ik"));
			if (const FString* Move = Require(Element, TEXT("move"), Node.Id))
			{
				TArray<FString> Tokens;
				Move->ParseIntoArrayWS(Tokens);
				if (Tokens.IsEmpty())
				{
					Report(EAniMantisDiagnosticCode::EmptyList, Element.Line, TEXT("'move' names no bone"), Node.Id);
				}
				for (const FString& Token : Tokens)
				{
					Node.Bones.Add(FName(*Token));
				}
			}
			Node.X.Literal = 0.5f;
			Optional(TEXT("fk_weight"), Raw.X);
			break;
		}
		case EAniMantisNodeKind::LegIK:
		{
			NeededText(TEXT("source"), Raw.A);
			ReadCount(Element, TEXT("lod"), Node.LodThreshold, Node.Id);
			const FString* FeetText = Element.FindAttribute(TEXT("feet"));
			TArray<FString> Feet;
			(FeetText ? *FeetText : FString(TEXT("ik_foot_l,foot_l ik_foot_r,foot_r"))).ParseIntoArrayWS(Feet);
			for (const FString& Foot : Feet)
			{
				TArray<FString> Parts;
				Foot.ParseIntoArray(Parts, TEXT(","));
				if (Parts.Num() != 2)
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("each leg_ik foot is ik,fk"), Node.Id);
					break;
				}
				Node.SecondaryBones.Add(FName(*Parts[0]));
				Node.SecondaryBones.Add(FName(*Parts[1]));
			}
			if (Feet.IsEmpty())
			{
				Report(EAniMantisDiagnosticCode::EmptyList, Element.Line, TEXT("'feet' names no foot"), Node.Id);
			}
			break;
		}
		case EAniMantisNodeKind::FootPlacement:
		{
			// Foot locking (stock FAnimNode_FootPlacement): a planted foot stays where it is while the body moves on
			// (an offset root turning faster than the clip steps), until it is too far or too twisted. Mannequin defaults.
			NeededText(TEXT("source"), Raw.A);
			ReadFloatLiteral(Element, TEXT("speed_threshold"), 0.f, Node.FootSpeedThreshold, Node.Id);
			ReadFloatLiteral(Element, TEXT("unplant_radius"), 0.f, Node.FootUnplantRadius, Node.Id);
			ReadFloatLiteral(Element, TEXT("unplant_angle"), 0.f, Node.FootUnplantAngle, Node.Id);
			ReadFloatLiteral(Element, TEXT("replant_radius"), 0.f, Node.FootReplantRadius, Node.Id);
			ReadFloatLiteral(Element, TEXT("replant_angle"), 0.f, Node.FootReplantAngle, Node.Id);
			ReadFloatLiteral(Element, TEXT("unalign_speed"), 0.f, Node.FootUnalignSpeed, Node.Id);
			ReadFloatLiteral(Element, TEXT("unplant_stiffness"), 0.f, Node.FootUnplantStiffness, Node.Id);
			ReadFloatLiteral(Element, TEXT("pelvis_max_offset"), 0.f, Node.FootPelvisMaxOffset, Node.Id);
			ReadFloatLiteral(Element, TEXT("pelvis_stiffness"), 0.f, Node.FootPelvisStiffness, Node.Id);
			ReadFloatLiteral(Element, TEXT("max_penetration"), 0.f, Node.FootMaxPenetration, Node.Id);
			// The settings while `stops` is on.
			ReadFloatLiteral(Element, TEXT("stop_unplant_radius"), 0.f, Node.FootStopUnplantRadius, Node.Id);
			ReadFloatLiteral(Element, TEXT("stop_replant_radius"), 0.f, Node.FootStopReplantRadius, Node.Id);
			ReadFloatLiteral(Element, TEXT("stop_unplant_stiffness"), 0.f, Node.FootStopUnplantStiffness, Node.Id);
			Node.FootStops.Literal = 0.f;
			Optional(TEXT("stops"), Raw.FootStops);
			if (const FString* Curves = Element.FindAttribute(TEXT("contact_curves")))
			{
				TArray<FString> Names;
				Curves->ParseIntoArrayWS(Names);
				for (const FString& Name : Names)
				{
					Node.FootContactCurves.Add(FName(*Name));
				}
			}
			ReadBool(Element, TEXT("traces"), false, Node.bWorldGeometry, Node.Id);
			ReadCount(Element, TEXT("lod"), Node.LodThreshold, Node.Id);
			// alpha: off during montages that own their contacts (traversal).
			Node.Alpha.Literal = 1.f;
			Optional(TEXT("alpha"), Raw.Alpha);
			auto Tokens = [&Element](const TCHAR* Attribute, const TCHAR* Default)
			{
				const FString* Text = Element.FindAttribute(Attribute);
				TArray<FString> Out;
				(Text ? *Text : FString(Default)).ParseIntoArrayWS(Out);
				return Out;
			};
			const TArray<FString> Root = Tokens(TEXT("foot_root"), TEXT("ik_foot_root"));
			const TArray<FString> Pelvis = Tokens(TEXT("pelvis"), TEXT("pelvis"));
			if (Root.Num() != 1 || Pelvis.Num() != 1)
			{
				Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'foot_root' and 'pelvis' name one bone each"), Node.Id);
				break;
			}
			Node.Name = FName(*Root[0]);
			Node.Bones.Add(FName(*Pelvis[0]));
			for (const FString& Leg : Tokens(TEXT("feet"), TEXT("foot_l,ball_l,ik_foot_l foot_r,ball_r,ik_foot_r")))
			{
				TArray<FString> Parts;
				Leg.ParseIntoArray(Parts, TEXT(","));
				if (Parts.Num() != 3)
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("each foot_placement foot is fk,ball,ik"), Node.Id);
					break;
				}
				for (const FString& Part : Parts)
				{
					Node.SecondaryBones.Add(FName(*Part));
				}
			}
			if (Node.SecondaryBones.IsEmpty())
			{
				Report(EAniMantisDiagnosticCode::EmptyList, Element.Line, TEXT("'feet' names no foot"), Node.Id);
			}
			break;
		}
		case EAniMantisNodeKind::StrideWarp:
		case EAniMantisNodeKind::OrientationWarp:
		{
			// Defaults: the UE5 mannequin's bone names.
			if (const FString* Forward = Element.FindAttribute(TEXT("forward")))
			{
				static const TCHAR* const Axes[] = {TEXT("y"), TEXT("x"), TEXT("-y"), TEXT("-x")};
				int32 Found = INDEX_NONE;
				for (int32 Axis = 0; Axis < 4; ++Axis)
				{
					Found = Is(*Forward, Axes[Axis]) ? Axis : Found;
				}
				if (Found == INDEX_NONE)
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'forward' must be y, x, -y or -x"), Node.Id);
				}
				else
				{
					Node.ForwardAxis = static_cast<uint8>(Found);
				}
			}
			const bool bStride = Node.Kind == EAniMantisNodeKind::StrideWarp;
			NeededText(TEXT("source"), Raw.A);
			// The warp's alpha: ramps stride warping in; default 1.
			Node.Alpha.Literal = 1.f;
			Optional(TEXT("alpha"), Raw.Alpha);
			if (!bStride)
			{
				// MinRootMotionSpeedThreshold and DistributedBoneOrientationAlpha; absent: the stock defaults.
				ReadFloatLiteral(Element, TEXT("min_speed"), 0.f, Node.WarpMinSpeed, Node.Id);
				ReadFloatLiteral(Element, TEXT("distributed_alpha"), 0.f, Node.WarpDistributedAlpha, Node.Id);
				// interp: a number (RotationInterpSpeed) or an input.
				if (const FString* Interp = Element.FindAttribute(TEXT("interp")); Interp && !LooksNumeric(*Interp))
				{
					Optional(TEXT("interp"), Raw.WarpInterp);
				}
				else
				{
					ReadFloatLiteral(Element, TEXT("interp"), 0.f, Node.WarpInterp, Node.Id);
				}
			}
			if (bStride)
			{
				// The stride scale's clamp and smoothing (the stock StrideScaleModifier): without them a capsule far
				// faster or slower than the clip's root motion stretches or folds the legs in a frame.
				ReadFloatLiteral(Element, TEXT("scale_min"), 0.f, Node.StrideScaleMin, Node.Id);
				ReadFloatLiteral(Element, TEXT("scale_max"), 0.f, Node.StrideScaleMax, Node.Id);
				ReadFloatLiteral(Element, TEXT("scale_interp"), 0.f, Node.StrideScaleInterp, Node.Id);
				if (Node.StrideScaleMax > 0.f && Node.StrideScaleMax < Node.StrideScaleMin)
				{
					Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line, TEXT("'scale_max' is below 'scale_min'"), Node.Id);
				}
			}
			ReadCount(Element, TEXT("lod"), Node.LodThreshold, Node.Id);
			if (const FString* Mode = Element.FindAttribute(TEXT("mode")))
			{
				if (Is(*Mode, TEXT("graph")))
				{
					Node.bGraphMode = true;
				}
				else if (!Is(*Mode, TEXT("manual")))
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'mode' must be manual or graph"), Node.Id);
				}
			}
			// stride_warp: manual = 'scale' (StrideScale), graph = 'speed' (LocomotionSpeed against root motion).
			// orientation_warp: 'angle' = OrientationAngle (manual) or LocomotionAngle (graph).
			const TCHAR* Driver = !bStride ? TEXT("angle") : Node.bGraphMode ? TEXT("speed") : TEXT("scale");
			const TCHAR* Unused = !bStride ? nullptr : Node.bGraphMode ? TEXT("scale") : TEXT("speed");
			if (Unused && Element.FindAttribute(Unused))
			{
				Report(EAniMantisDiagnosticCode::UnknownAttribute, Element.Line, FString::Printf(TEXT("'%s' does not apply in this mode"), Unused), Node.Id);
			}
			Needed(Driver, Raw.X);
			const int32 ErrorsBeforeBones = Errors;
			auto Names = [&Element](const TCHAR* Attribute, const TCHAR* Default)
			{
				const FString* Text = Element.FindAttribute(Attribute);
				TArray<FString> Tokens;
				(Text ? *Text : FString(Default)).ParseIntoArrayWS(Tokens);
				return Tokens;
			};
			const TArray<FString> RootTokens = Names(TEXT("foot_root"), TEXT("ik_foot_root"));
			Node.Name = RootTokens.Num() == 1 ? FName(*RootTokens[0]) : NAME_None;
			for (const FString& Token : Names(bStride ? TEXT("pelvis") : TEXT("spine"), bStride ? TEXT("pelvis") : TEXT("spine_01 spine_02 spine_03")))
			{
				Node.Bones.Add(FName(*Token));
			}
			for (const FString& Token : Names(TEXT("feet"), bStride ? TEXT("ik_foot_l,foot_l,thigh_l ik_foot_r,foot_r,thigh_r") : TEXT("ik_foot_l ik_foot_r")))
			{
				TArray<FString> Parts;
				Token.ParseIntoArray(Parts, TEXT(","));
				if (Parts.Num() != (bStride ? 3 : 1))
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, bStride ? TEXT("each stride foot is ik,fk,thigh") : TEXT("'feet' lists IK foot bones"), Node.Id);
					break;
				}
				for (const FString& Part : Parts)
				{
					Node.SecondaryBones.Add(FName(*Part));
				}
			}
			if (Errors == ErrorsBeforeBones && (Node.Name.IsNone() || Node.Bones.IsEmpty() || Node.SecondaryBones.IsEmpty() || (bStride && Node.Bones.Num() != 1)))
			{
				Report(EAniMantisDiagnosticCode::EmptyList, Element.Line, TEXT("warping needs one foot root, its pelvis or spine bones, and feet"), Node.Id);
			}
			break;
		}
		case EAniMantisNodeKind::BlendStack:
		{
			// The game hands it its clips (no databases); the history, trajectory and offset root as motion_matching's.
			if (const FString* Table = Element.FindAttribute(TEXT("mirror_table")))
			{
				Raw.Asset = *Table;
			}
			Optional(TEXT("play_rate"), Raw.PlayRate);
			ReadCount(Element, TEXT("max_blends"), Node.BlendStackMaxBlends, Node.Id, AniMantisLimits::MaxBlendStackBlends);
			ReadFloatLiteral(Element, TEXT("prediction_interval"), 0.001f, Node.PredictionInterval, Node.Id);
			ReadFloatLiteral(Element, TEXT("controller_yaw_rate"), -1.f, Node.ControllerYawRate, Node.Id);
			ReadCount(Element, TEXT("prediction_samples"), Node.PredictionSamples, Node.Id, AniMantisLimits::MaxTrajectorySamples);
			ReadCount(Element, TEXT("history_samples"), Node.HistorySamples, Node.Id, AniMantisLimits::MaxTrajectorySamples);
			if (Node.PredictionSamples < 2 || Node.HistorySamples < 2)
			{
				Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line, TEXT("trajectory sample counts must be at least 2"), Node.Id);
			}
			if (const FString* Option = Element.FindAttribute(TEXT("blend_option")))
			{
				const TPair<const TCHAR*, EAlphaBlendOption> Options[] = {{TEXT("linear"), EAlphaBlendOption::Linear},
					{TEXT("quadratic_in_out"), EAlphaBlendOption::QuadraticInOut}, {TEXT("cubic_in_out"), EAlphaBlendOption::CubicInOut},
					{TEXT("hermite_cubic"), EAlphaBlendOption::HermiteCubic}, {TEXT("sinusoidal"), EAlphaBlendOption::Sinusoidal}};
				const TPair<const TCHAR*, EAlphaBlendOption>* Found = Algo::FindByPredicate(Options, [Option](const TPair<const TCHAR*, EAlphaBlendOption>& Each) { return Is(*Option, Each.Key); });
				if (Found)
				{
					Node.BlendStackOption = static_cast<uint8>(Found->Value);
				}
				else
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'blend_option' must be linear, quadratic_in_out, cubic_in_out, hermite_cubic or sinusoidal"), Node.Id);
				}
			}
			ReadFloatLiteral(Element, TEXT("blend_override"), 0.f, Node.BlendOverrideTime, Node.Id);
			ReadClipGraph(Element, Node, Raw);
			ReadFloatLiteral(Element, TEXT("blend_depth_multiplier"), 0.f, Node.BlendDepthMultiplier, Node.Id);
			// The pose history's bones, curves and sampling interval.
			for (const TPair<const TCHAR*, TArray<FName>*> List : {TPair<const TCHAR*, TArray<FName>*>(TEXT("history_bones"), &Node.HistoryBones),
				TPair<const TCHAR*, TArray<FName>*>(TEXT("history_curves"), &Node.HistoryCurves)})
			{
				if (const FString* Text = Element.FindAttribute(List.Key))
				{
					TArray<FString> Names;
					Text->ParseIntoArrayWS(Names);
					for (const FString& Name : Names)
					{
						List.Value->Add(FName(*Name));
					}
				}
			}
			if (Element.FindAttribute(TEXT("history_interval")))
			{
				Node.HistoryInterval = 0.f;
				ReadFloatLiteral(Element, TEXT("history_interval"), 0.f, Node.HistoryInterval, Node.Id);
			}
			// Offset root under the pose history: see FAniMantisNodeDesc::bOffsetRoot.
			ReadBool(Element, TEXT("offset_root"), false, Node.bOffsetRoot, Node.Id);
			ReadFloatLiteral(Element, TEXT("offset_root_half_life"), 0.f, Node.OffsetRootHalfLife, Node.Id);
			// offset_root_mode: interpolate (default: not held, the offset decays by its half-life) or accumulate (it
			// never decays; only the clips, steered by clip_steer, turn the root). Stored as a negative half-life.
			if (const FString* Mode = Element.FindAttribute(TEXT("offset_root_mode")))
			{
				if (Is(*Mode, TEXT("accumulate")))
				{
					Node.OffsetRootHalfLife = -1.f;
				}
				else if (!Is(*Mode, TEXT("interpolate")))
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'offset_root_mode' must be interpolate or accumulate"), Node.Id);
				}
				if (Is(*Mode, TEXT("accumulate")) && Element.FindAttribute(TEXT("offset_root_half_life")))
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("offset_root_mode accumulate has no offset_root_half_life"), Node.Id);
				}
			}
			ReadFloatLiteral(Element, TEXT("offset_root_hold_half_life"), 0.f, Node.OffsetRootHoldHalfLife, Node.Id);
			ReadFloatLiteral(Element, TEXT("offset_root_max"), 0.f, Node.OffsetRootMaxYaw, Node.Id);
			ReadFloatLiteral(Element, TEXT("offset_root_translation_half_life"), 0.f, Node.OffsetRootTranslationHalfLife, Node.Id);
			ReadFloatLiteral(Element, TEXT("offset_root_translation_hold_half_life"), 0.f, Node.OffsetRootTranslationHoldHalfLife, Node.Id);
			ReadFloatLiteral(Element, TEXT("offset_root_max_translation"), 0.f, Node.OffsetRootMaxTranslation, Node.Id);
			Node.OffsetRootMaxYaw = FMath::Min(Node.OffsetRootMaxYaw, 180.f);
			Node.Alpha.Literal = 0.f;
			Optional(TEXT("offset_root_hold"), Raw.Alpha);
			Optional(TEXT("offset_root_release"), Raw.Y);
			if (!Node.bOffsetRoot && (Element.FindAttribute(TEXT("offset_root_hold")) || Element.FindAttribute(TEXT("offset_root_half_life"))
				|| Element.FindAttribute(TEXT("offset_root_mode"))
				|| Element.FindAttribute(TEXT("offset_root_hold_half_life")) || Element.FindAttribute(TEXT("offset_root_max"))
				|| Element.FindAttribute(TEXT("offset_root_translation_half_life")) || Element.FindAttribute(TEXT("offset_root_translation_hold_half_life"))
				|| Element.FindAttribute(TEXT("offset_root_max_translation"))))
			{
				Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line, TEXT("offset_root_* attributes need offset_root: true"), Node.Id);
			}
			// Where the trajectory comes from (M3): the stock generation from the character movement, or the prediction
			// along the navigation path. A trajectory input (a game's own predictor) is not implemented yet.
			if (const FString* Trajectory = Element.FindAttribute(TEXT("trajectory")))
			{
				if (Is(*Trajectory, TEXT("movement")))
				{
					Node.Trajectory = EAniMantisTrajectorySource::Movement;
				}
				else if (Is(*Trajectory, TEXT("path")))
				{
					Node.Trajectory = EAniMantisTrajectorySource::Path;
				}
				else if (Is(*Trajectory, TEXT("host")))
				{
					Node.Trajectory = EAniMantisTrajectorySource::Host;
				}
				else
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line,
						TEXT("'trajectory' must be movement, path or host (host: the game's own trajectory through UAniMantisGraphComponent::SetHostTrajectory)"), Node.Id);
				}
			}
			break;
		}
		case EAniMantisNodeKind::MotionMatching:
		{
			if (const FString* DatabaseText = Require(Element, TEXT("database"), Node.Id))
			{
				// `A B; C D`: database sets separated by ';' (database_input picks a set); without ';' each database
				// is a set of its own, as before.
				TArray<FString> Sets;
				DatabaseText->ParseIntoArray(Sets, TEXT(";"), false);
				for (const FString& Set : Sets)
				{
					TArray<FString> Names;
					Set.ParseIntoArrayWS(Names);
					if (Names.IsEmpty() && Sets.Num() > 1)
					{
						Report(EAniMantisDiagnosticCode::EmptyList, Element.Line, TEXT("'database' has an empty set between ';'"), Node.Id);
					}
					Raw.Databases.Append(Names);
					if (Sets.Num() > 1)
					{
						Node.DatabaseSetEnds.Add(Raw.Databases.Num());
					}
				}
				if (Raw.Databases.IsEmpty())
				{
					Report(EAniMantisDiagnosticCode::EmptyList, Element.Line, TEXT("'database' names no pose database"), Node.Id);
				}
			}
			Optional(TEXT("database_input"), Raw.X);
			// database_mask="A B": any combination of databases, 24 per input (see FAniMantisNodeDesc::DatabaseMask).
			if (const FString* MaskText = Element.FindAttribute(TEXT("database_mask")))
			{
				TArray<FString> Names;
				MaskText->ParseIntoArrayWS(Names);
				for (const FString& Name : Names)
				{
					Raw.Mask.Add({true, Name});
				}
				if (Names.IsEmpty())
				{
					Report(EAniMantisDiagnosticCode::EmptyList, Element.Line, TEXT("'database_mask' names no input"), Node.Id);
				}
				else if (Raw.X.bPresent || !Node.DatabaseSetEnds.IsEmpty())
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'database_mask' replaces database_input and database sets (';')"), Node.Id);
				}
				else if (Raw.Databases.Num() > Names.Num() * 24)
				{
					Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line, FString::Printf(TEXT("'database_mask' covers 24 databases per input: %d databases need %d inputs"),
						Raw.Databases.Num(), (Raw.Databases.Num() + 23) / 24), Node.Id);
				}
			}
			Optional(TEXT("interrupt"), Raw.Interrupt);
			if (Raw.Interrupt.bPresent && Raw.Mask.IsEmpty())
			{
				Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'interrupt' needs database_mask"), Node.Id);
			}
			// blend: seconds, or an input read every update.
			if (const FString* BlendText = Element.FindAttribute(TEXT("blend")); BlendText && !LooksNumeric(*BlendText))
			{
				Optional(TEXT("blend"), Raw.Blend);
			}
			else
			{
				ReadFloatLiteral(Element, TEXT("blend"), 0.f, Node.BlendTime, Node.Id);
			}
			ReadFloatLiteral(Element, TEXT("prediction_interval"), 0.001f, Node.PredictionInterval, Node.Id);
			ReadFloatLiteral(Element, TEXT("controller_yaw_rate"), -1.f, Node.ControllerYawRate, Node.Id);
			ReadCount(Element, TEXT("prediction_samples"), Node.PredictionSamples, Node.Id, AniMantisLimits::MaxTrajectorySamples);
			ReadCount(Element, TEXT("history_samples"), Node.HistorySamples, Node.Id, AniMantisLimits::MaxTrajectorySamples);
			if (Node.PredictionSamples < 2 || Node.HistorySamples < 2)
			{
				Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line, TEXT("trajectory sample counts must be at least 2"), Node.Id);
			}
			// The stock matcher's settings (FAnimNode_MotionMatching).
			ReadInterval(Element, TEXT("pose_jump"), false, -1000.f, 1000.f, Node.PoseJumpWindow, Node.Id);
			ReadInterval(Element, TEXT("play_rate"), true, 0.2f, 3.f, Node.PlayRateRange, Node.Id);
			ReadFloatLiteral(Element, TEXT("reselect_history"), 0.f, Node.ReselectHistory, Node.Id);
			ReadFloatLiteral(Element, TEXT("throttle"), 0.f, Node.SearchThrottle, Node.Id);
			ReadBool(Element, TEXT("inertial"), false, Node.bInertialBlend, Node.Id);
			ReadBool(Element, TEXT("reset_on_relevant"), true, Node.bResetOnRelevant, Node.Id);
			if (const FString* Profile = Element.FindAttribute(TEXT("blend_profile")))
			{
				if (Profile->IsEmpty() || Profile->Len() > Limits.MaxIdLength || HasWhitespaceOrComma(*Profile))
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'blend_profile' must be a blend profile name of the skeleton"), Node.Id);
				}
				else
				{
					Node.MatchBlendProfile = FName(**Profile);
				}
			}
			Optional(TEXT("search"), Raw.Search);
			// set_blend="1,2,3>0=0.5; *>13=0.15": the blend when the database set changes (from > to = seconds; * any).
			if (const FString* SetBlendText = Element.FindAttribute(TEXT("set_blend")))
			{
				TArray<FString> Rules;
				SetBlendText->ParseIntoArray(Rules, TEXT(";"), true);
				for (const FString& RuleText : Rules)
				{
					FString Sets, SecondsText, FromText, ToText;
					float Seconds = 0.f;
					const bool bParts = RuleText.Split(TEXT("="), &Sets, &SecondsText) && Sets.Split(TEXT(">"), &FromText, &ToText)
						&& ParseFloatStrict(SecondsText.TrimStartAndEnd(), Seconds) && Seconds >= 0.f;
					FAniMantisNodeDesc::FSetBlend& Rule = Node.SetBlends.AddDefaulted_GetRef();
					Rule.Seconds = Seconds;
					bool bSets = bParts;
					for (const TPair<FString*, TArray<int32>*> Side : {TPair<FString*, TArray<int32>*>(&FromText, &Rule.From), TPair<FString*, TArray<int32>*>(&ToText, &Rule.To)})
					{
						const FString Trimmed = Side.Key->TrimStartAndEnd();
						if (Trimmed == TEXT("*"))
						{
							continue;
						}
						TArray<FString> Numbers;
						Trimmed.ParseIntoArray(Numbers, TEXT(","), true);
						for (const FString& Number : Numbers)
						{
							int32 Set = 0;
							bSets &= LexTryParseString(Set, *Number.TrimStartAndEnd()) && Set >= 0;
							Side.Value->Add(Set);
						}
						bSets &= !Numbers.IsEmpty();
					}
					if (!bSets)
					{
						Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line,
							TEXT("'set_blend' rules are from>to=seconds (sets: numbers separated by ',' or *), separated by ';'"), Node.Id);
						break;
					}
				}
			}
			if (const FString* Option = Element.FindAttribute(TEXT("blend_option")))
			{
				const TPair<const TCHAR*, EAlphaBlendOption> Options[] = {{TEXT("linear"), EAlphaBlendOption::Linear},
					{TEXT("quadratic_in_out"), EAlphaBlendOption::QuadraticInOut}, {TEXT("cubic_in_out"), EAlphaBlendOption::CubicInOut},
					{TEXT("hermite_cubic"), EAlphaBlendOption::HermiteCubic}, {TEXT("sinusoidal"), EAlphaBlendOption::Sinusoidal}};
				const TPair<const TCHAR*, EAlphaBlendOption>* Found = Algo::FindByPredicate(Options, [Option](const TPair<const TCHAR*, EAlphaBlendOption>& Each) { return Is(*Option, Each.Key); });
				if (Found)
				{
					Node.BlendStackOption = static_cast<uint8>(Found->Value);
				}
				else
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'blend_option' must be linear, quadratic_in_out, cubic_in_out, hermite_cubic or sinusoidal"), Node.Id);
				}
			}
			ReadFloatLiteral(Element, TEXT("blend_override"), 0.f, Node.BlendOverrideTime, Node.Id);
			ReadClipGraph(Element, Node, Raw);
			ReadFloatLiteral(Element, TEXT("blend_depth_multiplier"), 0.f, Node.BlendDepthMultiplier, Node.Id);
			// The pose history's bones, curves and sampling interval.
			for (const TPair<const TCHAR*, TArray<FName>*> List : {TPair<const TCHAR*, TArray<FName>*>(TEXT("history_bones"), &Node.HistoryBones),
				TPair<const TCHAR*, TArray<FName>*>(TEXT("history_curves"), &Node.HistoryCurves)})
			{
				if (const FString* Text = Element.FindAttribute(List.Key))
				{
					TArray<FString> Names;
					Text->ParseIntoArrayWS(Names);
					for (const FString& Name : Names)
					{
						List.Value->Add(FName(*Name));
					}
				}
			}
			if (Element.FindAttribute(TEXT("history_interval")))
			{
				Node.HistoryInterval = 0.f;
				ReadFloatLiteral(Element, TEXT("history_interval"), 0.f, Node.HistoryInterval, Node.Id);
			}
			// Offset root under the pose history: see FAniMantisNodeDesc::bOffsetRoot.
			ReadBool(Element, TEXT("offset_root"), false, Node.bOffsetRoot, Node.Id);
			ReadFloatLiteral(Element, TEXT("offset_root_half_life"), 0.f, Node.OffsetRootHalfLife, Node.Id);
			// offset_root_mode: interpolate (default: not held, the offset decays by its half-life) or accumulate (it
			// never decays; only the clips, steered by clip_steer, turn the root). Stored as a negative half-life.
			if (const FString* Mode = Element.FindAttribute(TEXT("offset_root_mode")))
			{
				if (Is(*Mode, TEXT("accumulate")))
				{
					Node.OffsetRootHalfLife = -1.f;
				}
				else if (!Is(*Mode, TEXT("interpolate")))
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'offset_root_mode' must be interpolate or accumulate"), Node.Id);
				}
				if (Is(*Mode, TEXT("accumulate")) && Element.FindAttribute(TEXT("offset_root_half_life")))
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("offset_root_mode accumulate has no offset_root_half_life"), Node.Id);
				}
			}
			ReadFloatLiteral(Element, TEXT("offset_root_hold_half_life"), 0.f, Node.OffsetRootHoldHalfLife, Node.Id);
			ReadFloatLiteral(Element, TEXT("offset_root_max"), 0.f, Node.OffsetRootMaxYaw, Node.Id);
			ReadFloatLiteral(Element, TEXT("offset_root_translation_half_life"), 0.f, Node.OffsetRootTranslationHalfLife, Node.Id);
			ReadFloatLiteral(Element, TEXT("offset_root_translation_hold_half_life"), 0.f, Node.OffsetRootTranslationHoldHalfLife, Node.Id);
			ReadFloatLiteral(Element, TEXT("offset_root_max_translation"), 0.f, Node.OffsetRootMaxTranslation, Node.Id);
			Node.OffsetRootMaxYaw = FMath::Min(Node.OffsetRootMaxYaw, 180.f);
			Node.Alpha.Literal = 0.f;
			Optional(TEXT("offset_root_hold"), Raw.Alpha);
			Optional(TEXT("offset_root_release"), Raw.Y);
			if (!Node.bOffsetRoot && (Element.FindAttribute(TEXT("offset_root_hold")) || Element.FindAttribute(TEXT("offset_root_half_life"))
				|| Element.FindAttribute(TEXT("offset_root_mode"))
				|| Element.FindAttribute(TEXT("offset_root_hold_half_life")) || Element.FindAttribute(TEXT("offset_root_max"))
				|| Element.FindAttribute(TEXT("offset_root_translation_half_life")) || Element.FindAttribute(TEXT("offset_root_translation_hold_half_life"))
				|| Element.FindAttribute(TEXT("offset_root_max_translation"))))
			{
				Report(EAniMantisDiagnosticCode::InvalidNumber, Element.Line, TEXT("offset_root_* attributes need offset_root: true"), Node.Id);
			}
			// Where the trajectory comes from (M3): the stock generation from the character movement, or the prediction
			// along the navigation path. A trajectory input (a game's own predictor) is not implemented yet.
			if (const FString* Trajectory = Element.FindAttribute(TEXT("trajectory")))
			{
				if (Is(*Trajectory, TEXT("movement")))
				{
					Node.Trajectory = EAniMantisTrajectorySource::Movement;
				}
				else if (Is(*Trajectory, TEXT("path")))
				{
					Node.Trajectory = EAniMantisTrajectorySource::Path;
				}
				else if (Is(*Trajectory, TEXT("host")))
				{
					Node.Trajectory = EAniMantisTrajectorySource::Host;
				}
				else
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line,
						TEXT("'trajectory' must be movement, path or host (host: the game's own trajectory through UAniMantisGraphComponent::SetHostTrajectory)"), Node.Id);
				}
			}
#if ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION == 7
			// UE 5.7's matcher decides to search before it knows its continuing pose, so it searches every update:
			// bShouldSearch and SearchThrottleTime have no effect there (5.6 and 5.8 honour them). A warning, not an
			// error: the graph runs, searching every update.
			if ((Raw.Search.bPresent && !Is(Raw.Search.Text, TEXT("true"))) || Node.SearchThrottle > 0.f)
			{
				Warn(EAniMantisDiagnosticCode::UnsupportedOnEngine, Element.Line,
					TEXT("motion_matching search / throttle have no effect on UE 5.7 (its matcher searches every update; 5.6 and 5.8 honour them)"), Node.Id);
			}
#endif
			{
				const bool bWarpAttributes = Element.FindAttribute(TEXT("warp")) || Element.FindAttribute(TEXT("warp_translation")) || Element.FindAttribute(TEXT("warp_rotation"));
#if ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION < 8
				if (bWarpAttributes)
				{
					// The matcher's own warping (bEnableWarp) arrived in UE 5.8.
					Report(EAniMantisDiagnosticCode::UnsupportedOnEngine, Element.Line, FString::Printf(TEXT("motion_matching warp needs UE 5.8 (this is %d.%d)"),
						ENGINE_MAJOR_VERSION, ENGINE_MINOR_VERSION), Node.Id);
				}
#else
				if (bWarpAttributes)
				{
					ReadBool(Element, TEXT("warp"), false, Node.bWarp, Node.Id);
					ReadUnitFloat(Element, TEXT("warp_translation"), Node.WarpTranslation, Node.Id);
					ReadUnitFloat(Element, TEXT("warp_rotation"), Node.WarpRotation, Node.Id);
				}
#endif
			}
			break;
		}
		case EAniMantisNodeKind::CopyPose:
			if (const FString* ComponentName = Element.FindAttribute(TEXT("component")))
			{
				if (ComponentName->IsEmpty() || ComponentName->Len() > Limits.MaxIdLength)
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'component' must be a component name"), Node.Id);
				}
				else
				{
					Node.Name = FName(**ComponentName);
				}
			}
			ReadBool(Element, TEXT("curves"), true, Node.bCopyCurves, Node.Id);
			break;
		case EAniMantisNodeKind::Retarget:
			NeededText(TEXT("retargeter"), Raw.Asset);
			if (const FString* ComponentName = Element.FindAttribute(TEXT("component")))
			{
				if (ComponentName->IsEmpty() || ComponentName->Len() > Limits.MaxIdLength)
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Element.Line, TEXT("'component' must be a component name"), Node.Id);
				}
				else
				{
					Node.Name = FName(**ComponentName);
				}
			}
			ReadCount(Element, TEXT("lod"), Node.LodThreshold, Node.Id);
			break;
		}

		if (Node.Kind == EAniMantisNodeKind::StateMachine)
		{
			CompileMachineChildren(Element, Raw, Node.Id);
		}
		else
		{
			ReportChildren(Element);
		}

		if (Errors == ErrorsBefore)
		{
			Def->Nodes.Add(Node);
			Scratch.Add(MoveTemp(Raw));
		}
	}

	void FBuilder::CompileMachineChildren(const FAniMantisXmlElement& Element, FNodeScratch& Raw, const FName NodeId)
	{
		for (const int32 ChildIndex : Element.Children)
		{
			const FAniMantisXmlElement& Child = Doc.Elements[ChildIndex];
			if (Is(Child.Name, TEXT("state")))
			{
				CheckAttributes(Child, {TEXT("id"), TEXT("pose")});
				FRawState State;
				State.Line = Child.Line;
				const FString* Id = Require(Child, TEXT("id"), NodeId);
				const FString* Pose = Require(Child, TEXT("pose"), NodeId);
				if (Id && Id->IsEmpty())
				{
					Report(EAniMantisDiagnosticCode::EmptyId, Child.Line, TEXT("state id is empty"), NodeId);
				}
				else if (Id && Id->Len() > Limits.MaxIdLength)
				{
					Report(EAniMantisDiagnosticCode::LimitIdLength, Child.Line,
						FString::Printf(TEXT("id is longer than %d characters"), Limits.MaxIdLength), NodeId);
				}
				// A conduit declared before it counts too (only the conduit side checked the other kind).
				else if (Id && (Raw.States.ContainsByPredicate([Id](const FRawState& Item) { return FName(*Item.Id) == FName(**Id); })
					|| Raw.Conduits.ContainsByPredicate([Id](const FRawState& Item) { return FName(*Item.Id) == FName(**Id); })))
				{
					Report(EAniMantisDiagnosticCode::DuplicateId, Child.Line, FString::Printf(TEXT("duplicate state '%s'"), **Id), NodeId);
				}
				else if (Id && Pose)
				{
					State.Id = *Id;
					State.Pose = *Pose;
					Raw.States.Add(State);
				}
				ReportChildren(Child);
			}
			else if (Is(Child.Name, TEXT("conduit")))
			{
				// A decision point: its transitions fold into the ones that lead to it.
				CheckAttributes(Child, {TEXT("id")});
				if (const FString* Id = Require(Child, TEXT("id"), NodeId))
				{
					const FName Name(**Id);
					if (Id->IsEmpty() || !IsNameable(*Id))
					{
						Report(EAniMantisDiagnosticCode::EmptyId, Child.Line, TEXT("conduit id is empty"), NodeId);
					}
					else if (Raw.States.ContainsByPredicate([Name](const FRawState& Item) { return FName(*Item.Id) == Name; })
						|| Raw.Conduits.ContainsByPredicate([Name](const FRawState& Item) { return FName(*Item.Id) == Name; }))
					{
						Report(EAniMantisDiagnosticCode::DuplicateId, Child.Line, FString::Printf(TEXT("duplicate state '%s'"), **Id), NodeId);
					}
					else
					{
						FRawState Conduit;
						Conduit.Id = *Id;
						Conduit.Line = Child.Line;
						Raw.Conduits.Add(Conduit);
					}
				}
				ReportChildren(Child);
			}
			else if (Is(Child.Name, TEXT("transition")))
			{
				CheckAttributes(Child, {TEXT("from"), TEXT("to"), TEXT("when"), TEXT("blend"), TEXT("mode"), TEXT("profile"), TEXT("curve")});
				const FString* From = Require(Child, TEXT("from"), NodeId);
				const FString* To = Require(Child, TEXT("to"), NodeId);
				const FString* When = Require(Child, TEXT("when"), NodeId);
				FRawTransition Transition;
				ReadFloatLiteral(Child, TEXT("blend"), 0.f, Transition.Blend, NodeId);
				if (const FString* Mode = Child.FindAttribute(TEXT("mode")))
				{
					if (Is(*Mode, TEXT("inertialize")))
					{
						Transition.bInertialize = true;
					}
					else if (!Is(*Mode, TEXT("crossfade")))
					{
						Report(EAniMantisDiagnosticCode::InvalidEnum, Child.Line, TEXT("'mode' must be crossfade or inertialize"), NodeId);
					}
				}
				if (const FString* Curve = Child.FindAttribute(TEXT("curve")))
				{
					// The crossfade's alpha curve (EAlphaBlendOption; an AnimBlueprint transition's BlendMode, HermiteCubic by
					// default there): linear starts and ends the blend at full speed, a visible kick in the bones' motion.
					const TPair<const TCHAR*, EAlphaBlendOption> Options[] = {{TEXT("linear"), EAlphaBlendOption::Linear},
						{TEXT("hermite_cubic"), EAlphaBlendOption::HermiteCubic}, {TEXT("sinusoidal"), EAlphaBlendOption::Sinusoidal},
						{TEXT("quadratic_in_out"), EAlphaBlendOption::QuadraticInOut}, {TEXT("cubic_in_out"), EAlphaBlendOption::CubicInOut}};
					const TPair<const TCHAR*, EAlphaBlendOption>* Found = Algo::FindByPredicate(Options, [Curve](const TPair<const TCHAR*, EAlphaBlendOption>& Each) { return Is(*Curve, Each.Key); });
					if (Found)
					{
						Transition.Curve = static_cast<uint8>(Found->Value);
					}
					else
					{
						Report(EAniMantisDiagnosticCode::InvalidEnum, Child.Line, TEXT("'curve' must be linear, hermite_cubic, sinusoidal, quadratic_in_out or cubic_in_out"), NodeId);
					}
				}
				if (const FString* Profile = Child.FindAttribute(TEXT("profile")))
				{
					if (Profile->IsEmpty() || Profile->Len() > Limits.MaxIdLength)
					{
						Report(EAniMantisDiagnosticCode::InvalidEnum, Child.Line, TEXT("'profile' must name a blend profile of the skeleton"), NodeId);
					}
					else
					{
						Transition.Profile = FName(**Profile);
					}
				}
				if (From && To && When)
				{
					Transition.From = *From;
					Transition.To = *To;
					Transition.When = *When;
					Transition.Line = Child.Line;
					Raw.Transitions.Add(Transition);
				}
				ReportChildren(Child);
			}
			else
			{
				ReportBadChild(Child);
			}
		}
		if (Raw.States.IsEmpty() && Errors == 0)
		{
			Report(EAniMantisDiagnosticCode::EmptyList, Element.Line, TEXT("<state_machine> has no states"), NodeId);
		}
	}

	void FBuilder::CompileRoot()
	{
		const FAniMantisXmlElement& Root = Doc.Elements[0];
		CheckAttributes(Root, {TEXT("version"), TEXT("conditions")});
		if (const FString* Dialect = Root.FindAttribute(TEXT("conditions")))
		{
			// Which condition compiler the graph's `when` texts are written for (e.g. "nlx"; "builtin" for none).
			ConditionDialect = FName(*Dialect->ToLower());
			TArray<const IAniMantisConditionCompiler*> Compilers;
			AniMantisConditionPrivate::SelectCompilers(Path, ConditionDialect, Compilers);
			if (Dialect->IsEmpty() || (ConditionDialect != AniMantisConditionPrivate::BuiltInDialect() && Compilers.IsEmpty()
				&& AniMantisConditionPrivate::GetMode() != EAniMantisConditionMode::BuiltInOnly))
			{
				Report(EAniMantisDiagnosticCode::InvalidCondition, Root.Line,
					FString::Printf(TEXT("conditions=\"%s\": no condition compiler of that dialect is registered (enable its plugin, or use \"builtin\")"), **Dialect));
			}
		}
		if (!Is(Root.Name, TEXT("animantis")))
		{
			Report(EAniMantisDiagnosticCode::InvalidVersion, Root.Line, FString::Printf(TEXT("root must be <animantis>, not <%s>"), *Root.Name));
		}
		else if (const FString* VersionText = Require(Root, TEXT("version")))
		{
			if (Is(*VersionText, TEXT("2")))
			{
				Version = 2;
			}
			else if (!Is(*VersionText, TEXT("1")))
			{
				Report(EAniMantisDiagnosticCode::InvalidVersion, Root.Line, FString::Printf(TEXT("unsupported version '%s'"), **VersionText));
			}
		}
		Def->FormatVersion = Version;

		for (const int32 ChildIndex : Root.Children)
		{
			if (bStop)
			{
				return;
			}
			const FAniMantisXmlElement& Child = Doc.Elements[ChildIndex];
			bool* Seen = nullptr;
			if (Is(Child.Name, TEXT("inputs")))
			{
				Seen = &bSawInputs;
			}
			else if (Is(Child.Name, TEXT("resources")))
			{
				Seen = &bSawResources;
			}
			else if (Is(Child.Name, TEXT("graph")))
			{
				Seen = &bSawGraph;
			}
			else
			{
				ReportBadChild(Child);
				continue;
			}
			if (*Seen)
			{
				Report(EAniMantisDiagnosticCode::DuplicateSection, Child.Line, FString::Printf(TEXT("<%s> appears more than once"), *Child.Name));
				continue;
			}
			*Seen = true;
			if (Is(Child.Name, TEXT("inputs")))
			{
				CompileInputs(Child);
			}
			else if (Is(Child.Name, TEXT("resources")))
			{
				CompileResources(Child);
			}
			else
			{
				CompileGraph(Child);
			}
		}
		if (!bStop && !bSawGraph)
		{
			Report(EAniMantisDiagnosticCode::MissingGraph, Root.Line, TEXT("<graph> is required"));
		}
	}

	int32 FBuilder::FindResource(const FString& Text) const
	{
		if (!IsNameable(Text))
		{
			return INDEX_NONE;
		}
		const FName Id(*Text);
		return Def->Resources.IndexOfByPredicate([Id](const FAniMantisResourceDesc& R) { return R.Id == Id; });
	}

	int32 FBuilder::FindNodeByText(const FString& Text) const
	{
		return IsNameable(Text) ? Def->FindNode(FName(*Text)) : INDEX_NONE;
	}

	int32 FBuilder::FindInputByText(const FString& Text) const
	{
		return IsNameable(Text) ? Def->FindInput(FName(*Text)) : INDEX_NONE;
	}

	bool FBuilder::ResolveBinding(const FRawBinding& Raw, int32 Line, FName NodeId, FAniMantisFloatBinding& Binding)
	{
		if (!Raw.bPresent)
		{
			return true;
		}
		float Literal = 0.f;
		if (ParseFloatStrict(Raw.Text, Literal))
		{
			Binding.InputIndex = INDEX_NONE;
			Binding.Literal = Literal;
			return true;
		}
		const int32 Input = FindInputByText(Raw.Text);
		if (Input != INDEX_NONE)
		{
			Binding.InputIndex = Input;
			Binding.Literal = 0.f;
			return true;
		}
		if (FindResource(Raw.Text) != INDEX_NONE || FindNodeByText(Raw.Text) != INDEX_NONE)
		{
			Report(EAniMantisDiagnosticCode::InputKindMismatch, Line,
				FString::Printf(TEXT("'%s' is not a float input"), *Raw.Text), NodeId);
		}
		else if (LooksNumeric(Raw.Text))
		{
			Report(EAniMantisDiagnosticCode::InvalidNumber, Line,
				FString::Printf(TEXT("'%s' is not a finite number"), *Raw.Text), NodeId);
		}
		else
		{
			Report(EAniMantisDiagnosticCode::UnresolvedReference, Line,
				FString::Printf(TEXT("'%s' names no input"), *Raw.Text), NodeId);
		}
		return false;
	}

	bool FBuilder::ResolveBoolBinding(const FRawBinding& Raw, int32 Line, FName NodeId, FAniMantisFloatBinding& Binding)
	{
		if (Raw.bPresent && (Is(Raw.Text, TEXT("true")) || Is(Raw.Text, TEXT("false"))))
		{
			Binding.InputIndex = INDEX_NONE;
			Binding.Literal = Is(Raw.Text, TEXT("true")) ? 1.f : 0.f;
			return true;
		}
		return ResolveBinding(Raw, Line, NodeId, Binding);
	}

	int32 FBuilder::ResolveLink(const FString& Text, const int32 Line, const FName NodeId)
	{
		const int32 Found = FindNodeByText(Text);
		if (Found == INDEX_NONE)
		{
			Report(EAniMantisDiagnosticCode::UnresolvedReference, Line, FString::Printf(TEXT("'%s' names no node"), *Text), NodeId);
		}
		return Found;
	}

	bool FBuilder::ParseOperand(const FString& Token, const int32 Line, const FName NodeId, FAniMantisOperand& OutOperand)
	{
		float Literal = 0.f;
		if (ParseFloatStrict(Token, Literal))
		{
			OutOperand.Kind = EAniMantisOperandKind::Literal;
			OutOperand.Literal = Literal;
			return true;
		}
		if (Is(Token, TEXT("true")) || Is(Token, TEXT("false")))
		{
			OutOperand.Kind = EAniMantisOperandKind::Literal;
			OutOperand.Literal = Is(Token, TEXT("true")) ? 1.f : 0.f;
			return true;
		}
		if (Is(Token, TEXT("state_time")))
		{
			OutOperand.Kind = EAniMantisOperandKind::StateTime;
			return true;
		}
		if (Is(Token, TEXT("time_remaining")))
		{
			OutOperand.Kind = EAniMantisOperandKind::TimeRemaining;
			return true;
		}
		// sync_valid:<group> (the stock SyncGroupNameToRequireValidMarkersRule): 1 while the group can sync by markers.
		if (Token.StartsWith(TEXT("sync_valid:"), ESearchCase::CaseSensitive) && Token.Len() > 11)
		{
			OutOperand.Kind = EAniMantisOperandKind::SyncValid;
			OutOperand.Name = FName(*Token.Mid(11));
			return true;
		}
		const int32 Input = FindInputByText(Token);
		if (Input != INDEX_NONE)
		{
			OutOperand.Kind = EAniMantisOperandKind::Input;
			OutOperand.InputIndex = Input;
			return true;
		}
		Report(EAniMantisDiagnosticCode::InvalidCondition, Line,
			FString::Printf(TEXT("'%s' is not an input, a number, state_time, time_remaining or sync_valid:<group>"), *Token), NodeId);
		return false;
	}

	/** The external hook; bOutFinal false means the built-in parser decides. */
	bool FBuilder::ParseExternalCondition(const FRawTransition& Raw, const FName NodeId, FAniMantisTransitionDesc& OutTransition,
		const FAniMantisMachineDesc& Machine, bool& bOutFinal)
	{
		bOutFinal = false;
		const EAniMantisConditionMode Mode = AniMantisConditionPrivate::GetMode();
		if (Mode == EAniMantisConditionMode::BuiltInOnly)
		{
			return true;
		}
		TArray<const IAniMantisConditionCompiler*> Compilers;
		AniMantisConditionPrivate::SelectCompilers(Path, ConditionDialect, Compilers);
		if (Compilers.IsEmpty())
		{
			if (Mode == EAniMantisConditionMode::ExternalOnly)
			{
				bOutFinal = true;
				Report(EAniMantisDiagnosticCode::InvalidCondition, Raw.Line, TEXT("no external condition compiler applies to this graph"), NodeId);
				return false;
			}
			return true;
		}
		FAniMantisConditionEnv Env;
		for (const FAniMantisInputDesc& Input : Def->Inputs)
		{
			Env.Inputs.Add({Input.Id, Input.bBool});
		}
		Env.bSourceHasTimeRemaining = OutTransition.From != INDEX_NONE && HasRemainingTimeOf(*Def, Machine.States[OutTransition.From].PoseNode);
		Env.SourcePath = Path;
		Env.Dialect = ConditionDialect;
		TArray<FAniMantisConditionTerm> Terms;
		FAniMantisConditionError Error;
		// Highest priority first; NotHandled hands the text on.
		EAniMantisConditionResult Result = EAniMantisConditionResult::NotHandled;
		for (const IAniMantisConditionCompiler* Compiler : Compilers)
		{
			Terms.Reset();
			Error.Warnings.Reset();
			Result = Compiler->Compile(Raw.When, Env, Terms, Error);
			for (const FString& Warning : Error.Warnings)
			{
				bool bSeen = false;
				ConditionWarnings.Add(Warning, &bSeen);
				if (!bSeen)
				{
					Warn(EAniMantisDiagnosticCode::InvalidCondition, Raw.Line, Warning, NodeId);
				}
			}
			if (Result != EAniMantisConditionResult::NotHandled)
			{
				break;
			}
		}
		if (Result == EAniMantisConditionResult::NotHandled)
		{
			if (Mode == EAniMantisConditionMode::ExternalOnly)
			{
				bOutFinal = true;
				Report(EAniMantisDiagnosticCode::InvalidCondition, Raw.Line, TEXT("the external condition compiler did not handle 'when'"), NodeId);
				return false;
			}
			return true;
		}
		bOutFinal = true;
		if (Result == EAniMantisConditionResult::Error)
		{
			Report(EAniMantisDiagnosticCode::InvalidCondition, Raw.Line,
				FString::Printf(TEXT("%s (when[%d..%d])"), *Error.Message, Error.Offset, Error.Offset + Error.Length), NodeId);
			return false;
		}
		if (Terms.IsEmpty())
		{
			Report(EAniMantisDiagnosticCode::InvalidCondition, Raw.Line, TEXT("the external condition compiler returned no terms"), NodeId);
			return false;
		}
		// Worker threads index the input snapshot with these operands: never trust them unchecked.
		const auto ValidOperand = [&Env](const FAniMantisOperand& Operand)
		{
			switch (Operand.Kind)
			{
			case EAniMantisOperandKind::Literal:
			case EAniMantisOperandKind::StateTime:
				return true;
			case EAniMantisOperandKind::SyncValid:
				return !Operand.Name.IsNone();
			case EAniMantisOperandKind::Input:
				return Env.Inputs.IsValidIndex(Operand.InputIndex);
			case EAniMantisOperandKind::TimeRemaining:
				return Env.bSourceHasTimeRemaining;
			default:
				return false;
			}
		};
		for (const FAniMantisConditionTerm& Term : Terms)
		{
			const bool bCompareValid = Term.Compare >= EAniMantisCompare::Truthy && Term.Compare <= EAniMantisCompare::NotEqual;
			if (!bCompareValid || !ValidOperand(Term.Left) || (Term.Compare != EAniMantisCompare::Truthy && !ValidOperand(Term.Right)))
			{
				Report(EAniMantisDiagnosticCode::InvalidCondition, Raw.Line,
					TEXT("the external condition compiler returned an invalid term (input index, time_remaining or comparison)"), NodeId);
				return false;
			}
		}
		Terms[0].bOrBefore = false;
		OutTransition.Condition = MoveTemp(Terms);
		return true;
	}

	bool FBuilder::ParseCondition(const FRawTransition& Raw, const FName NodeId, FAniMantisTransitionDesc& OutTransition,
		const FAniMantisMachineDesc& Machine)
	{
		bool bExternalFinal = false;
		const bool bExternalOk = ParseExternalCondition(Raw, NodeId, OutTransition, Machine, bExternalFinal);
		if (bExternalFinal)
		{
			return bExternalOk;
		}
		TArray<FString> Tokens;
		Raw.When.ParseIntoArrayWS(Tokens);
		if (Tokens.IsEmpty())
		{
			Report(EAniMantisDiagnosticCode::InvalidCondition, Raw.Line, TEXT("'when' is empty"), NodeId);
			return false;
		}
		struct FCompareName
		{
			const TCHAR* Name;
			EAniMantisCompare Compare;
		};
		static const FCompareName Compares[] = {
			{TEXT("gt"), EAniMantisCompare::Greater}, {TEXT("ge"), EAniMantisCompare::GreaterEqual},
			{TEXT("lt"), EAniMantisCompare::Less}, {TEXT("le"), EAniMantisCompare::LessEqual},
			{TEXT("eq"), EAniMantisCompare::Equal}, {TEXT("ne"), EAniMantisCompare::NotEqual}};
		auto FindCompare = [](const FString& Token, EAniMantisCompare& OutCompare)
		{
			for (const FCompareName& Item : Compares)
			{
				if (Is(Token, Item.Name))
				{
					OutCompare = Item.Compare;
					return true;
				}
			}
			return false;
		};

		bool bOr = false;
		int32 At = 0;
		while (true)
		{
			FAniMantisConditionTerm Term;
			Term.bOrBefore = bOr;
			if (At < Tokens.Num() && Is(Tokens[At], TEXT("not")))
			{
				Term.bNot = true;
				++At;
			}
			EAniMantisCompare Dummy;
			if (At >= Tokens.Num() || IsAnyOf(Tokens[At], {TEXT("and"), TEXT("or"), TEXT("not")}) || FindCompare(Tokens[At], Dummy))
			{
				Report(EAniMantisDiagnosticCode::InvalidCondition, Raw.Line, TEXT("'when' expects an operand"), NodeId);
				return false;
			}
			if (!ParseOperand(Tokens[At++], Raw.Line, NodeId, Term.Left))
			{
				return false;
			}
			if (At < Tokens.Num() && FindCompare(Tokens[At], Term.Compare))
			{
				++At;
				if (At >= Tokens.Num() || IsAnyOf(Tokens[At], {TEXT("and"), TEXT("or"), TEXT("not")}))
				{
					Report(EAniMantisDiagnosticCode::InvalidCondition, Raw.Line, TEXT("a comparison needs a right operand"), NodeId);
					return false;
				}
				if (!ParseOperand(Tokens[At++], Raw.Line, NodeId, Term.Right))
				{
					return false;
				}
			}
			OutTransition.Condition.Add(Term);
			if (At == Tokens.Num())
			{
				break;
			}
			if (Is(Tokens[At], TEXT("and")))
			{
				bOr = false;
			}
			else if (Is(Tokens[At], TEXT("or")))
			{
				bOr = true;
			}
			else
			{
				Report(EAniMantisDiagnosticCode::InvalidCondition, Raw.Line,
					FString::Printf(TEXT("expected 'and' or 'or', got '%s'"), *Tokens[At]), NodeId);
				return false;
			}
			++At;
			if (At == Tokens.Num())
			{
				Report(EAniMantisDiagnosticCode::InvalidCondition, Raw.Line, TEXT("'when' ends with and/or"), NodeId);
				return false;
			}
		}

		// time_remaining reads the source state's asset player, so the source must be a single sequence or blendspace state.
		for (const FAniMantisConditionTerm& Term : OutTransition.Condition)
		{
			const bool bUsesRemaining = Term.Left.Kind == EAniMantisOperandKind::TimeRemaining || Term.Right.Kind == EAniMantisOperandKind::TimeRemaining;
			if (bUsesRemaining && (OutTransition.From == INDEX_NONE || !HasRemainingTimeOf(*Def, Machine.States[OutTransition.From].PoseNode)))
			{
				Report(EAniMantisDiagnosticCode::InvalidCondition, Raw.Line,
					TEXT("time_remaining needs a source state whose pose is a sequence, blendspace, clip_player or layer"), NodeId);
				return false;
			}
		}
		return true;
	}

	/** A pose time_remaining can read: an asset player, or a layer (its linked graph's most relevant player). */
	bool HasRemainingTimeOf(const FAniMantisDefinition& Def, const int32 Pose)
	{
		// Links resolve before machines: a pose whose subtree holds an asset player counts.
		TArray<int32> Players;
		Def.CollectAssetPlayers(Pose, Players);
		return !Players.IsEmpty() || (Def.Nodes.IsValidIndex(Pose) && Def.Nodes[Pose].Kind == EAniMantisNodeKind::Layer);
	}

	/** The most terms a condition folded through conduits may have (reported above it). */
	constexpr int32 MaxFoldedConditionTerms = 64;
	/** The most transitions one authored transition may fold into through conduits. */
	constexpr int32 MaxFoldedTransitions = 256;

	/** A and B, each terms in disjunctive normal form ("and" binds tighter; bOrBefore starts a disjunct): their product. */
	TArray<FAniMantisConditionTerm> AndConditions(const TArray<FAniMantisConditionTerm>& A, const TArray<FAniMantisConditionTerm>& B)
	{
		if (A.IsEmpty() || B.IsEmpty())
		{
			return A.IsEmpty() ? B : A;
		}
		auto Split = [](const TArray<FAniMantisConditionTerm>& Terms)
		{
			TArray<TArray<FAniMantisConditionTerm>> Disjuncts;
			for (const FAniMantisConditionTerm& Term : Terms)
			{
				if (Disjuncts.IsEmpty() || Term.bOrBefore)
				{
					Disjuncts.AddDefaulted();
				}
				Disjuncts.Last().Add(Term);
			}
			return Disjuncts;
		};
		TArray<FAniMantisConditionTerm> Out;
		for (const TArray<FAniMantisConditionTerm>& Left : Split(A))
		{
			for (const TArray<FAniMantisConditionTerm>& Right : Split(B))
			{
				for (int32 At = 0; At < Left.Num() + Right.Num(); ++At)
				{
					FAniMantisConditionTerm Term = At < Left.Num() ? Left[At] : Right[At - Left.Num()];
					Term.bOrBefore = At == 0 && !Out.IsEmpty();
					Out.Add(Term);
				}
				// Past the 64-term limit the caller rejects the condition anyway: stop before the product grows.
				if (Out.Num() > MaxFoldedConditionTerms)
				{
					return Out;
				}
			}
		}
		return Out;
	}

	void FBuilder::ResolveMachine(const int32 NodeIndex)
	{
		FAniMantisNodeDesc& Node = Def->Nodes[NodeIndex];
		const FNodeScratch& Raw = Scratch[NodeIndex];
		Node.MachineIndex = Def->Machines.Num();
		FAniMantisMachineDesc& Machine = Def->Machines.AddDefaulted_GetRef();
		Machine.Node = NodeIndex;
		for (const FRawState& RawState : Raw.States)
		{
			FAniMantisStateDesc State;
			State.Id = FName(*RawState.Id);
			State.Line = RawState.Line;
			State.PoseNode = ResolveLink(RawState.Pose, RawState.Line, Node.Id);
			Machine.States.Add(State);
		}
		if (!Raw.Entry.IsEmpty())
		{
			Machine.EntryState = IsNameable(Raw.Entry) ? Machine.FindState(FName(*Raw.Entry)) : INDEX_NONE;
			if (Machine.EntryState == INDEX_NONE)
			{
				Report(EAniMantisDiagnosticCode::UnresolvedReference, Node.Line, FString::Printf(TEXT("entry '%s' names no state"), *Raw.Entry), Node.Id);
				Machine.EntryState = 0;
			}
		}
		const int32 ErrorsBeforeTransitions = Errors;
		auto IsConduit = [&Raw](const FString& Name)
		{
			return Raw.Conduits.ContainsByPredicate([&Name](const FRawState& Item) { return Is(Item.Id, *Name); });
		};
		// A source: a state, "*" (INDEX_NONE) or a conduit; false with a diagnostic when it names nothing.
		auto ResolveFrom = [&](const FString& Name, const int32 Line, int32& OutState) -> bool
		{
			OutState = INDEX_NONE;
			if (Is(Name, TEXT("*")) || IsConduit(Name))
			{
				return true;
			}
			OutState = IsNameable(Name) ? Machine.FindState(FName(*Name)) : INDEX_NONE;
			if (OutState == INDEX_NONE)
			{
				Report(EAniMantisDiagnosticCode::UnresolvedReference, Line, FString::Printf(TEXT("from '%s' names no state"), *Name), Node.Id);
				return false;
			}
			return true;
		};
		// The transitions RawIn makes from FromState: straight to a state, or through a conduit, whose own transitions
		// (authored order) each become one with both conditions ("and"), the outgoing one's blend, mode and profile.
		TFunction<void(const FRawTransition&, int32, int32, TArray<FAniMantisTransitionDesc>&)> Expand;
		Expand = [&](const FRawTransition& RawIn, const int32 FromState, const int32 Level, TArray<FAniMantisTransitionDesc>& Result)
		{
			FAniMantisTransitionDesc Transition;
			Transition.Line = RawIn.Line;
			Transition.From = FromState;
			Transition.BlendTime = RawIn.Blend;
			Transition.bInertialize = RawIn.bInertialize;
			Transition.BlendProfile = RawIn.Profile;
			Transition.BlendCurve = RawIn.Curve;
			if (IsConduit(RawIn.To))
			{
				if (Level > 8)
				{
					Report(EAniMantisDiagnosticCode::InvalidCondition, RawIn.Line, TEXT("conduits chain more than 8 deep (a loop?)"), Node.Id);
					return;
				}
				Transition.To = 0; // parsed for its condition only
				if (!Machine.States.IsValidIndex(0) || !ParseCondition(RawIn, Node.Id, Transition, Machine))
				{
					return;
				}
				for (const FRawTransition& RawOut : Raw.Transitions)
				{
					if (!Is(RawOut.From, *RawIn.To))
					{
						continue;
					}
					TArray<FAniMantisTransitionDesc> Folded;
					Expand(RawOut, FromState, Level + 1, Folded);
					for (FAniMantisTransitionDesc& Each : Folded)
					{
						Each.Condition = AndConditions(Transition.Condition, Each.Condition);
						Each.Line = RawIn.Line;
						if (Each.From != Each.To)
						{
							Result.Add(MoveTemp(Each));
						}
						if (Result.Num() > MaxFoldedTransitions)
						{
							Report(EAniMantisDiagnosticCode::InvalidCondition, RawIn.Line, TEXT("conduits fold this transition into more than 256 paths"), Node.Id);
							return;
						}
					}
				}
				return;
			}
			Transition.To = IsNameable(RawIn.To) ? Machine.FindState(FName(*RawIn.To)) : INDEX_NONE;
			if (Transition.To == INDEX_NONE)
			{
				Report(EAniMantisDiagnosticCode::UnresolvedReference, RawIn.Line, FString::Printf(TEXT("to '%s' names no state"), *RawIn.To), Node.Id);
				return;
			}
			if (Transition.From == Transition.To)
			{
				if (Level == 0)
				{
					Report(EAniMantisDiagnosticCode::InvalidCondition, RawIn.Line, TEXT("a transition cannot target its own source"), Node.Id);
				}
				return;
			}
			if (ParseCondition(RawIn, Node.Id, Transition, Machine))
			{
				Result.Add(MoveTemp(Transition));
			}
		};
		for (const FRawTransition& RawTransition : Raw.Transitions)
		{
			// from="A B C": one transition per source; a conduit's own transitions fold in above.
			TArray<FString> Sources;
			RawTransition.From.ParseIntoArrayWS(Sources);
			for (const FString& Source : Sources)
			{
				int32 FromState = INDEX_NONE;
				if (IsConduit(Source) || !ResolveFrom(Source, RawTransition.Line, FromState))
				{
					continue;
				}
				TArray<FAniMantisTransitionDesc> Made;
				Expand(RawTransition, FromState, 0, Made);
				for (FAniMantisTransitionDesc& Each : Made)
				{
					if (Each.Condition.Num() > MaxFoldedConditionTerms)
					{
						Report(EAniMantisDiagnosticCode::InvalidCondition, RawTransition.Line, TEXT("a condition folded through conduits has more than 64 terms"), Node.Id);
					}
					Machine.Transitions.Add(MoveTemp(Each));
				}
			}
		}
		if (Errors != ErrorsBeforeTransitions)
		{
			Machine.Transitions.Reset();
		}
	}

	void FBuilder::Resolve()
	{
		for (int32 Index = 0; Index < Def->Nodes.Num(); ++Index)
		{
			FAniMantisNodeDesc& Node = Def->Nodes[Index];
			const FNodeScratch& Raw = Scratch[Index];
			switch (Node.Kind)
			{
			case EAniMantisNodeKind::Blend2:
			{
				const FString* Links[2] = {&Raw.A, &Raw.B};
				int32* Targets[2] = {&Node.ChildA, &Node.ChildB};
				for (int32 At = 0; At < 2; ++At)
				{
					*Targets[At] = FindNodeByText(*Links[At]);
					if (*Targets[At] == INDEX_NONE)
					{
						Report(EAniMantisDiagnosticCode::UnresolvedReference, Node.Line,
							FString::Printf(TEXT("'%s' names no node"), **Links[At]), Node.Id);
					}
				}
				ResolveBinding(Raw.Alpha, Node.Line, Node.Id, Node.Alpha);
				continue;
			}
			case EAniMantisNodeKind::StateMachine:
				continue; // after every other node: a transition's time_remaining looks into its state's pose
			case EAniMantisNodeKind::Slot:
			case EAniMantisNodeKind::Inertialize:
			case EAniMantisNodeKind::Cache:
				Node.ChildA = ResolveLink(Raw.A, Node.Line, Node.Id);
				continue;
			case EAniMantisNodeKind::LegIK:
				Node.ChildA = ResolveLink(Raw.A, Node.Line, Node.Id);
				continue;
			case EAniMantisNodeKind::FootPlacement:
				Node.ChildA = ResolveLink(Raw.A, Node.Line, Node.Id);
				ResolveBinding(Raw.Alpha, Node.Line, Node.Id, Node.Alpha);
				ResolveBoolBinding(Raw.FootStops, Node.Line, Node.Id, Node.FootStops);
				if (!Node.FootContactCurves.IsEmpty() && Node.FootContactCurves.Num() * 3 != Node.SecondaryBones.Num())
				{
					Report(EAniMantisDiagnosticCode::InvalidEnum, Node.Line, TEXT("'contact_curves' names one curve per foot"), Node.Id);
				}
				continue;
			case EAniMantisNodeKind::StrideWarp:
			case EAniMantisNodeKind::OrientationWarp:
				Node.ChildA = ResolveLink(Raw.A, Node.Line, Node.Id);
				ResolveBinding(Raw.X, Node.Line, Node.Id, Node.X);
				ResolveBinding(Raw.Alpha, Node.Line, Node.Id, Node.Alpha);
				ResolveBinding(Raw.WarpInterp, Node.Line, Node.Id, Node.WarpInterpInput);
				continue;
			case EAniMantisNodeKind::LookAt:
				Node.ChildA = ResolveLink(Raw.A, Node.Line, Node.Id);
				ResolveBinding(Raw.Alpha, Node.Line, Node.Id, Node.Alpha);
				ResolveBinding(Raw.X, Node.Line, Node.Id, Node.X);
				ResolveBinding(Raw.Y, Node.Line, Node.Id, Node.Y);
				ResolveVector(Raw.Effector, Node.Line, Node.Id, Node.Effector);
				Node.LookAtBlend = Raw.LookAtBlend;
				continue;
			case EAniMantisNodeKind::Mirror:
				Node.ChildA = ResolveLink(Raw.A, Node.Line, Node.Id);
				ResolveBinding(Raw.X, Node.Line, Node.Id, Node.X);
				Node.ResourceIndex = FindResource(Raw.Asset);
				if (Node.ResourceIndex == INDEX_NONE)
				{
					Report(EAniMantisDiagnosticCode::UnresolvedReference, Node.Line, FString::Printf(TEXT("'%s' names no resource"), *Raw.Asset), Node.Id);
				}
				else if (Def->Resources[Node.ResourceIndex].Kind != EAniMantisResourceKind::MirrorTable)
				{
					Report(EAniMantisDiagnosticCode::ResourceKindMismatch, Node.Line, FString::Printf(TEXT("resource '%s' is a <%s>, not a <mirror_table>"),
						*Raw.Asset, ElementOf(Def->Resources[Node.ResourceIndex].Kind)), Node.Id);
				}
				continue;
			case EAniMantisNodeKind::RigidBody:
				Node.ChildA = ResolveLink(Raw.A, Node.Line, Node.Id);
				ResolveBinding(Raw.Alpha, Node.Line, Node.Id, Node.Alpha);
				ResolveVector(Raw.Effector, Node.Line, Node.Id, Node.Effector);
				if (!Raw.Asset.IsEmpty())
				{
					Node.ResourceIndex = FindResource(Raw.Asset);
					if (Node.ResourceIndex == INDEX_NONE)
					{
						Report(EAniMantisDiagnosticCode::UnresolvedReference, Node.Line, FString::Printf(TEXT("'%s' names no resource"), *Raw.Asset), Node.Id);
					}
					else if (Def->Resources[Node.ResourceIndex].Kind != EAniMantisResourceKind::PhysicsAsset)
					{
						Report(EAniMantisDiagnosticCode::ResourceKindMismatch, Node.Line, FString::Printf(TEXT("resource '%s' is a <%s>, not a <physics_asset>"),
							*Raw.Asset, ElementOf(Def->Resources[Node.ResourceIndex].Kind)), Node.Id);
					}
				}
				continue;
			case EAniMantisNodeKind::RotateRoot:
				Node.ChildA = ResolveLink(Raw.A, Node.Line, Node.Id);
				ResolveBinding(Raw.X, Node.Line, Node.Id, Node.X);
				ResolveBinding(Raw.Y, Node.Line, Node.Id, Node.Y);
				continue;
			case EAniMantisNodeKind::ClipPlayer:
			{
				TArray<FString> Clips;
				Raw.Asset.ParseIntoArrayWS(Clips);
				if (Clips.IsEmpty())
				{
					Report(EAniMantisDiagnosticCode::EmptyList, Node.Line, TEXT("'clips' names no clip"), Node.Id);
				}
				for (const FString& Clip : Clips)
				{
					const int32 Found = FindResource(Clip);
					if (Found == INDEX_NONE)
					{
						Report(EAniMantisDiagnosticCode::UnresolvedReference, Node.Line, FString::Printf(TEXT("'%s' names no resource"), *Clip), Node.Id);
					}
					else if (Def->Resources[Found].Kind != EAniMantisResourceKind::Sequence)
					{
						Report(EAniMantisDiagnosticCode::ResourceKindMismatch, Node.Line, FString::Printf(TEXT("resource '%s' is a <%s>, not a <sequence>"),
							*Clip, ElementOf(Def->Resources[Found].Kind)), Node.Id);
					}
					else
					{
						Node.ExtraResources.Add(Found);
					}
				}
				ResolveBinding(Raw.X, Node.Line, Node.Id, Node.X);
				ResolveBinding(Raw.Y, Node.Line, Node.Id, Node.Y);
				ResolveBinding(Raw.Alpha, Node.Line, Node.Id, Node.Alpha);
				ResolveBinding(Raw.Speed, Node.Line, Node.Id, Node.Speed);
				ResolveBinding(Raw.StartAt, Node.Line, Node.Id, Node.StartAt);
				ResolveBinding(Raw.PlayRate, Node.Line, Node.Id, Node.PlayRate);
				continue;
			}
			case EAniMantisNodeKind::HandIKRetarget:
				Node.ChildA = ResolveLink(Raw.A, Node.Line, Node.Id);
				ResolveBinding(Raw.Alpha, Node.Line, Node.Id, Node.Alpha);
				ResolveBinding(Raw.X, Node.Line, Node.Id, Node.X);
				continue;
			case EAniMantisNodeKind::AimWeapon:
				Node.ChildA = ResolveLink(Raw.A, Node.Line, Node.Id);
				ResolveBinding(Raw.Alpha, Node.Line, Node.Id, Node.Alpha);
				ResolveVector(Raw.Effector, Node.Line, Node.Id, Node.Effector);
				ResolveVector(Raw.JointTarget, Node.Line, Node.Id, Node.JointTarget);
				ResolveVector(Raw.AimAxis, Node.Line, Node.Id, Node.AimAxis);
				ResolveVector(Raw.AimUp, Node.Line, Node.Id, Node.AimUp);
				ResolveVector(Raw.AimPivot, Node.Line, Node.Id, Node.AimPivot);
				ResolveVector(Raw.AimKickLocation, Node.Line, Node.Id, Node.AimKickLocation);
				ResolveVector(Raw.AimKickRotation, Node.Line, Node.Id, Node.AimKickRotation);
				ResolveBinding(Raw.AimChainShare, Node.Line, Node.Id, Node.AimChainShare);
				ResolveBinding(Raw.AimRoll, Node.Line, Node.Id, Node.AimRoll);
				continue;
			case EAniMantisNodeKind::SteadyBone:
				Node.ChildA = ResolveLink(Raw.A, Node.Line, Node.Id);
				ResolveBinding(Raw.Alpha, Node.Line, Node.Id, Node.Alpha);
				ResolveBinding(Raw.SteadyAmount, Node.Line, Node.Id, Node.SteadyAmount);
				ResolveBinding(Raw.SteadySide, Node.Line, Node.Id, Node.SteadySide);
				ResolveBinding(Raw.SteadyHeight, Node.Line, Node.Id, Node.SteadyHeight);
				ResolveBinding(Raw.SteadyHeightAlpha, Node.Line, Node.Id, Node.SteadyHeightAlpha);
				continue;
			case EAniMantisNodeKind::TwoBoneIK:
			case EAniMantisNodeKind::ModifyBone:
			case EAniMantisNodeKind::CopyBone:
				Node.ChildA = ResolveLink(Raw.A, Node.Line, Node.Id);
				ResolveBinding(Raw.Alpha, Node.Line, Node.Id, Node.Alpha);
				ResolveVector(Raw.Effector, Node.Line, Node.Id, Node.Effector);
				ResolveVector(Raw.JointTarget, Node.Line, Node.Id, Node.JointTarget);
				continue;
			case EAniMantisNodeKind::Layered:
			case EAniMantisNodeKind::Additive:
				Node.ChildA = ResolveLink(Raw.A, Node.Line, Node.Id);
				Node.ChildB = ResolveLink(Raw.B, Node.Line, Node.Id);
				ResolveBinding(Raw.Alpha, Node.Line, Node.Id, Node.Alpha);
				continue;
			case EAniMantisNodeKind::CopyPose:
			case EAniMantisNodeKind::InputPose:
			case EAniMantisNodeKind::AdditiveIdentity:
				continue;
			case EAniMantisNodeKind::Retarget:
				Node.ResourceIndex = FindResource(Raw.Asset);
				if (Node.ResourceIndex == INDEX_NONE)
				{
					Report(EAniMantisDiagnosticCode::UnresolvedReference, Node.Line, FString::Printf(TEXT("'%s' names no resource"), *Raw.Asset), Node.Id);
				}
				else if (Def->Resources[Node.ResourceIndex].Kind != EAniMantisResourceKind::Retargeter)
				{
					Report(EAniMantisDiagnosticCode::ResourceKindMismatch, Node.Line, FString::Printf(TEXT("resource '%s' is a <%s>, not a <retargeter>"),
						*Raw.Asset, ElementOf(Def->Resources[Node.ResourceIndex].Kind)), Node.Id);
				}
				continue;
			case EAniMantisNodeKind::Layer:
				if (!Raw.A.IsEmpty())
				{
					Node.ChildA = ResolveLink(Raw.A, Node.Line, Node.Id);
				}
				if (!Raw.Asset.IsEmpty())
				{
					Node.ResourceIndex = FindResource(Raw.Asset);
					if (Node.ResourceIndex == INDEX_NONE)
					{
						Report(EAniMantisDiagnosticCode::UnresolvedReference, Node.Line, FString::Printf(TEXT("'%s' names no resource"), *Raw.Asset), Node.Id);
					}
					else if (Def->Resources[Node.ResourceIndex].Kind != EAniMantisResourceKind::Graph)
					{
						Report(EAniMantisDiagnosticCode::ResourceKindMismatch, Node.Line, FString::Printf(TEXT("resource '%s' is a <%s>, not a <layer_graph>"),
							*Raw.Asset, ElementOf(Def->Resources[Node.ResourceIndex].Kind)), Node.Id);
					}
				}
				continue;
			case EAniMantisNodeKind::BlendStack:
				if (!Raw.Asset.IsEmpty())
				{
					Node.ResourceIndex = FindResource(Raw.Asset);
					if (Node.ResourceIndex == INDEX_NONE)
					{
						Report(EAniMantisDiagnosticCode::UnresolvedReference, Node.Line, FString::Printf(TEXT("'%s' names no resource"), *Raw.Asset), Node.Id);
					}
					else if (Def->Resources[Node.ResourceIndex].Kind != EAniMantisResourceKind::MirrorTable)
					{
						Report(EAniMantisDiagnosticCode::ResourceKindMismatch, Node.Line, FString::Printf(TEXT("resource '%s' is a <%s>, not a <mirror_table>"),
							*Raw.Asset, ElementOf(Def->Resources[Node.ResourceIndex].Kind)), Node.Id);
					}
				}
				ResolveBinding(Raw.PlayRate, Node.Line, Node.Id, Node.PlayRate);
				ResolveBinding(Raw.Alpha, Node.Line, Node.Id, Node.Alpha);
				ResolveBinding(Raw.Y, Node.Line, Node.Id, Node.Y);
				ResolveClipGraph(Raw, Node);
				continue;
			case EAniMantisNodeKind::MotionMatching:
				for (int32 At = 0; At < Raw.Databases.Num(); ++At)
				{
					const int32 Found = FindResource(Raw.Databases[At]);
					if (Found == INDEX_NONE)
					{
						Report(EAniMantisDiagnosticCode::UnresolvedReference, Node.Line, FString::Printf(TEXT("'%s' names no resource"), *Raw.Databases[At]), Node.Id);
					}
					else if (Def->Resources[Found].Kind != EAniMantisResourceKind::PoseDatabase)
					{
						Report(EAniMantisDiagnosticCode::ResourceKindMismatch, Node.Line, FString::Printf(TEXT("resource '%s' is a <%s>, not a <pose_database>"),
							*Raw.Databases[At], ElementOf(Def->Resources[Found].Kind)), Node.Id);
					}
					else if (At == 0)
					{
						Node.ResourceIndex = Found;
					}
					else
					{
						Node.ExtraResources.Add(Found);
					}
				}
				ResolveBinding(Raw.X, Node.Line, Node.Id, Node.X);
				ResolveBoolBinding(Raw.Search, Node.Line, Node.Id, Node.Search);
				for (const FRawBinding& Mask : Raw.Mask)
				{
					FAniMantisFloatBinding& Binding = Node.DatabaseMask.AddDefaulted_GetRef();
					ResolveBinding(Mask, Node.Line, Node.Id, Binding);
				}
				ResolveBoolBinding(Raw.Interrupt, Node.Line, Node.Id, Node.Interrupt);
				ResolveBinding(Raw.Blend, Node.Line, Node.Id, Node.BlendInput);
				ResolveBinding(Raw.Alpha, Node.Line, Node.Id, Node.Alpha);
				ResolveBinding(Raw.Y, Node.Line, Node.Id, Node.Y);
				ResolveClipGraph(Raw, Node);
				continue;
			default:
				break;
			}

			// Asset nodes: sequence, blendspace, aim_offset, control_rig.
			Node.ResourceIndex = FindResource(Raw.Asset);
			if (Node.ResourceIndex == INDEX_NONE)
			{
				Report(EAniMantisDiagnosticCode::UnresolvedReference, Node.Line,
					FString::Printf(TEXT("'%s' names no resource"), *Raw.Asset), Node.Id);
			}
			else
			{
				const EAniMantisResourceKind Want = Node.Kind == EAniMantisNodeKind::Sequence ? EAniMantisResourceKind::Sequence
					: Node.Kind == EAniMantisNodeKind::ControlRig ? EAniMantisResourceKind::ControlRig : EAniMantisResourceKind::BlendSpace;
				if (Def->Resources[Node.ResourceIndex].Kind != Want)
				{
					const TCHAR* NodeElement = Node.Kind == EAniMantisNodeKind::Sequence ? TEXT("sequence")
						: Node.Kind == EAniMantisNodeKind::BlendSpace ? TEXT("blendspace")
						: Node.Kind == EAniMantisNodeKind::AimOffset ? TEXT("aim_offset") : TEXT("control_rig");
					Report(EAniMantisDiagnosticCode::ResourceKindMismatch, Node.Line,
						FString::Printf(TEXT("resource '%s' is a <%s>, not what <%s> needs (<%s>)"), *Raw.Asset,
							ElementOf(Def->Resources[Node.ResourceIndex].Kind), NodeElement, ElementOf(Want)), Node.Id);
				}
			}
			if (Node.Kind == EAniMantisNodeKind::AimOffset || Node.Kind == EAniMantisNodeKind::ControlRig)
			{
				Node.ChildA = ResolveLink(Raw.A, Node.Line, Node.Id);
				ResolveBinding(Raw.Alpha, Node.Line, Node.Id, Node.Alpha);
			}
			if (Node.Kind == EAniMantisNodeKind::ControlRig)
			{
				for (const FRawVariable& RawVariable : Raw.Variables)
				{
					FAniMantisRigVariable& Variable = Node.RigVariables.AddDefaulted_GetRef();
					Variable.Name = RawVariable.Name;
					// A <vector> input sets an FVector variable; anything else is a float / bool binding.
					Variable.VectorInput = IsNameable(RawVariable.Value.Text) ? Def->FindVector(FName(*RawVariable.Value.Text)) : INDEX_NONE;
					if (Variable.VectorInput == INDEX_NONE)
					{
						ResolveBinding(RawVariable.Value, Node.Line, Node.Id, Variable.Value);
					}
				}
				continue;
			}
			ResolveBinding(Raw.PlayRate, Node.Line, Node.Id, Node.PlayRate);
			ResolveBinding(Raw.X, Node.Line, Node.Id, Node.X);
			ResolveBinding(Raw.Y, Node.Line, Node.Id, Node.Y);
		}
		for (int32 Index = 0; Index < Def->Nodes.Num(); ++Index)
		{
			if (Def->Nodes[Index].Kind == EAniMantisNodeKind::StateMachine)
			{
				ResolveMachine(Index);
			}
		}

		if (OutputText.IsEmpty())
		{
			if (Errors == 0)
			{
				Report(EAniMantisDiagnosticCode::MissingOutput, OutputLine, TEXT("graph output is empty"));
			}
		}
		else if (HasWhitespaceOrComma(OutputText))
		{
			Report(EAniMantisDiagnosticCode::MultipleOutputs, OutputLine, TEXT("graph has exactly one output id"));
		}
		else
		{
			Def->OutputNode = FindNodeByText(OutputText);
			if (Def->OutputNode == INDEX_NONE)
			{
				Report(EAniMantisDiagnosticCode::UnresolvedReference, OutputLine, FString::Printf(TEXT("output '%s' names no node"), *OutputText));
			}
		}
	}

	void FBuilder::ValidateTopology()
	{
		const TArray<FAniMantisNodeDesc>& Nodes = Def->Nodes;
		const int32 Output = Def->OutputNode;
		TArray<int32> Parent;
		Parent.Init(INDEX_NONE, Nodes.Num());
		TArray<int32, TInlineAllocator<8>> Children;
		for (int32 Index = 0; Index < Nodes.Num(); ++Index)
		{
			Def->GetChildren(Index, Children);
			for (const int32 Child : Children)
			{
				if (Parent[Child] != INDEX_NONE && Nodes[Child].Kind != EAniMantisNodeKind::Cache)
				{
					Report(EAniMantisDiagnosticCode::FanOut, Nodes[Index].Line,
						FString::Printf(TEXT("node '%s' is referenced more than once"), *Nodes[Child].Id.ToString()), Nodes[Index].Id);
				}
				else
				{
					Parent[Child] = Index;
				}
			}
		}
		if (Parent[Output] != INDEX_NONE)
		{
			Report(EAniMantisDiagnosticCode::Cycle, Nodes[Output].Line, TEXT("the output node is referenced by another node"), Nodes[Output].Id);
		}
		if (Errors > 0)
		{
			return;
		}

		enum class EColour : uint8 { White, Grey, Black };
		TArray<EColour> Colour;
		Colour.Init(EColour::White, Nodes.Num());
		struct FFrame
		{
			int32 Node;
			int32 Next;
		};
		TArray<FFrame> Stack;
		Stack.Add({Output, 0});
		Colour[Output] = EColour::Grey;
		while (!Stack.IsEmpty())
		{
			FFrame& Frame = Stack.Last();
			const FAniMantisNodeDesc& Node = Nodes[Frame.Node];
			Def->GetChildren(Frame.Node, Children);
			const int32 Child = Children.IsValidIndex(Frame.Next) ? Children[Frame.Next] : INDEX_NONE;
			if (Child == INDEX_NONE)
			{
				Colour[Frame.Node] = EColour::Black;
				Stack.Pop();
				continue;
			}
			++Frame.Next;
			if (Colour[Child] == EColour::Grey)
			{
				Report(EAniMantisDiagnosticCode::Cycle, Node.Line, FString::Printf(TEXT("node '%s' closes a cycle"), *Node.Id.ToString()), Node.Id);
			}
			else if (Colour[Child] == EColour::White)
			{
				Colour[Child] = EColour::Grey;
				Stack.Add({Child, 0});
			}
		}
		for (int32 Index = 0; Index < Nodes.Num(); ++Index)
		{
			if (Colour[Index] == EColour::White)
			{
				Report(EAniMantisDiagnosticCode::Unreachable, Nodes[Index].Line,
					FString::Printf(TEXT("node '%s' does not reach the output"), *Nodes[Index].Id.ToString()), Nodes[Index].Id);
			}
		}
		if (Errors > 0)
		{
			return;
		}

		// An inertializing transition needs an inertialize node above its state machine to receive the request.
		for (const FAniMantisMachineDesc& Machine : Def->Machines)
		{
			const FAniMantisTransitionDesc* Inertial = Machine.Transitions.FindByPredicate(
				[](const FAniMantisTransitionDesc& Transition) { return Transition.bInertialize; });
			if (!Inertial)
			{
				continue;
			}
			bool bFound = false;
			for (int32 At = Parent[Machine.Node]; At != INDEX_NONE; At = Parent[At])
			{
				if (Nodes[At].Kind == EAniMantisNodeKind::Inertialize)
				{
					bFound = true;
					break;
				}
			}
			if (!bFound && !Def->bHostInertializer)
			{
				Report(EAniMantisDiagnosticCode::MissingInertializer, Inertial->Line,
					TEXT("mode=\"inertialize\" needs an <inertialize> node above the state machine (or <graph inertializer=\"host\"> in a layer graph)"), Nodes[Machine.Node].Id);
			}
		}
		// So does a layer that blends when its graph changes, and a matcher with inertial="true".
		for (int32 Index = 0; Index < Nodes.Num(); ++Index)
		{
			const bool bLayer = Nodes[Index].Kind == EAniMantisNodeKind::Layer && Nodes[Index].BlendTime > 0.f;
			const bool bMatcher = Nodes[Index].Kind == EAniMantisNodeKind::MotionMatching && Nodes[Index].bInertialBlend;
			if (!bLayer && !bMatcher)
			{
				continue;
			}
			bool bFound = false;
			for (int32 At = Parent[Index]; At != INDEX_NONE && !bFound; At = Parent[At])
			{
				bFound = Nodes[At].Kind == EAniMantisNodeKind::Inertialize;
			}
			if (!bFound && !Def->bHostInertializer)
			{
				Report(EAniMantisDiagnosticCode::MissingInertializer, Nodes[Index].Line, bLayer
					? TEXT("a layer with blend needs an <inertialize> node above it")
					: TEXT("motion_matching inertial=\"true\" needs an <inertialize> node above it"), Nodes[Index].Id);
			}
		}
	}

	TSharedRef<FAniMantisDefinition, ESPMode::ThreadSafe> FBuilder::Run()
	{
		CompileRoot();
		if (Errors == 0 && !bStop)
		{
			Resolve();
		}
		if (Errors == 0 && !bStop)
		{
			ValidateTopology();
		}
		return Def;
	}

	FAniMantisDefinitionPtr CompileImpl(const FString& SourcePath, TConstArrayView<uint8> Utf8, FAniMantisDiagnosticList& Out,
		const FAniMantisCompileLimits& Limits)
	{
		FAniMantisReadLimits ReadLimits;
		ReadLimits.MaxBytes = Limits.MaxBytes;
		ReadLimits.MaxElements = Limits.MaxElements;
		ReadLimits.MaxDepth = Limits.MaxDepth;
		ReadLimits.MaxAttributes = Limits.MaxAttributes;
		ReadLimits.MaxDiagnostics = Limits.MaxDiagnostics;

		FAniMantisXmlDocument Document;
		// Extension point: a registered reader (e.g. the AniMantisNodeLang plugin) may own this path; else the XML reader.
		const IAniMantisSourceReader* Reader = nullptr;
		/** Readers built against another interface version (not asked anything else: their vtable may differ). */
		TArray<int32, TInlineAllocator<2>> OtherVersions;
		{
			IModularFeatures::FScopedLockModularFeatureList Lock;
			for (IAniMantisSourceReader* Candidate : IModularFeatures::Get().GetModularFeatureImplementations<IAniMantisSourceReader>(IAniMantisSourceReader::GetModularFeatureName()))
			{
				if (Candidate->GetApiVersion() != IAniMantisSourceReader::ApiVersion)
				{
					OtherVersions.AddUnique(Candidate->GetApiVersion());
				}
				else if (Candidate->CanRead(SourcePath))
				{
					Reader = Candidate;
					break;
				}
			}
		}
		bool bRead = false;
		if (Reader)
		{
			FAniMantisSourceTree Tree;
			bRead = Reader->Read(SourcePath, Utf8, Limits, Tree, Out) && !Out.HasErrors();
			FSHA1::HashBuffer(Utf8.GetData(), Utf8.Num(), Document.SourceHash.Hash);
			Document.Elements.Reserve(Tree.Nodes.Num());
			for (FAniMantisSourceNode& Node : Tree.Nodes)
			{
				FAniMantisXmlElement& Element = Document.Elements.AddDefaulted_GetRef();
				Element.Name = MoveTemp(Node.Name);
				Element.Line = Node.Line;
				Element.Parent = Node.Parent;
				Element.Children = MoveTemp(Node.Children);
				for (TPair<FString, FString>& Attribute : Node.Attributes)
				{
					Element.Attributes.Add({ MoveTemp(Attribute.Key), MoveTemp(Attribute.Value) });
				}
			}
		}
		else if (SourcePath.EndsWith(TEXT(".ng"), ESearchCase::IgnoreCase))
		{
			FAniMantisDiagnostic Diagnostic;
			Diagnostic.SourcePath = SourcePath;
			Diagnostic.Code = EAniMantisDiagnosticCode::PathExtension;
			Diagnostic.Message = OtherVersions.IsEmpty()
				? FString(TEXT("no source reader for .ng: enable the AniMantisNodeLang plugin"))
				: FString::Printf(TEXT("no source reader for .ng: a registered reader has interface v%d, AniMantis expects v%d (update AniMantisNodeLang with AniMantis)"),
					OtherVersions[0], IAniMantisSourceReader::ApiVersion);
			Out.Add(MoveTemp(Diagnostic));
		}
		else
		{
			bRead = AniMantisXml::Read(SourcePath, Utf8, ReadLimits, Document, Out);
		}
		if (!bRead || Document.Elements.IsEmpty())
		{
			return nullptr;
		}
		FBuilder Builder(SourcePath, Limits, Out, Document);
		TSharedRef<FAniMantisDefinition, ESPMode::ThreadSafe> Def = Builder.Run();
		if (Builder.ErrorCount() > 0 || Out.HasErrors())
		{
			return nullptr;
		}
		Def->SourcePath = SourcePath;
		Def->SourceHash = Document.SourceHash;
		Def->SourceMask = 0;
		for (const FAniMantisInputDesc& Input : Def->Inputs)
		{
			Def->SourceMask |= 1u << static_cast<uint32>(Input.Source);
		}
		return Def;
	}

	/** Game-thread cache of compiled files, keyed by canonical path and validated by file size, timestamp and the
	 *  compile environment (the condition compilers and source readers registered, the condition mode). */
	struct FCacheEntry
	{
		int64 Size = -1;
		FDateTime Stamp;
		uint32 Environment = 0;
		/** Null: the file did not compile, and Diagnostics say why (it was parsed again on every call). */
		FAniMantisDefinitionPtr Definition;
		FAniMantisDiagnosticList Diagnostics;
	};

	TMap<FString, FCacheEntry>& Cache()
	{
		static TMap<FString, FCacheEntry> Entries;
		return Entries;
	}

	/** The caller's path -> its normalized (relative, absolute) pair (game thread; paths are few). */
	struct FNormalized
	{
		FString Relative;
		FString Absolute;
	};
	TMap<FString, FNormalized>& NormalizedPaths()
	{
		static TMap<FString, FNormalized> Entries;
		return Entries;
	}
}

FAniMantisDefinitionPtr AniMantisCompiler::CompileBytes(const FString& SourcePath, TConstArrayView<uint8> Utf8,
	FAniMantisDiagnosticList& Out, const FAniMantisCompileLimits& Limits)
{
	Out.Reset(Limits.MaxDiagnostics);
	return AniMantisCompilerPrivate::CompileImpl(SourcePath, Utf8, Out, Limits);
}

FAniMantisDefinitionPtr AniMantisCompiler::CompileString(const FString& SourcePath, const FString& Text,
	FAniMantisDiagnosticList& Out, const FAniMantisCompileLimits& Limits)
{
	// With the length: an embedded NUL must reach the parser (which rejects it), not end the source early.
	const FTCHARToUTF8 Utf8(*Text, Text.Len());
	return CompileBytes(SourcePath, MakeArrayView(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length()), Out, Limits);
}

FAniMantisDefinitionPtr AniMantisCompiler::CompileFile(const FString& ProjectRelative, FAniMantisDiagnosticList& Out,
	const FAniMantisCompileLimits& Limits)
{
	Out.Reset(Limits.MaxDiagnostics);
	FString Relative;
	FString Absolute;
	TArray<uint8> Bytes;
	if (!AniMantisSourcePath::Normalize(ProjectRelative, FPaths::ProjectDir(), Relative, Absolute, Out)
		|| !AniMantisSourcePath::ReadBounded(Absolute, Relative, Limits.MaxBytes, Bytes, Out))
	{
		return nullptr;
	}
	return AniMantisCompilerPrivate::CompileImpl(Relative, Bytes, Out, Limits);
}

FAniMantisDefinitionPtr AniMantisCompiler::CompileFileCached(const FString& ProjectRelative, FAniMantisDiagnosticList& Out,
	const bool bForceRecompileIn, const FAniMantisCompileLimits& Limits)
{
	check(IsInGameThread());
	using namespace AniMantisCompilerPrivate;
	Out.Reset(Limits.MaxDiagnostics);
	// The cache holds definitions accepted under the default limits; other limits always compile.
	const FAniMantisCompileLimits Defaults;
	const bool bForceRecompile = bForceRecompileIn || FMemory::Memcmp(&Limits, &Defaults, sizeof(Defaults)) != 0;
	// A spawn wave activates the same graph many times: the path is normalized once, and the environment stamp
	// is cached (EnvironmentStamp).
	FString Relative;
	FString Absolute;
	if (const FNormalized* Known = NormalizedPaths().Find(ProjectRelative))
	{
		Relative = Known->Relative;
		Absolute = Known->Absolute;
	}
	else if (AniMantisSourcePath::Normalize(ProjectRelative, FPaths::ProjectDir(), Relative, Absolute, Out))
	{
		NormalizedPaths().Add(ProjectRelative, {Relative, Absolute});
	}
	else
	{
		return nullptr;
	}
	const uint32 Environment = AniMantisCompiler::EnvironmentStamp();
#if WITH_EDITOR
	// The editor follows the file (hot reload): its size and time stamp validate the cached definition.
	const FFileStatData Stat = IFileManager::Get().GetStatData(*Absolute);
#else
	// A game's graph files do not change while it runs (staged, or in a pak): no file system call per activation
	// once the file compiled. AniMantis.Reload still forces a recompile.
	FFileStatData Stat;
	if (const FCacheEntry* Entry = Cache().Find(Relative); Entry && !bForceRecompile)
	{
		Stat.bIsValid = true;
		Stat.FileSize = Entry->Size;
		Stat.ModificationTime = Entry->Stamp;
	}
	else
	{
		Stat = IFileManager::Get().GetStatData(*Absolute);
	}
#endif
	if (!bForceRecompile && Stat.bIsValid)
	{
		if (const FCacheEntry* Entry = Cache().Find(Relative); Entry && Entry->Size == Stat.FileSize && Entry->Stamp == Stat.ModificationTime && Entry->Environment == Environment)
		{
			if (!Entry->Definition.IsValid())
			{
				Out = Entry->Diagnostics;
			}
			return Entry->Definition;
		}
	}
	FAniMantisDefinitionPtr Definition = CompileFile(ProjectRelative, Out, Limits);
	// A failure is kept as well (by the same size, stamp and environment), with its diagnostics; forced compiles and
	// other limits are not cached.
	if (Stat.bIsValid && (Definition.IsValid() || !bForceRecompile))
	{
		FCacheEntry& Entry = Cache().FindOrAdd(Relative);
		Entry.Size = Stat.FileSize;
		Entry.Stamp = Stat.ModificationTime;
		Entry.Environment = Environment;
		Entry.Definition = Definition;
		Entry.Diagnostics = Definition.IsValid() ? FAniMantisDiagnosticList() : Out;
	}
	return Definition;
}

namespace AniMantisCompilerPrivate
{
	/** Bumped by ClearCache: a switch that changes how conditions compile (AniMantis.NodeLang.Conditions) invalidates
	 *  every cache keyed by the environment, graph assets included. */
	std::atomic<uint32> GEnvironmentRevision{0};
	/** The default environment's stamp at GCachedEnvironmentRevision (game thread). */
	TOptional<uint32> GCachedEnvironment;
	uint32 GCachedEnvironmentRevision = 0;
	uint32 ComputeEnvironmentStamp();
}

uint32 AniMantisCompiler::EnvironmentStamp()
{
	// Computed once and kept until the compilers or readers change (ClearCache, called on every modular feature
	// change) - not under the modular feature lock on every activation. A test override of the mode or the compiler list
	// (thread-local) is never cached.
	using namespace AniMantisCompilerPrivate;
	const bool bDefaultEnvironment = AniMantisConditionPrivate::GMode == EAniMantisConditionMode::Auto && AniMantisConditionPrivate::GList == nullptr;
	const uint32 Revision = GEnvironmentRevision.load(std::memory_order_relaxed);
	if (bDefaultEnvironment && IsInGameThread() && GCachedEnvironment.IsSet() && GCachedEnvironmentRevision == Revision)
	{
		return GCachedEnvironment.GetValue();
	}
	const uint32 Stamp = ComputeEnvironmentStamp();
	if (bDefaultEnvironment && IsInGameThread())
	{
		GCachedEnvironment = Stamp;
		GCachedEnvironmentRevision = Revision;
	}
	return Stamp;
}

uint32 AniMantisCompilerPrivate::ComputeEnvironmentStamp()
{
	// What else decides a definition besides the source text: the condition mode and compilers and the source readers.
	uint32 Stamp = HashCombineFast(GetTypeHash(static_cast<uint8>(AniMantisConditionPrivate::GetMode())),
		AniMantisCompilerPrivate::GEnvironmentRevision.load(std::memory_order_relaxed));
	TArray<const IAniMantisConditionCompiler*> Compilers;
	AniMantisConditionPrivate::GatherCompilers(Compilers);
	for (const IAniMantisConditionCompiler* Compiler : Compilers)
	{
		Stamp = HashCombineFast(Stamp, GetTypeHash(Compiler));
	}
	IModularFeatures::FScopedLockModularFeatureList Lock;
	for (IAniMantisSourceReader* Reader : IModularFeatures::Get().GetModularFeatureImplementations<IAniMantisSourceReader>(IAniMantisSourceReader::GetModularFeatureName()))
	{
		Stamp = HashCombineFast(Stamp, GetTypeHash(Reader));
	}
	return Stamp;
}

void AniMantisCompiler::ClearCache()
{
	AniMantisCompilerPrivate::GEnvironmentRevision.fetch_add(1, std::memory_order_relaxed);
	AniMantisCompilerPrivate::Cache().Reset();
	AniMantisCompilerPrivate::NormalizedPaths().Reset();
}

int32 AniMantisCompiler::GetCacheSize()
{
	return AniMantisCompilerPrivate::Cache().Num();
}
