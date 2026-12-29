// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "CQTest.h"
#include "Support/AniMantisCompileTestUtils.h"

namespace FAniMantisCompilerValidSpecPrivate
{
	using namespace AniMantisTest;

	FAniMantisDefinitionPtr Compile(const FString& Xml, FAniMantisDiagnosticList& Out)
	{
		return AniMantisCompiler::CompileString(TEXT("test.xml"), Xml, Out);
	}

	bool SameExceptChildren(const FAniMantisNodeDesc& L, const FAniMantisNodeDesc& R)
	{
		return L.Id == R.Id && L.Kind == R.Kind && L.Line == R.Line && L.ResourceIndex == R.ResourceIndex && L.bLoop == R.bLoop
			&& L.PlayRate == R.PlayRate && L.X == R.X && L.Y == R.Y && L.Alpha == R.Alpha;
	}
}

using namespace FAniMantisCompilerValidSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisCompilerValidSpec, "AniMantis.Compiler.Valid",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TEST_METHOD(MinimalSequenceCompiles)
	{
		FDocParts Parts;
		Parts.Inputs.Empty();
		Parts.Resources = FString::Printf(TEXT("    <sequence id=\"Idle\" path=\"%s\"/>"), IdlePath);
		Parts.GraphAttributes = TEXT("output=\"IdleP\"");
		Parts.Nodes = TEXT("    <sequence id=\"IdleP\" asset=\"Idle\"/>");
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Definition = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Definition.IsValid()));
		ASSERT_THAT(IsFalse(Out.HasErrors()));
		ASSERT_THAT(AreEqual(0, Definition->Inputs.Num()));
		ASSERT_THAT(AreEqual(1, Definition->Resources.Num()));
		ASSERT_THAT(AreEqual(1, Definition->Nodes.Num()));
		ASSERT_THAT(AreEqual(0, Definition->OutputNode));
		const FAniMantisNodeDesc& Node = Definition->Nodes[0];
		ASSERT_THAT(AreEqual(0, Node.ResourceIndex));
		ASSERT_THAT(IsTrue(Node.bLoop));
		ASSERT_THAT(IsTrue(Node.PlayRate == FAniMantisFloatBinding{INDEX_NONE, 1.f}));
		ASSERT_THAT(IsTrue(Definition->Resources[0].Path == FSoftObjectPath(IdlePath)));
		ASSERT_THAT(AreEqual(1, Definition->FormatVersion));
	}

	TEST_METHOD(Blend2OfTwoSequencesResolvesChildren)
	{
		FDocParts Parts;
		Parts.Resources = FString::Printf(TEXT("    <sequence id=\"Idle\" path=\"%s\"/>"), IdlePath);
		Parts.Nodes = TEXT("    <blend2 id=\"Out\" a=\"One\" b=\"Two\" alpha=\"0.25\"/>\n    <sequence id=\"One\" asset=\"Idle\" loop=\"false\"/>\n    <sequence id=\"Two\" asset=\"Idle\" play_rate=\"Speed\"/>");
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Definition = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Definition.IsValid()));
		const FAniMantisNodeDesc& Blend = Definition->Nodes[0];
		ASSERT_THAT(AreEqual(0, Definition->OutputNode));
		ASSERT_THAT(AreEqual(1, Blend.ChildA));
		ASSERT_THAT(AreEqual(2, Blend.ChildB));
		ASSERT_THAT(AreEqual(INDEX_NONE, Blend.Alpha.InputIndex));
		ASSERT_THAT(IsTrue(Blend.Alpha.Literal == 0.25f));
		ASSERT_THAT(IsFalse(Definition->Nodes[1].bLoop));
		ASSERT_THAT(AreEqual(0, Definition->Nodes[2].PlayRate.InputIndex));
	}

	TEST_METHOD(BlendSpaceBindsXAndYToInputs)
	{
		FAniMantisDiagnosticList Out;
		FDocParts Parts;
		Parts.GraphAttributes = TEXT("output=\"JogP\"");
		Parts.Nodes = TEXT("    <blendspace id=\"JogP\" asset=\"Jog\" x=\"Alpha\" y=\"Speed\"/>");
		const FAniMantisDefinitionPtr Definition = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Definition.IsValid()));
		const FAniMantisNodeDesc& Node = Definition->Nodes[0];
		ASSERT_THAT(AreEqual(1, Node.ResourceIndex));
		ASSERT_THAT(AreEqual(1, Node.X.InputIndex));
		ASSERT_THAT(AreEqual(0, Node.Y.InputIndex));
		ASSERT_THAT(IsTrue(Definition->Inputs[1].Default == 0.5f));
	}

	TEST_METHOD(SpecExampleCompilesWithRemap)
	{
		const FString Xml = FString::Printf(TEXT(R"(<animantis version="1">
  <inputs>
    <float id="Speed" source="pawn.ground_speed"/>
    <float id="Direction" source="pawn.velocity_yaw"/>
    <float id="MoveAlpha" source="pawn.ground_speed"
           range_in="0 150" range_out="0 1"/>
  </inputs>
  <resources>
    <sequence id="Idle" path="%s"/>
    <blendspace id="Jog" path="%s"/>
  </resources>
  <graph output="Locomotion">
    <blend2 id="Locomotion" a="IdlePlayer" b="JogPlayer" alpha="MoveAlpha"/>
    <sequence id="IdlePlayer" asset="Idle" loop="true"/>
    <blendspace id="JogPlayer" asset="Jog" x="Direction" y="Speed"/>
  </graph>
</animantis>
)"), IdlePath, JogPath);
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Definition = Compile(Xml, Out);
		ASSERT_THAT(IsTrue(Definition.IsValid()));
		ASSERT_THAT(AreEqual(3, Definition->Inputs.Num()));
		ASSERT_THAT(AreEqual(2, Definition->Resources.Num()));
		ASSERT_THAT(AreEqual(3, Definition->Nodes.Num()));
		const FAniMantisInputDesc& Remapped = Definition->Inputs[2];
		ASSERT_THAT(IsTrue(Remapped.bRemap));
		ASSERT_THAT(IsTrue(Remapped.RangeIn == FVector2f(0.f, 150.f)));
		ASSERT_THAT(IsTrue(Remapped.RangeOut == FVector2f(0.f, 1.f)));
		ASSERT_THAT(IsTrue(Remapped.Source == EAniMantisInputSource::PawnGroundSpeed));
		ASSERT_THAT(IsTrue(Definition->Inputs[1].Source == EAniMantisInputSource::PawnVelocityYaw));
		ASSERT_THAT(AreEqual(2, Definition->Nodes[0].Alpha.InputIndex));
		ASSERT_THAT(AreEqual(0, Definition->FindNode(TEXT("Locomotion"))));
		ASSERT_THAT(AreEqual(1, Definition->FindInput(TEXT("Direction"))));
		ASSERT_THAT(IsTrue(Definition->SourcePath == TEXT("test.xml")));
	}

	TEST_METHOD(ReversedRangesCompile)
	{
		FDocParts Parts;
		Parts.Inputs = TEXT("    <float id=\"Rev\" source=\"pawn.ground_speed\" range_in=\"150 0\" range_out=\"1 0\"/>");
		Parts.Nodes = TEXT("    <blend2 id=\"Out\" a=\"One\" b=\"Two\" alpha=\"Rev\"/>\n    <sequence id=\"One\" asset=\"Idle\"/>\n    <sequence id=\"Two\" asset=\"Idle\"/>");
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Definition = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Definition.IsValid()));
		ASSERT_THAT(IsTrue(Definition->Inputs[0].RangeIn == FVector2f(150.f, 0.f)));
	}

	TEST_METHOD(SourceHashIsTheSha1OfTheExactBytes)
	{
		const FString Xml = StandardXml();
		const FTCHARToUTF8 Utf8(*Xml, Xml.Len());
		FSHAHash Expected;
		FSHA1::HashBuffer(Utf8.Get(), Utf8.Length(), Expected.Hash);
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Definition = Compile(Xml, Out);
		ASSERT_THAT(IsTrue(Definition.IsValid()));
		ASSERT_THAT(IsTrue(Definition->SourceHash == Expected));
	}

	TEST_METHOD(SwappingAAndBChangesOnlyThatNodesChildLinks)
	{
		FDocParts Original;
		FDocParts Swapped;
		Swapped.Nodes = Original.Nodes.Replace(TEXT("a=\"IdleP\" b=\"JogP\""), TEXT("a=\"JogP\" b=\"IdleP\""));
		ASSERT_THAT(IsTrue(Swapped.Nodes != Original.Nodes));
		FAniMantisDiagnosticList OutA;
		FAniMantisDiagnosticList OutB;
		const FAniMantisDefinitionPtr A = Compile(Original.ToString(), OutA);
		const FAniMantisDefinitionPtr B = Compile(Swapped.ToString(), OutB);
		ASSERT_THAT(IsTrue(A.IsValid() && B.IsValid()));
		ASSERT_THAT(AreEqual(A->Nodes.Num(), B->Nodes.Num()));
		for (int32 Index = 0; Index < A->Nodes.Num(); ++Index)
		{
			ASSERT_THAT(IsTrue(SameExceptChildren(A->Nodes[Index], B->Nodes[Index])));
		}
		ASSERT_THAT(AreEqual(A->Nodes[0].ChildA, B->Nodes[0].ChildB));
		ASSERT_THAT(AreEqual(A->Nodes[0].ChildB, B->Nodes[0].ChildA));
		ASSERT_THAT(IsTrue(A->Nodes[0].ChildA != A->Nodes[0].ChildB));
		ASSERT_THAT(IsTrue(A->Inputs.Num() == B->Inputs.Num() && A->Resources.Num() == B->Resources.Num()));
	}
};
#endif
