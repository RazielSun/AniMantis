// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

using UnrealBuildTool;

public class AniMantis : ModuleRules
{
	public AniMantis(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "AnimGraphRuntime", "DeveloperSettings" });

		// Private only: Expat appears in no public header.
		PrivateDependencyModuleNames.Add("Expat");

		// control_rig node (stock FAnimNode_ControlRig) and project settings.
		PrivateDependencyModuleNames.AddRange(new string[] { "ControlRig", "RigVM", "AIModule", "PoseSearch", "BlendStack", "AnimationWarpingRuntime", "AssetRegistry", "MotionWarping", "AnimationLocomotionLibraryRuntime", "IKRig" });

		// The engine links Expat statically; without XML_STATIC Windows links against __imp_XML_*.
		PrivateDefinitions.Add("XML_STATIC=1");
	}
}
