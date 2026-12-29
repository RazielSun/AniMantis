// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "CQTest.h"
#include "Support/AniMantisCompileTestUtils.h"

namespace FAniMantisCompilerDiagnosticSpecPrivate
{
	using namespace AniMantisTest;

	/** Standard document with the node block replaced. */
	FString WithNodes(const FString& Nodes, const FString& Output = TEXT("output=\"Out\""))
	{
		FDocParts Parts;
		Parts.Nodes = Nodes;
		Parts.GraphAttributes = Output;
		return Parts.ToString();
	}

	/** Standard document with one extra node line appended after the standard nodes. */
	FString WithExtraNode(const FString& Node)
	{
		FDocParts Parts;
		Parts.Nodes += TEXT("\n") + Node;
		return Parts.ToString();
	}

	FString WithExtraInput(const FString& Input)
	{
		FDocParts Parts;
		Parts.Inputs += TEXT("\n") + Input;
		return Parts.ToString();
	}

	FString WithExtraResource(const FString& Resource)
	{
		FDocParts Parts;
		Parts.Resources += TEXT("\n") + Resource;
		return Parts.ToString();
	}

	FString WithAlpha(const FString& Alpha)
	{
		return WithNodes(FString::Printf(TEXT("    <blend2 id=\"Out\" a=\"One\" b=\"Two\" alpha=\"%s\"/>\n    <sequence id=\"One\" asset=\"Idle\"/>\n    <sequence id=\"Two\" asset=\"Idle\"/>"), *Alpha));
	}

	FString ExpectBytes(const FString& Xml, EAniMantisDiagnosticCode Code, int32 Line, const TArray<uint8>& Bytes)
	{
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Definition = AniMantisCompiler::CompileBytes(TEXT("test.xml"), Bytes, Out);
		if (Definition.IsValid() || Out.Items.Num() != 1 || Out.Items[0].Code != Code || Out.Items[0].Line != Line)
		{
			return FString::Printf(TEXT("expected %s at %d, got %d items, first %s"), LexToString(Code), Line, Out.Items.Num(),
				Out.Items.Num() ? *Out.Items[0].ToString() : TEXT("none"));
		}
		return FString();
	}
}

using namespace FAniMantisCompilerDiagnosticSpecPrivate;

#define ANIMANTIS_ROW(Name, Xml, Code, Marker) \
	TEST_METHOD(Name) { ASSERT_THAT(AreEqual(FString(), ExpectOne(Xml, EAniMantisDiagnosticCode::Code, Marker))); }

TEST_CLASS_WITH_FLAGS(FAniMantisCompilerDiagnosticSpec, "AniMantis.Compiler.Diagnostics",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	// Reader codes.
	ANIMANTIS_ROW(MalformedXml, StandardXml().Replace(TEXT("</graph>"), TEXT("</wrong>")), XmlMalformed, TEXT("</wrong>"))
	ANIMANTIS_ROW(ProcessingInstructionIsForbidden, WithExtraNode(TEXT("    <?pi data?>")), XmlForbiddenConstruct, TEXT("<?pi"))
	ANIMANTIS_ROW(DoctypeIsForbidden, TEXT("<!DOCTYPE animantis>\n") + StandardXml(), XmlForbiddenConstruct, TEXT("<!DOCTYPE"))
	ANIMANTIS_ROW(CdataIsForbidden, WithExtraNode(TEXT("    <![CDATA[x]]>")), XmlForbiddenConstruct, TEXT("<![CDATA["))
	ANIMANTIS_ROW(TextIsRejected, WithExtraNode(TEXT("    hello")), XmlText, TEXT("hello"))
	ANIMANTIS_ROW(DuplicateAttribute, WithExtraNode(TEXT("    <sequence id=\"S\" id=\"T\" asset=\"Idle\"/>")), XmlDuplicateAttribute, TEXT("id=\"T\""))

	TEST_METHOD(InvalidUtf8Byte)
	{
		const FString Xml = WithExtraNode(TEXT("    <sequence id=\"S\" asset=\"Idle\" loop=\"true\"/><!-- ? -->"));
		const FTCHARToUTF8 Utf8(*Xml, Xml.Len());
		TArray<uint8> Bytes(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
		const int32 At = Bytes.Find('?');
		ASSERT_THAT(IsTrue(At != INDEX_NONE));
		Bytes[At] = 0xFF;
		ASSERT_THAT(AreEqual(FString(), ExpectBytes(Xml, EAniMantisDiagnosticCode::XmlInvalidUtf8, LineOf(Xml, TEXT("<!--")), Bytes)));
	}

	// Structure.
	ANIMANTIS_ROW(UnknownElement, WithExtraNode(TEXT("    <bogus/>")), UnknownElement, TEXT("<bogus"))
	ANIMANTIS_ROW(UnknownAttribute, WithExtraNode(TEXT("    <sequence id=\"S\" asset=\"Idle\" zzz=\"1\"/>")), UnknownAttribute, TEXT("zzz"))
	ANIMANTIS_ROW(AttributeNamesAreCaseSensitive, WithExtraNode(TEXT("    <sequence id=\"S\" asset=\"Idle\" Loop=\"true\"/>")), UnknownAttribute, TEXT("Loop"))
	ANIMANTIS_ROW(DefaultOnlyOnHostInputs, WithExtraInput(TEXT("    <float id=\"D\" source=\"pawn.ground_speed\" default=\"1\"/>")), UnknownAttribute, TEXT("id=\"D\""))
	ANIMANTIS_ROW(MisplacedElement, WithExtraNode(TEXT("    <float id=\"Mis\" source=\"host\"/>")), MisplacedElement, TEXT("id=\"Mis\""))
	ANIMANTIS_ROW(MissingAttribute, WithExtraNode(TEXT("    <sequence id=\"NoAsset\"/>")), MissingAttribute, TEXT("NoAsset"))
	ANIMANTIS_ROW(MissingVersion, StandardXml().Replace(TEXT(" version=\"1\""), TEXT("")), MissingAttribute, TEXT("<animantis"))
	ANIMANTIS_ROW(InvalidVersion, StandardXml().Replace(TEXT("version=\"1\""), TEXT("version=\"3\"")), InvalidVersion, TEXT("<animantis"))
	ANIMANTIS_ROW(DuplicateSection, StandardXml().Replace(TEXT("</animantis>"), TEXT("<resources/>\n</animantis>")), DuplicateSection, TEXT("<resources/>"))
	ANIMANTIS_ROW(MissingGraph, TEXT("<animantis version=\"1\">\n</animantis>\n"), MissingGraph, TEXT("<animantis"))
	ANIMANTIS_ROW(EmptyId, WithExtraNode(TEXT("    <sequence id=\"\" asset=\"Idle\"/>")), EmptyId, TEXT("id=\"\""))
	ANIMANTIS_ROW(DuplicateInputId, WithExtraInput(TEXT("    <float id=\"Speed\" source=\"host\"/>")), DuplicateId, TEXT("source=\"host\"/>"))
	ANIMANTIS_ROW(DuplicateResourceId, WithExtraResource(TEXT("    <sequence id=\"Idle\" path=\"/Game/Dup.Dup\"/>")), DuplicateId, TEXT("/Game/Dup"))
	ANIMANTIS_ROW(DuplicateNodeId, WithExtraNode(TEXT("    <sequence id=\"IdleP\" asset=\"Idle\" loop=\"true\"/>")), DuplicateId, TEXT("loop=\"true\""))
	ANIMANTIS_ROW(InvalidSource, WithExtraInput(TEXT("    <float id=\"Bad\" source=\"bogus\"/>")), InvalidSource, TEXT("id=\"Bad\""))

	// References.
	ANIMANTIS_ROW(UnresolvedResource, WithExtraNode(TEXT("    <sequence id=\"S\" asset=\"Nope\"/>")), UnresolvedReference, TEXT("asset=\"Nope\""))
	ANIMANTIS_ROW(UnresolvedChildNode, WithNodes(TEXT("    <blend2 id=\"Out\" a=\"Nope\" b=\"One\" alpha=\"0.5\"/>\n    <sequence id=\"One\" asset=\"Idle\"/>")), UnresolvedReference, TEXT("a=\"Nope\""))
	ANIMANTIS_ROW(UnresolvedInput, WithAlpha(TEXT("Nope")), UnresolvedReference, TEXT("alpha=\"Nope\""))
	ANIMANTIS_ROW(UnresolvedOutput, StandardXml().Replace(TEXT("output=\"Out\""), TEXT("output=\"Nope\"")), UnresolvedReference, TEXT("<graph"))
	ANIMANTIS_ROW(NodeNamedAsFloat, WithAlpha(TEXT("One")), InputKindMismatch, TEXT("alpha=\"One\""))
	ANIMANTIS_ROW(ResourceNamedAsFloat, WithAlpha(TEXT("Idle")), InputKindMismatch, TEXT("alpha=\"Idle\""))
	ANIMANTIS_ROW(SequenceNamesBlendSpaceResource, WithExtraNode(TEXT("    <sequence id=\"S\" asset=\"Jog\"/>")), ResourceKindMismatch, TEXT("id=\"S\""))
	ANIMANTIS_ROW(BlendSpaceNamesSequenceResource, WithExtraNode(TEXT("    <blendspace id=\"B\" asset=\"Idle\" x=\"0\" y=\"0\"/>")), ResourceKindMismatch, TEXT("id=\"B\""))

	// Values.
	ANIMANTIS_ROW(InvalidBool, WithExtraNode(TEXT("    <sequence id=\"S\" asset=\"Idle\" loop=\"True\"/>")), InvalidBool, TEXT("loop=\"True\""))
	ANIMANTIS_ROW(NanIsNotANumber, WithAlpha(TEXT("NaN")), InvalidNumber, TEXT("alpha=\"NaN\""))
	ANIMANTIS_ROW(InfIsNotANumber, WithAlpha(TEXT("inf")), InvalidNumber, TEXT("alpha=\"inf\""))
	ANIMANTIS_ROW(TrailingJunkIsNotANumber, WithAlpha(TEXT("1.5abc")), InvalidNumber, TEXT("alpha=\"1.5abc\""))
	ANIMANTIS_ROW(InvalidDefault, WithExtraInput(TEXT("    <float id=\"D\" source=\"host\" default=\"x1\"/>")), InvalidNumber, TEXT("id=\"D\""))
	ANIMANTIS_ROW(RemapNeedsBothRanges, WithExtraInput(TEXT("    <float id=\"R\" source=\"host\" range_in=\"0 1\"/>")), InvalidRemap, TEXT("id=\"R\""))
	ANIMANTIS_ROW(RemapNeedsTwoNumbers, WithExtraInput(TEXT("    <float id=\"R\" source=\"host\" range_in=\"0\" range_out=\"0 1\"/>")), InvalidRemap, TEXT("id=\"R\""))
	ANIMANTIS_ROW(RemapEqualEndpoints, WithExtraInput(TEXT("    <float id=\"R\" source=\"host\" range_in=\"5 5\" range_out=\"0 1\"/>")), InvalidRemap, TEXT("id=\"R\""))

	// Graph.
	ANIMANTIS_ROW(MissingOutput, StandardXml().Replace(TEXT(" output=\"Out\""), TEXT("")), MissingOutput, TEXT("<graph"))
	ANIMANTIS_ROW(OutputWithWhitespace, StandardXml().Replace(TEXT("output=\"Out\""), TEXT("output=\"Out One\"")), MultipleOutputs, TEXT("<graph"))
	ANIMANTIS_ROW(OutputWithComma, StandardXml().Replace(TEXT("output=\"Out\""), TEXT("output=\"Out,One\"")), MultipleOutputs, TEXT("<graph"))
	ANIMANTIS_ROW(SelfReferenceIsACycle, WithNodes(TEXT("    <blend2 id=\"Out\" a=\"Out\" b=\"One\" alpha=\"0.5\"/>\n    <sequence id=\"One\" asset=\"Idle\"/>")), Cycle, TEXT("id=\"Out\""))
	ANIMANTIS_ROW(ReferencedOutputIsACycle, WithNodes(TEXT("    <blend2 id=\"Out\" a=\"Top\" b=\"One\" alpha=\"0.5\"/>\n    <blend2 id=\"Top\" a=\"Out\" b=\"Two\" alpha=\"0.5\"/>\n    <sequence id=\"One\" asset=\"Idle\"/>\n    <sequence id=\"Two\" asset=\"Idle\"/>"), TEXT("output=\"Top\"")), Cycle, TEXT("id=\"Top\""))
	ANIMANTIS_ROW(SharedChildIsFanOut, WithNodes(TEXT("    <blend2 id=\"Out\" a=\"One\" b=\"One\" alpha=\"0.5\"/>\n    <sequence id=\"One\" asset=\"Idle\"/>")), FanOut, TEXT("id=\"Out\""))
	ANIMANTIS_ROW(UnreferencedNodeIsUnreachable, WithExtraNode(TEXT("    <sequence id=\"Orphan\" asset=\"Idle\"/>")), Unreachable, TEXT("Orphan"))
};
#undef ANIMANTIS_ROW
#endif
