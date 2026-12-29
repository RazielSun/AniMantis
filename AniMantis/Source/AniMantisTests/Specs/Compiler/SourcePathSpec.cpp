// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "CQTest.h"
#include "Compiler/AniMantisSourcePath.h"
#include "Misc/Paths.h"
#include "Support/AniMantisCompileTestUtils.h"

namespace FAniMantisSourcePathSpecPrivate
{
	FString MinimalFixture() { return AniMantisTest::PluginFile(TEXT("Fixtures/compiler/minimal_sequence.xml")); }
	FString OversizeFixture() { return AniMantisTest::PluginFile(TEXT("Fixtures/compiler/oversize_ok.xml")); }

	FString NormalizeError(const FString& In, EAniMantisDiagnosticCode Code)
	{
		FAniMantisDiagnosticList Out;
		FString Relative;
		FString Absolute;
		const bool bOk = AniMantisSourcePath::Normalize(In, FPaths::ProjectDir(), Relative, Absolute, Out);
		if (bOk || Out.Items.Num() != 1 || Out.Items[0].Code != Code)
		{
			return FString::Printf(TEXT("'%s': expected %s, got ok=%d with %d items"), *In, LexToString(Code), bOk, Out.Items.Num());
		}
		return FString();
	}
}

using namespace FAniMantisSourcePathSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisSourcePathSpec, "AniMantis.Compiler.SourcePath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TEST_METHOD(EmptyPath)
	{
		ASSERT_THAT(AreEqual(FString(), NormalizeError(FString(), EAniMantisDiagnosticCode::PathEmpty)));
	}

	TEST_METHOD(AbsolutePaths)
	{
		ASSERT_THAT(AreEqual(FString(), NormalizeError(TEXT("/etc/passwd.xml"), EAniMantisDiagnosticCode::PathAbsolute)));
		ASSERT_THAT(AreEqual(FString(), NormalizeError(TEXT("C:/x.xml"), EAniMantisDiagnosticCode::PathAbsolute)));
		ASSERT_THAT(AreEqual(FString(), NormalizeError(TEXT("\\x.xml"), EAniMantisDiagnosticCode::PathAbsolute)));
	}

	TEST_METHOD(TraversalPaths)
	{
		ASSERT_THAT(AreEqual(FString(), NormalizeError(TEXT("../x.xml"), EAniMantisDiagnosticCode::PathTraversal)));
		ASSERT_THAT(AreEqual(FString(), NormalizeError(TEXT("foo/../../x.xml"), EAniMantisDiagnosticCode::PathTraversal)));
		ASSERT_THAT(AreEqual(FString(), NormalizeError(TEXT("foo\\..\\x.xml"), EAniMantisDiagnosticCode::PathTraversal)));
	}

	TEST_METHOD(ExtensionMustBeLowercaseXml)
	{
		ASSERT_THAT(AreEqual(FString(), NormalizeError(TEXT("a/b.XML"), EAniMantisDiagnosticCode::PathExtension)));
		ASSERT_THAT(AreEqual(FString(), NormalizeError(TEXT("a/b.json"), EAniMantisDiagnosticCode::PathExtension)));
		ASSERT_THAT(AreEqual(FString(), NormalizeError(TEXT("a/b"), EAniMantisDiagnosticCode::PathExtension)));
	}

	TEST_METHOD(RelativePathNormalizesToCanonicalForm)
	{
		FAniMantisDiagnosticList Out;
		FString Relative;
		FString Absolute;
		ASSERT_THAT(IsTrue(AniMantisSourcePath::Normalize(TEXT("./Content\\AniMantis//a.xml"), FPaths::ProjectDir(), Relative, Absolute, Out)));
		ASSERT_THAT(IsTrue(Relative == TEXT("Content/AniMantis/a.xml")));
		ASSERT_THAT(IsTrue(FPaths::IsUnderDirectory(Absolute, FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()))));
		ASSERT_THAT(AreEqual(0, Out.Items.Num()));
	}

	TEST_METHOD(MissingFileFailsToRead)
	{
		ANIMANTIS_NEEDS_PLUGIN_IN_PROJECT();
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Definition = AniMantisCompiler::CompileFile(AniMantisTest::PluginFile(TEXT("Fixtures/compiler/missing.xml")), Out);
		ASSERT_THAT(IsFalse(Definition.IsValid()));
		ASSERT_THAT(AreEqual(1, Out.Items.Num()));
		ASSERT_THAT(IsTrue(Out.Items[0].Code == EAniMantisDiagnosticCode::FileReadFailed));
	}

	TEST_METHOD(FixtureCompilesThroughCompileFile)
	{
		ANIMANTIS_NEEDS_PLUGIN_IN_PROJECT();
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Definition = AniMantisCompiler::CompileFile(MinimalFixture(), Out);
		ASSERT_THAT(IsTrue(Definition.IsValid()));
		ASSERT_THAT(IsFalse(Out.HasErrors()));
		ASSERT_THAT(IsTrue(Definition->SourcePath == MinimalFixture()));
		ASSERT_THAT(AreEqual(1, Definition->Nodes.Num()));
	}

	TEST_METHOD(OversizeFixtureCompilesWithDefaultLimits)
	{
		ANIMANTIS_NEEDS_PLUGIN_IN_PROJECT();
		FAniMantisDiagnosticList Out;
		ASSERT_THAT(IsTrue(AniMantisCompiler::CompileFile(OversizeFixture(), Out).IsValid()));
	}

	TEST_METHOD(OversizeFixtureFailsTheByteLimitBeforeParsing)
	{
		ANIMANTIS_NEEDS_PLUGIN_IN_PROJECT();
		FAniMantisCompileLimits Limits;
		Limits.MaxBytes = 64;
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Definition = AniMantisCompiler::CompileFile(OversizeFixture(), Out, Limits);
		ASSERT_THAT(IsFalse(Definition.IsValid()));
		ASSERT_THAT(AreEqual(1, Out.Items.Num()));
		ASSERT_THAT(IsTrue(Out.Items[0].Code == EAniMantisDiagnosticCode::LimitBytes));
		ASSERT_THAT(AreEqual(0, Out.Items[0].Line));
	}
};
#endif
