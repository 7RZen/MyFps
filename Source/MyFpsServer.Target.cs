// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class MyFpsServerTarget : TargetRules
{
	public MyFpsServerTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Server;
		DefaultBuildSettings = BuildSettingsVersion.V7;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_8;
		ExtraModuleNames.Add("MyFps");
	}
}
