// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS

#include "CQTest.h"
#include "Compiler/AniMantisCompiler.h"
#include "Compiler/AniMantisNodeKinds.h"
#include "HAL/FileManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

/**
 * The VS Code schema (Tools/vscode-animantis/animantis.schema.json: node types and argument keys for hover and
 * completion) is generated, never hand-written: compiling every graph this repository has under an
 * FAniMantisAttributeRecorder gives the attribute names the compiler itself accepts per element. This spec rebuilds the
 * file and compares; on a difference it writes the fresh one to Saved/AniMantisNodeLang/ and says how to take it.
 */
namespace AniMantisNodeLangSchemaSpecPrivate
{
	const TCHAR* SchemaRelative = TEXT("Tools/vscode-animantis/animantis.schema.json");

	void AddGraphs(const FString& Root, TArray<FString>& Files)
	{
		for (const TCHAR* Pattern : {TEXT("*.xml"), TEXT("*.anim.ng")})
		{
			TArray<FString> Found;
			IFileManager::Get().FindFilesRecursive(Found, *Root, Pattern, true, false);
			Files.Append(Found);
		}
	}

	FString Quote(const FString& Text) { return TEXT("\"") + Text.ReplaceCharWithEscapedChar() + TEXT("\""); }

	FString ArgList(const TSet<FString>& Names, std::initializer_list<const TCHAR*> Skip)
	{
		TArray<FString> Sorted;
		for (const FString& Name : Names)
		{
			bool bSkip = false;
			for (const TCHAR* S : Skip) bSkip |= Name == S;
			if (!bSkip) Sorted.Add(Quote(Name));
		}
		Sorted.Sort();
		return TEXT("[") + FString::Join(Sorted, TEXT(", ")) + TEXT("]");
	}

	FString Doc(const FString& Element)
	{
		const int32 Version = AniMantisNodeKinds::IsSourceElement(Element, 1) ? 1 : 2;
		const FAniMantisNodeKindInfo* Row = AniMantisNodeKinds::FindElement(Element);
		if (!Row) return FString::Printf(TEXT("AniMantis element (format %d)"), Version);
		FString Text = FString::Printf(TEXT("AniMantis node (format %d)"), Row->FormatVersion);
		if (Row->StockStruct)
		{
			FString Stock = Row->StockStruct;
			Stock.Split(TEXT("."), nullptr, &Stock, ESearchCase::CaseSensitive, ESearchDir::FromEnd);
			Text += TEXT(", runs the stock F") + Stock;
		}
		return Text;
	}
}

using namespace AniMantisNodeLangSchemaSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisNodeLangSchemaSpec, "AniMantisNodeLang.Schema",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TEST_METHOD(GeneratedSchemaIsCurrent)
	{
		const TSharedPtr<IPlugin> Bridge = IPluginManager::Get().FindPlugin(TEXT("AniMantisNodeLang"));
		const TSharedPtr<IPlugin> Core = IPluginManager::Get().FindPlugin(TEXT("AniMantis"));
		ASSERT_THAT(IsTrue(Bridge.IsValid() && Core.IsValid()));

		TArray<FString> Files;
		AddGraphs(Bridge->GetBaseDir() / TEXT("Tests"), Files);
		AddGraphs(Core->GetBaseDir() / TEXT("Fixtures"), Files);
		AddGraphs(Core->GetBaseDir() / TEXT("docs/examples"), Files);
		Files.Sort();

		FAniMantisAttributeRecorder Recorder;
		for (const FString& File : Files)
		{
			FString Text;
			if (!FFileHelper::LoadFileToString(Text, *File)) continue;
			FAniMantisDiagnosticList Ignored;
			AniMantisCompiler::CompileString(FPaths::GetCleanFilename(File).EndsWith(TEXT(".anim.ng")) ? TEXT("Content/AniMantis/schema.anim.ng") : TEXT("Content/AniMantis/schema.xml"), Text, Ignored);
		}

		TArray<FString> Elements = AniMantisNodeKinds::SourceElements();
		Elements.Sort();
		TArray<FString> Unseen, Types;
		for (const FString& Element : Elements)
		{
			const TSet<FString>* Names = Recorder.Accepted.Find(Element);
			if (!Names) { Unseen.Add(Element); continue; }
			if (Element == TEXT("transition")) continue;
			// `id` is the statement's name in NodeLang (`Idle = sequence(...)`), not an argument.
			Types.Add(FString::Printf(TEXT("    %s: { \"doc\": %s, \"args\": %s }"), *Quote(Element), *Quote(Doc(Element)), *ArgList(*Names, {TEXT("id")})));
		}
		if (Unseen.Num() > 0)
		{
			AddError(FString::Printf(TEXT("no graph in Tests/, Fixtures/, or docs/examples/ uses: %s (add one, the schema needs the compiler to check it once)"), *FString::Join(Unseen, TEXT(", "))));
			return;
		}
		const TSet<FString>* Edge = Recorder.Accepted.Find(TEXT("transition"));
		const FString Generated = FString::Printf(TEXT("{\n  \"schema\": \"nodelang.schema/1\",\n  \"dialect\": \"animantis\",\n  \"generated\": \"by the AniMantisNodeLang.Schema spec from the AniMantis compiler; do not edit\",\n  \"types\": {\n%s\n  },\n  \"edge\": { \"doc\": \"AniMantis transition\", \"args\": %s }\n}\n"),
			*FString::Join(Types, TEXT(",\n")), *ArgList(*Edge, {TEXT("from"), TEXT("to")}));

		const FString Path = Bridge->GetBaseDir() / SchemaRelative;
		FString Current;
		FFileHelper::LoadFileToString(Current, *Path);
		if (Current.Replace(TEXT("\r\n"), TEXT("\n")) != Generated)
		{
			const FString Fresh = FPaths::ProjectSavedDir() / TEXT("AniMantisNodeLang/animantis.schema.json");
			FFileHelper::SaveStringToFile(Generated, *Fresh, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
			AddError(FString::Printf(TEXT("%s is out of date; take the generated one: cp %s %s"), SchemaRelative,
				*FPaths::ConvertRelativePathToFull(Fresh), *FPaths::ConvertRelativePathToFull(Path)));
		}
	}
};
#endif
