// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.
// Adapted from AdamskAI ADSKXmlReader (MIT)

#include "Xml/AniMantisXmlReader.h"

#include "Containers/StringConv.h"
#include "Misc/ScopeExit.h"

THIRD_PARTY_INCLUDES_START
#include "expat.h"
THIRD_PARTY_INCLUDES_END

namespace AniMantisXmlReaderPrivate
{
	struct FReadState
	{
		XML_Parser Parser = nullptr;
		const FString* SourcePath = nullptr;
		const FAniMantisReadLimits* Limits = nullptr;
		FAniMantisXmlDocument* Document = nullptr;
		FAniMantisDiagnosticList* Diagnostics = nullptr;
		/** Open elements; its depth never exceeds the depth limit. */
		TArray<int32> Open;
		/** True once a callback has recorded its own diagnostic and stopped the parser. */
		bool bAborted = false;
	};

	void AddDiagnostic(const FReadState& State, EAniMantisDiagnosticCode Code, int32 Line, const FString& Message)
	{
		FAniMantisDiagnostic Diagnostic;
		Diagnostic.SourcePath = *State.SourcePath;
		Diagnostic.Line = Line;
		Diagnostic.Severity = EAniMantisSeverity::Error;
		Diagnostic.Code = Code;
		Diagnostic.Message = Message;
		State.Diagnostics->Add(MoveTemp(Diagnostic));
	}

	/** Records an authored diagnostic and stops the parser without Expat's generic abort error. */
	void Abort(FReadState& State, EAniMantisDiagnosticCode Code, const FString& Message)
	{
		AddDiagnostic(State, Code, XML_GetCurrentLineNumber(State.Parser), Message);
		State.bAborted = true;
		XML_StopParser(State.Parser, XML_FALSE);
	}

	FReadState& StateOf(void* UserData)
	{
		return *static_cast<FReadState*>(UserData);
	}

	void XMLCALL OnXmlDecl(void*, const XML_Char*, const XML_Char*, int)
	{
	}

	void XMLCALL OnComment(void*, const XML_Char*)
	{
	}

	void XMLCALL OnStart(void* UserData, const XML_Char* Name, const XML_Char** Attributes)
	{
		FReadState& State = StateOf(UserData);
		if (State.bAborted)
		{
			return;
		}
		TArray<FAniMantisXmlElement>& Elements = State.Document->Elements;
		if (Elements.Num() >= State.Limits->MaxElements)
		{
			Abort(State, EAniMantisDiagnosticCode::LimitElements, TEXT("too many XML elements"));
			return;
		}
		if (State.Open.Num() >= State.Limits->MaxDepth)
		{
			Abort(State, EAniMantisDiagnosticCode::LimitDepth, TEXT("XML nesting is too deep"));
			return;
		}
		int32 AttributeCount = 0;
		while (Attributes[AttributeCount * 2])
		{
			++AttributeCount;
		}
		if (AttributeCount > State.Limits->MaxAttributes)
		{
			Abort(State, EAniMantisDiagnosticCode::LimitAttributes, TEXT("too many attributes on one element"));
			return;
		}
		const int32 Index = Elements.AddDefaulted();
		FAniMantisXmlElement& Element = Elements[Index];
		Element.Name = FString(FUTF8ToTCHAR(Name).Get());
		Element.Line = XML_GetCurrentLineNumber(State.Parser);
		Element.Parent = State.Open.IsEmpty() ? INDEX_NONE : State.Open.Last();
		for (int32 At = 0; Attributes[At]; At += 2)
		{
			Element.Attributes.Add({FString(FUTF8ToTCHAR(Attributes[At]).Get()), FString(FUTF8ToTCHAR(Attributes[At + 1]).Get())});
		}
		if (Element.Parent != INDEX_NONE)
		{
			Elements[Element.Parent].Children.Add(Index);
		}
		State.Open.Add(Index);
	}

	void XMLCALL OnEnd(void* UserData, const XML_Char*)
	{
		FReadState& State = StateOf(UserData);
		if (!State.bAborted && !State.Open.IsEmpty())
		{
			State.Open.Pop();
		}
	}

	void XMLCALL OnText(void* UserData, const XML_Char* Text, int Length)
	{
		FReadState& State = StateOf(UserData);
		for (int32 Index = 0; Index < Length && !State.bAborted; ++Index)
		{
			const char C = Text[Index];
			if (C != ' ' && C != '\t' && C != '\r' && C != '\n')
			{
				Abort(State, EAniMantisDiagnosticCode::XmlText, TEXT("text content is not supported"));
			}
		}
	}

	void XMLCALL OnProcessingInstruction(void* UserData, const XML_Char*, const XML_Char*)
	{
		FReadState& State = StateOf(UserData);
		if (!State.bAborted)
		{
			Abort(State, EAniMantisDiagnosticCode::XmlForbiddenConstruct, TEXT("processing instructions are not supported"));
		}
	}

	void XMLCALL OnStartCdata(void* UserData)
	{
		FReadState& State = StateOf(UserData);
		if (!State.bAborted)
		{
			Abort(State, EAniMantisDiagnosticCode::XmlForbiddenConstruct, TEXT("CDATA is not supported"));
		}
	}

	void XMLCALL OnStartDoctype(void* UserData, const XML_Char*, const XML_Char*, const XML_Char*, int)
	{
		FReadState& State = StateOf(UserData);
		if (!State.bAborted)
		{
			Abort(State, EAniMantisDiagnosticCode::XmlForbiddenConstruct, TEXT("DOCTYPE is not supported"));
		}
	}

	void InstallHandlers(FReadState& State)
	{
		XML_SetUserData(State.Parser, &State);
		XML_SetXmlDeclHandler(State.Parser, OnXmlDecl);
		XML_SetElementHandler(State.Parser, OnStart, OnEnd);
		XML_SetCharacterDataHandler(State.Parser, OnText);
		XML_SetCommentHandler(State.Parser, OnComment);
		XML_SetProcessingInstructionHandler(State.Parser, OnProcessingInstruction);
		XML_SetStartCdataSectionHandler(State.Parser, OnStartCdata);
		XML_SetStartDoctypeDeclHandler(State.Parser, OnStartDoctype);
	}

	void AddParseError(const FReadState& State, TConstArrayView<uint8> Bytes)
	{
		const XML_Error Error = XML_GetErrorCode(State.Parser);
		EAniMantisDiagnosticCode Code = EAniMantisDiagnosticCode::XmlMalformed;
		if (Error == XML_ERROR_DUPLICATE_ATTRIBUTE)
		{
			Code = EAniMantisDiagnosticCode::XmlDuplicateAttribute;
		}
		else if (Error == XML_ERROR_PARTIAL_CHAR)
		{
			Code = EAniMantisDiagnosticCode::XmlInvalidUtf8;
		}
		else if (Error == XML_ERROR_INVALID_TOKEN)
		{
			// Expat reports bad bytes as an invalid token; a high byte at the error position is a UTF-8 fault.
			const XML_Index At = XML_GetCurrentByteIndex(State.Parser);
			if (At >= 0 && At < Bytes.Num() && Bytes[static_cast<int32>(At)] >= 0x80)
			{
				Code = EAniMantisDiagnosticCode::XmlInvalidUtf8;
			}
		}
		const FString Message = FString::Printf(TEXT("%s (column %d)"), *FString(FUTF8ToTCHAR(XML_ErrorString(Error)).Get()),
			static_cast<int32>(XML_GetCurrentColumnNumber(State.Parser)) + 1);
		AddDiagnostic(State, Code, XML_GetCurrentLineNumber(State.Parser), Message);
	}
}

using namespace AniMantisXmlReaderPrivate;

const FString* FAniMantisXmlElement::FindAttribute(FStringView AttributeName) const
{
	for (const FAniMantisXmlAttribute& Attribute : Attributes)
	{
		if (AttributeName.Equals(Attribute.Name, ESearchCase::CaseSensitive))
		{
			return &Attribute.Value;
		}
	}
	return nullptr;
}

bool AniMantisXml::Read(const FString& SourcePath, TConstArrayView<uint8> Bytes, const FAniMantisReadLimits& Limits,
	FAniMantisXmlDocument& OutDocument, FAniMantisDiagnosticList& OutDiagnostics)
{
	FReadState State;
	State.SourcePath = &SourcePath;
	State.Limits = &Limits;
	State.Document = &OutDocument;
	State.Diagnostics = &OutDiagnostics;
	if (Bytes.Num() > Limits.MaxBytes)
	{
		AddDiagnostic(State, EAniMantisDiagnosticCode::LimitBytes, 0,
			FString::Printf(TEXT("source exceeds %d bytes"), Limits.MaxBytes));
		return false;
	}
	FSHA1::HashBuffer(Bytes.GetData(), Bytes.Num(), OutDocument.SourceHash.Hash);

	State.Parser = XML_ParserCreate("UTF-8");
	if (!State.Parser)
	{
		AddDiagnostic(State, EAniMantisDiagnosticCode::XmlMalformed, 0, TEXT("XML parser could not be created"));
		return false;
	}
	ON_SCOPE_EXIT
	{
		XML_ParserFree(State.Parser);
	};
	InstallHandlers(State);

	const int32 DiagnosticsBefore = OutDiagnostics.Items.Num();
	if (XML_Parse(State.Parser, reinterpret_cast<const char*>(Bytes.GetData()), Bytes.Num(), XML_TRUE) == XML_STATUS_ERROR
		&& !State.bAborted)
	{
		AddParseError(State, Bytes);
	}
	return OutDiagnostics.Items.Num() == DiagnosticsBefore;
}
