// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "CQTest.h"
#include "Support/AniMantisCompileTestUtils.h"

/* M5: smoothed float inputs, <float ... rise="seconds" fall="seconds"/> (half-lives). */
namespace FAniMantisCompilerSmoothingSpecPrivate
{
	using namespace AniMantisTest;

	/** Inputs spliced in (one per line), a blend2 reading the first float id "E". */
	FString WithInputs(const FString& Inputs, const int32 Version = 2)
	{
		return FString::Printf(TEXT("<animantis version=\"%d\">\n  <inputs>\n%s\n  </inputs>\n  <resources>\n    <sequence id=\"Idle\" path=\"%s\"/>\n  </resources>\n")
			TEXT("  <graph output=\"Out\">\n    <blend2 id=\"Out\" a=\"A\" b=\"B\" alpha=\"E\"/>\n    <sequence id=\"A\" asset=\"Idle\"/>\n    <sequence id=\"B\" asset=\"Idle\"/>\n  </graph>\n</animantis>\n"),
			Version, *Inputs, IdlePath);
	}

	FAniMantisDefinitionPtr Compile(const FString& Xml, FString& Why)
	{
		FAniMantisDiagnosticList Out;
		FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Xml, Out);
		for (const FAniMantisDiagnostic& Item : Out.Items)
		{
			Why += Item.ToString() + TEXT("; ");
		}
		return Def;
	}
}

using namespace FAniMantisCompilerSmoothingSpecPrivate;

#define ANIMANTIS_ROW(Name, Xml, Code, Marker) \
	TEST_METHOD(Name) { ASSERT_THAT(AreEqual(FString(), ExpectOne(Xml, EAniMantisDiagnosticCode::Code, Marker))); }

TEST_CLASS_WITH_FLAGS(FAniMantisCompilerSmoothingSpec, "AniMantis.Compiler.Smoothing",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TEST_METHOD(RiseAndFallAreHalfLives)
	{
		FString Why;
		const FAniMantisDefinitionPtr Def = Compile(WithInputs(TEXT("    <float id=\"E\" source=\"owner.Stamina\" rise=\"0.5\" fall=\"3\"/>\n    <float id=\"H\" source=\"host\" default=\"1\" rise=\"0.25\"/>\n    <float id=\"P\" source=\"pawn.ground_speed\" fall=\"1\" range_in=\"0 600\" range_out=\"0 1\"/>")), Why);
		ASSERT_THAT(IsTrue(Def.IsValid(), Why));
		const FAniMantisInputDesc& E = Def->Inputs[Def->FindInput(TEXT("E"))];
		ASSERT_THAT(IsTrue(E.bSmoothed && E.RiseHalfLife == 0.5f && E.FallHalfLife == 3.f));
		const FAniMantisInputDesc& H = Def->Inputs[Def->FindInput(TEXT("H"))];
		ASSERT_THAT(IsTrue(H.bSmoothed && H.RiseHalfLife == 0.25f && H.FallHalfLife == 0.f, TEXT("a missing half-life follows at once")));
		ASSERT_THAT(IsTrue(H.Default == 1.f && H.Source == EAniMantisInputSource::Host));
		const FAniMantisInputDesc& P = Def->Inputs[Def->FindInput(TEXT("P"))];
		ASSERT_THAT(IsTrue(P.bSmoothed && P.bRemap && P.RiseHalfLife == 0.f && P.FallHalfLife == 1.f, TEXT("smoothing after a remap")));
	}

	TEST_METHOD(ZeroHalfLivesAreNotSmoothed)
	{
		FString Why;
		const FAniMantisDefinitionPtr Def = Compile(WithInputs(TEXT("    <float id=\"E\" source=\"host\" rise=\"0\" fall=\"0\"/>\n    <float id=\"F\" source=\"host\"/>")), Why);
		ASSERT_THAT(IsTrue(Def.IsValid(), Why));
		ASSERT_THAT(IsFalse(Def->Inputs[0].bSmoothed));
		ASSERT_THAT(IsFalse(Def->Inputs[1].bSmoothed));
	}

	ANIMANTIS_ROW(NegativeRise, WithInputs(TEXT("    <float id=\"E\" source=\"host\" rise=\"-1\"/>")), InvalidNumber, TEXT("id=\"E\""))
	ANIMANTIS_ROW(MalformedFall, WithInputs(TEXT("    <float id=\"E\" source=\"host\" fall=\"slow\"/>")), InvalidNumber, TEXT("id=\"E\""))
	ANIMANTIS_ROW(NotOnBools, WithInputs(TEXT("    <float id=\"E\" source=\"host\"/>\n    <bool id=\"T\" source=\"host\" rise=\"1\"/>")), UnknownAttribute, TEXT("id=\"T\""))
	ANIMANTIS_ROW(NotOnVectors, WithInputs(TEXT("    <float id=\"E\" source=\"host\"/>\n    <vector id=\"V\" source=\"host\" fall=\"1\"/>")), UnknownAttribute, TEXT("id=\"V\""))
	ANIMANTIS_ROW(NotInVersion1, WithInputs(TEXT("    <float id=\"E\" source=\"host\" rise=\"1\"/>"), 1), UnknownAttribute, TEXT("id=\"E\""))
};

#undef ANIMANTIS_ROW
#endif
