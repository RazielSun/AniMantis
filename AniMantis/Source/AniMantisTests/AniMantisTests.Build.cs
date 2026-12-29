// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

using UnrealBuildTool;

public class AniMantisTests : ModuleRules
{
	public AniMantisTests(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		// Unity off on purpose: every spec's `namespace F<File>Private` + `using namespace` collides once concatenated.
		bUseUnity = false;

		// Specs include their shared helpers as "Support/<Header>.h".
		PrivateIncludePaths.Add(System.IO.Path.Combine(ModuleDirectory, "Specs"));

		PrivateDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "EngineSettings", "AnimGraphRuntime", "AIModule", "AniMantis", "AssetRegistry", "CQTest", "MotionWarping", "PoseSearch", "LevelSequence", "MovieScene", "MovieSceneTracks", "TraceLog", "NavigationSystem", "Projects" });

		// AniMantis.Net specs: CQTest's PIE network component (editor only) includes editor and Iris headers.
		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.AddRange(new string[] { "UnrealEd", "NetCore", "TargetPlatform" });
			// AniMantis.Editor.RewindTracks reads traced RewindTrace values through the editor module's parser.
			PrivateDependencyModuleNames.Add("AniMantisEditor");
			SetupIrisSupport(Target);
		}
	}
}
