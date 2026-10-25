using UnrealBuildTool;

// Compile settings follow Deadside's DeadsideEditor target on 4.27.
public class RConExTest427EditorTarget : TargetRules
{
	public RConExTest427EditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.V2;
	}
}
