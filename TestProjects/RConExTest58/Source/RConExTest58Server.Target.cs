using UnrealBuildTool;

// Compile settings follow Deadside's DeadsideServer target on 5.8.
[SupportedPlatforms(UnrealPlatformClass.Server)]
public class RConExTest58ServerTarget : TargetRules
{
	public RConExTest58ServerTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Server;
		DefaultBuildSettings = BuildSettingsVersion.V7;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_8;
	}
}
