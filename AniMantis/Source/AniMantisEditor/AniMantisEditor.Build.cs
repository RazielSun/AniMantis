// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

using UnrealBuildTool;

/** Editor-only: Rewind Debugger tracks for AniMantis graphs, read from the component's traced RewindTrace; AnimBlueprint export for porting. */
public class AniMantisEditor : ModuleRules
{
	public AniMantisEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject" });
		PrivateDependencyModuleNames.AddRange(new string[] {
			"Engine", "Slate", "SlateCore", "AniMantis",
			// IRewindDebugger, IRewindDebuggerTrackCreator, SEventTimelineView.
			"RewindDebuggerInterface",
			// IGameplayProvider (the object properties timeline) and SCurveTimelineView.
			"GameplayInsights", "TraceServices", "TraceAnalysis",
			// AniMantis.ExportAnimBlueprint: FEdGraphUtilities::ExportNodesToText, the asset registry.
			"UnrealEd", "AssetRegistry",
			// UAnimStateTransitionNode: transition graphs named by their states.
			"AnimGraph",
		});
	}
}
