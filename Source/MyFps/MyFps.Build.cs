// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class MyFps : ModuleRules
{
	public MyFps(ReadOnlyTargetRules target) : base(target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange([
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"EnhancedInput",
			"AIModule",
			"StateTreeModule",
			"GameplayStateTreeModule",
			"UMG",
			"Slate"
		]);

		PrivateDependencyModuleNames.AddRange(["AnimationCore", "SlateCore"]);

		PublicIncludePaths.AddRange([
			"MyFps",
			"MyFps/Variant_Horror",
			"MyFps/Variant_Horror/UI",
			"MyFps/Variant_Shooter",
			"MyFps/Variant_Shooter/AI",
			"MyFps/Variant_Shooter/UI",
			"MyFps/Variant_Shooter/Weapons"
		]);

		// Uncomment if you are using Slate UI
		// PrivateDependencyModuleNames.AddRange(new string[] { "Slate", "SlateCore" });

		// Uncomment if you are using online features
		// PrivateDependencyModuleNames.Add("OnlineSubsystem");

		// To include OnlineSubsystemSteam, add it to the plugins section in your uproject file with the Enabled attribute set to true
	}
}