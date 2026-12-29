// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "CQTest.h"
#include "Support/AniMantisCompileTestUtils.h"

using namespace AniMantisTest;

TEST_CLASS_WITH_FLAGS(FAniMantisCompilerLimitSpec, "AniMantis.Compiler.Limits",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TEST_METHOD(ByteLimitFailsBeforeParsing)
	{
		FAniMantisCompileLimits Limits;
		Limits.MaxBytes = 16;
		ASSERT_THAT(AreEqual(FString(), ExpectOne(StandardXml(), EAniMantisDiagnosticCode::LimitBytes, FString(), Limits)));
	}

	TEST_METHOD(ElementLimit)
	{
		FAniMantisCompileLimits Limits;
		Limits.MaxElements = 4;
		ASSERT_THAT(AreEqual(FString(), ExpectOne(StandardXml(), EAniMantisDiagnosticCode::LimitElements, TEXT("<resources>"), Limits)));
	}

	TEST_METHOD(DepthLimit)
	{
		FAniMantisCompileLimits Limits;
		Limits.MaxDepth = 2;
		ASSERT_THAT(AreEqual(FString(), ExpectOne(StandardXml(), EAniMantisDiagnosticCode::LimitDepth, TEXT("id=\"Speed\""), Limits)));
	}

	TEST_METHOD(AttributeLimit)
	{
		FAniMantisCompileLimits Limits;
		Limits.MaxAttributes = 1;
		ASSERT_THAT(AreEqual(FString(), ExpectOne(StandardXml(), EAniMantisDiagnosticCode::LimitAttributes, TEXT("id=\"Speed\""), Limits)));
	}

	TEST_METHOD(InputLimit)
	{
		FAniMantisCompileLimits Limits;
		Limits.MaxInputs = 1;
		ASSERT_THAT(AreEqual(FString(), ExpectOne(StandardXml(), EAniMantisDiagnosticCode::LimitInputs, TEXT("id=\"Alpha\" source"), Limits)));
	}

	TEST_METHOD(ResourceLimit)
	{
		FAniMantisCompileLimits Limits;
		Limits.MaxResources = 1;
		ASSERT_THAT(AreEqual(FString(), ExpectOne(StandardXml(), EAniMantisDiagnosticCode::LimitResources, TEXT("id=\"Jog\" path"), Limits)));
	}

	TEST_METHOD(NodeLimit)
	{
		FAniMantisCompileLimits Limits;
		Limits.MaxNodes = 2;
		ASSERT_THAT(AreEqual(FString(), ExpectOne(StandardXml(), EAniMantisDiagnosticCode::LimitNodes, TEXT("id=\"JogP\""), Limits)));
	}

	TEST_METHOD(IdLengthLimit)
	{
		FDocParts Parts;
		Parts.Nodes += TEXT("\n    <sequence id=\"ExtremelyLongIdentifier\" asset=\"Idle\"/>");
		FAniMantisCompileLimits Limits;
		Limits.MaxIdLength = 8;
		ASSERT_THAT(AreEqual(FString(), ExpectOne(Parts.ToString(), EAniMantisDiagnosticCode::LimitIdLength, TEXT("ExtremelyLong"), Limits)));
	}

	TEST_METHOD(DiagnosticListIsBounded)
	{
		FDocParts Parts;
		for (int32 Index = 0; Index < 40; ++Index)
		{
			Parts.Nodes += FString::Printf(TEXT("\n    <bogus%d/>"), Index);
		}
		FAniMantisCompileLimits Limits;
		Limits.MaxDiagnostics = 8;
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Definition = AniMantisCompiler::CompileString(TEXT("test.xml"), Parts.ToString(), Out, Limits);
		ASSERT_THAT(IsFalse(Definition.IsValid()));
		ASSERT_THAT(AreEqual(8, Out.Items.Num()));
		ASSERT_THAT(IsTrue(Out.Items.Last().Code == EAniMantisDiagnosticCode::LimitDiagnostics));
		ASSERT_THAT(IsTrue(Out.IsTruncated()));
		ASSERT_THAT(IsTrue(Out.Items[0].Code == EAniMantisDiagnosticCode::UnknownElement));
	}

	TEST_METHOD(ResetClampsAndClearsStaleDiagnostics)
	{
		FAniMantisDiagnosticList Out;
		Out.Items.AddDefaulted();
		Out.Reset(0);
		ASSERT_THAT(AreEqual(1, Out.Max));
		ASSERT_THAT(AreEqual(0, Out.Items.Num()));
		FAniMantisDiagnostic First;
		ASSERT_THAT(IsFalse(Out.Add(First)));
		ASSERT_THAT(AreEqual(1, Out.Items.Num()));
		ASSERT_THAT(IsTrue(Out.Items[0].Code == EAniMantisDiagnosticCode::LimitDiagnostics));
	}
};
#endif
