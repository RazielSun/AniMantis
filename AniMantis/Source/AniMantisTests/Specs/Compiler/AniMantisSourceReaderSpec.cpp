// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "CQTest.h"
#include "Compiler/AniMantisSourceReader.h"
#include "Features/IModularFeatures.h"
#include "Support/AniMantisCompileTestUtils.h"

namespace FAniMantisSourceReaderSpecPrivate
{
	using namespace AniMantisTest;

	FString Xml()
	{
		return FString::Printf(TEXT(
			"<animantis version=\"2\">\n  <inputs>\n    <float id=\"Speed\" source=\"pawn.ground_speed\"/>\n  </inputs>\n"
			"  <resources>\n    <sequence id=\"Idle\" path=\"%s\"/>\n    <blendspace id=\"Jog\" path=\"%s\"/>\n  </resources>\n"
			"  <graph output=\"Out\">\n    <state_machine id=\"Out\">\n      <state id=\"A\" pose=\"IdleP\"/>\n      <state id=\"B\" pose=\"JogP\"/>\n"
			"      <transition from=\"A\" to=\"B\" when=\"Speed gt 3\"/>\n    </state_machine>\n"
			"    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <blendspace id=\"JogP\" asset=\"Jog\" x=\"0\" y=\"Speed\"/>\n  </graph>\n</animantis>\n"),
			IdlePath, JogPath);
	}

	/** Builds by hand the same tree the XML above reads into; owns the ".amtest" extension. */
	class FTestReader : public IAniMantisSourceReader
	{
	public:
		virtual FString GetFormatName() const override { return TEXT("Test"); }
		virtual bool CanRead(const FString& SourcePath) const override { return SourcePath.EndsWith(TEXT(".amtest")); }
		virtual bool Read(const FString& SourcePath, TConstArrayView<uint8> Utf8, const FAniMantisCompileLimits& Limits,
			FAniMantisSourceTree& OutTree, FAniMantisDiagnosticList& OutDiagnostics) const override
		{
			++Calls;
			if (bFail)
			{
				FAniMantisDiagnostic D;
				D.SourcePath = SourcePath;
				D.Line = 7;
				D.Code = EAniMantisDiagnosticCode::XmlMalformed;
				D.Message = TEXT("reader says no");
				OutDiagnostics.Add(MoveTemp(D));
				return false;
			}
			auto Add = [&OutTree](const TCHAR* Name, int32 Parent, std::initializer_list<TPair<FString, FString>> Attributes) -> int32
			{
				FAniMantisSourceNode& Node = OutTree.Nodes.AddDefaulted_GetRef();
				Node.Name = Name;
				Node.Line = OutTree.Nodes.Num();
				Node.Parent = Parent;
				Node.Attributes = Attributes;
				const int32 Index = OutTree.Nodes.Num() - 1;
				if (Parent != INDEX_NONE) OutTree.Nodes[Parent].Children.Add(Index);
				return Index;
			};
			const int32 Root = Add(TEXT("animantis"), INDEX_NONE, { { TEXT("version"), TEXT("2") } });
			const int32 Inputs = Add(TEXT("inputs"), Root, {});
			Add(TEXT("float"), Inputs, { { TEXT("id"), TEXT("Speed") }, { TEXT("source"), TEXT("pawn.ground_speed") } });
			const int32 Resources = Add(TEXT("resources"), Root, {});
			Add(TEXT("sequence"), Resources, { { TEXT("id"), TEXT("Idle") }, { TEXT("path"), IdlePath } });
			Add(TEXT("blendspace"), Resources, { { TEXT("id"), TEXT("Jog") }, { TEXT("path"), JogPath } });
			const int32 Graph = Add(TEXT("graph"), Root, { { TEXT("output"), TEXT("Out") } });
			const int32 Machine = Add(TEXT("state_machine"), Graph, { { TEXT("id"), TEXT("Out") } });
			Add(TEXT("state"), Machine, { { TEXT("id"), TEXT("A") }, { TEXT("pose"), TEXT("IdleP") } });
			Add(TEXT("state"), Machine, { { TEXT("id"), TEXT("B") }, { TEXT("pose"), TEXT("JogP") } });
			Add(TEXT("transition"), Machine, { { TEXT("from"), TEXT("A") }, { TEXT("to"), TEXT("B") }, { TEXT("when"), TEXT("Speed gt 3") } });
			Add(TEXT("sequence"), Graph, { { TEXT("id"), TEXT("IdleP") }, { TEXT("asset"), TEXT("Idle") } });
			Add(TEXT("blendspace"), Graph, { { TEXT("id"), TEXT("JogP") }, { TEXT("asset"), TEXT("Jog") }, { TEXT("x"), TEXT("0") }, { TEXT("y"), TEXT("Speed") } });
			return true;
		}

		bool bFail = false;
		mutable int32 Calls = 0;
	};

	FString Join(const FAniMantisDiagnosticList& List)
	{
		FString All;
		for (const FAniMantisDiagnostic& Item : List.Items) All += Item.ToString() + TEXT("; ");
		return All;
	}

	struct FScopedReader
	{
		explicit FScopedReader(FTestReader& InReader) : Reader(InReader)
		{
			IModularFeatures::Get().RegisterModularFeature(IAniMantisSourceReader::GetModularFeatureName(), &Reader);
		}
		~FScopedReader()
		{
			IModularFeatures::Get().UnregisterModularFeature(IAniMantisSourceReader::GetModularFeatureName(), &Reader);
		}
		FTestReader& Reader;
	};
}

using namespace FAniMantisSourceReaderSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisSourceReaderSpec, "AniMantis.Compiler.SourceReader",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TEST_METHOD(ReaderTreeCompilesLikeXml)
	{
		FAniMantisDiagnosticList XmlOut;
		const FAniMantisDefinitionPtr FromXml = AniMantisCompiler::CompileString(TEXT("test.xml"), Xml(), XmlOut);
		ASSERT_THAT(IsTrue(FromXml.IsValid(), *Join(XmlOut)));

		FTestReader Reader;
		const FScopedReader Scope(Reader);
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr FromReader = AniMantisCompiler::CompileString(TEXT("test.amtest"), TEXT("any bytes"), Out);
		ASSERT_THAT(IsTrue(FromReader.IsValid(), *Join(Out)));
		ASSERT_THAT(AreEqual(1, Reader.Calls));
		ASSERT_THAT(AreEqual(FromXml->Nodes.Num(), FromReader->Nodes.Num()));
		ASSERT_THAT(AreEqual(FromXml->Inputs.Num(), FromReader->Inputs.Num()));
		ASSERT_THAT(AreEqual(FromXml->Machines.Num(), FromReader->Machines.Num()));
		ASSERT_THAT(AreEqual(FromXml->Machines[0].Transitions.Num(), FromReader->Machines[0].Transitions.Num()));
		ASSERT_THAT(AreEqual(FromXml->Machines[0].Transitions[0].Condition.Num(), FromReader->Machines[0].Transitions[0].Condition.Num()));
	}

	TEST_METHOD(ReaderErrorsStopTheCompile)
	{
		FTestReader Reader;
		Reader.bFail = true;
		const FScopedReader Scope(Reader);
		FAniMantisDiagnosticList Out;
		ASSERT_THAT(IsFalse(AniMantisCompiler::CompileString(TEXT("bad.amtest"), TEXT("x"), Out).IsValid()));
		ASSERT_THAT(IsTrue(Out.HasErrors()));
		ASSERT_THAT(AreEqual(7, Out.Items[0].Line));
	}

	TEST_METHOD(NgWithoutReaderIsAClearError)
	{
		bool bNgReader = false;
		{
			IModularFeatures::FScopedLockModularFeatureList Lock;
			for (IAniMantisSourceReader* Reader : IModularFeatures::Get().GetModularFeatureImplementations<IAniMantisSourceReader>(IAniMantisSourceReader::GetModularFeatureName()))
			{
				bNgReader |= Reader->CanRead(TEXT("x.ng"));
			}
		}
		if (bNgReader)
		{
			AddInfo(TEXT("a .ng reader is registered in this host (AniMantisNodeLang): nothing to check"));
			return;
		}
		FAniMantisDiagnosticList Out;
		ASSERT_THAT(IsFalse(AniMantisCompiler::CompileString(TEXT("x.ng"), TEXT("animantis(version: 2)"), Out).IsValid()));
		ASSERT_THAT(IsTrue(Out.Items[0].Code == EAniMantisDiagnosticCode::PathExtension, *Join(Out)));
	}
};

#endif
