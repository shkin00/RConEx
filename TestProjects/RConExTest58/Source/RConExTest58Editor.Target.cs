using UnrealBuildTool;

// Compile settings follow Deadside's DeadsideEditor target on 5.8.
public class RConExTest58EditorTarget : TargetRules
{
	public RConExTest58EditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.V7;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_8;
	}
}
