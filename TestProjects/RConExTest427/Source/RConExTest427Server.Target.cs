using UnrealBuildTool;

// Compile settings follow Deadside's DeadsideServer target on 4.27.
[SupportedPlatforms(UnrealPlatformClass.Server)]
public class RConExTest427ServerTarget : TargetRules
{
	public RConExTest427ServerTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Server;
		DefaultBuildSettings = BuildSettingsVersion.V2;
	}
}
