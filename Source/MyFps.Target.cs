// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class MyFpsTarget : TargetRules
{
	public MyFpsTarget(TargetInfo target) : base(target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.V7;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_8;
		ExtraModuleNames.Add("MyFps");
	}
}