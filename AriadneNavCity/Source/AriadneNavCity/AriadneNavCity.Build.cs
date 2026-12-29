using UnrealBuildTool;

public class AriadneNavCity : ModuleRules
{
	public AriadneNavCity(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine" });
		PrivateDependencyModuleNames.AddRange(new string[] { "AriadneCore", "AriadneScene" });
	}
}
