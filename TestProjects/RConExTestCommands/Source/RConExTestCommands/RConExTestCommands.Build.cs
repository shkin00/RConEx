using UnrealBuildTool;

public class RConExTestCommands : ModuleRules
{
	public RConExTestCommands(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PrivateDependencyModuleNames.AddRange(new string[] { "Core" });
	}
}
