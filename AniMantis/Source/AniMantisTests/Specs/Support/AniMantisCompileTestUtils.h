// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Compiler/AniMantisCompiler.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"

namespace AniMantisTest
{
	/** A file of this plugin as the project-relative path graphs are named by (the plugin may sit in any project folder). */
	inline FString PluginFile(const TCHAR* Relative)
	{
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("AniMantis"));
		FString Path = FPaths::ConvertRelativePathToFull(Plugin.IsValid() ? Plugin->GetBaseDir() : FString()) / Relative;
		FPaths::MakePathRelativeTo(Path, *FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()));
		return Path;
	}

	/** Graph files are named by project-relative paths, so a plugin outside the project (an engine or an additional plugin
	 *  folder) cannot offer its own files as graphs. */
	inline bool PluginInsideProject()
	{
		// PluginFile is project-relative: resolve it against the project, not the process's base directory (which made
		// every plugin look outside the project, so the rows behind this check never ran).
		const FString Project = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
		return FPaths::IsUnderDirectory(FPaths::ConvertRelativePathToFull(Project, PluginFile(TEXT(""))), Project);
	}

	/** Ends a test that compiles a file of the plugin when the plugin is outside the project; says so in the log. */
#define ANIMANTIS_NEEDS_PLUGIN_IN_PROJECT() \
	if (!AniMantisTest::PluginInsideProject()) { AddInfo(TEXT("skipped: the plugin is outside the project, its files are no graph paths")); return; }

	inline const TCHAR* IdlePath = TEXT("/Game/Characters/Mannequins/Animations/MM_Rifle_Idle_Hipfire.MM_Rifle_Idle_Hipfire");
	inline const TCHAR* JogPath = TEXT("/Game/Characters/Mannequins/Anims/Rifle/BS_Rifle_Locomotion.BS_Rifle_Locomotion");

	/** One element per line, so a marker substring identifies the expected line. */
	struct FDocParts
	{
		FString Inputs = TEXT("    <float id=\"Speed\" source=\"pawn.ground_speed\"/>\n    <float id=\"Alpha\" source=\"host\" default=\"0.5\"/>");
		FString Resources = FString::Printf(TEXT("    <sequence id=\"Idle\" path=\"%s\"/>\n    <blendspace id=\"Jog\" path=\"%s\"/>"), IdlePath, JogPath);
		FString GraphAttributes = TEXT("output=\"Out\"");
		FString Nodes = TEXT("    <blend2 id=\"Out\" a=\"IdleP\" b=\"JogP\" alpha=\"Alpha\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <blendspace id=\"JogP\" asset=\"Jog\" x=\"Alpha\" y=\"Speed\"/>");

		FString ToString() const
		{
			return FString::Printf(TEXT("<animantis version=\"1\">\n  <inputs>\n%s\n  </inputs>\n  <resources>\n%s\n  </resources>\n  <graph %s>\n%s\n  </graph>\n</animantis>\n"),
				*Inputs, *Resources, *GraphAttributes, *Nodes);
		}
	};

	inline FString StandardXml()
	{
		return FDocParts().ToString();
	}

	/** 1-based line of the first line containing Marker; 0 when absent. */
	inline int32 LineOf(const FString& Xml, const FString& Marker)
	{
		TArray<FString> Lines;
		Xml.ParseIntoArray(Lines, TEXT("\n"), false);
		for (int32 Index = 0; Index < Lines.Num(); ++Index)
		{
			if (Lines[Index].Contains(Marker, ESearchCase::CaseSensitive))
			{
				return Index + 1;
			}
		}
		return 0;
	}

	/** Empty when compiling Xml produced exactly one diagnostic with this code at the marker's line (0: line 0) and no definition. */
	inline FString ExpectOne(const FString& Xml, EAniMantisDiagnosticCode Code, const FString& Marker,
		const FAniMantisCompileLimits& Limits = FAniMantisCompileLimits())
	{
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Definition = AniMantisCompiler::CompileString(TEXT("test.xml"), Xml, Out, Limits);
		const int32 Line = Marker.IsEmpty() ? 0 : LineOf(Xml, Marker);
		if (Marker.Len() && Line == 0)
		{
			return FString::Printf(TEXT("marker '%s' is not in the test XML"), *Marker);
		}
		if (Definition.IsValid())
		{
			return TEXT("a definition was returned");
		}
		if (Out.Items.Num() != 1)
		{
			FString All;
			for (const FAniMantisDiagnostic& Item : Out.Items)
			{
				All += Item.ToString() + TEXT("; ");
			}
			return FString::Printf(TEXT("expected exactly one diagnostic, got %d: %s"), Out.Items.Num(), *All);
		}
		const FAniMantisDiagnostic& Item = Out.Items[0];
		if (Item.Code != Code || Item.Line != Line)
		{
			return FString::Printf(TEXT("expected %s at line %d, got %s"), LexToString(Code), Line, *Item.ToString());
		}
		return FString();
	}
}
