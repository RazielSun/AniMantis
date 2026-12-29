// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

using UnrealBuildTool;

public class AniMantisNodeLang : ModuleRules
{
	public AniMantisNodeLang(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new string[] { "Core", "AniMantis" });
		// NodeLang stays private: no NodeLang type appears in this module's public header.
		PrivateDependencyModuleNames.AddRange(new string[] { "CoreUObject", "UnrealNodeLang", "UnrealNodeLangCompiler" });
	}
}
