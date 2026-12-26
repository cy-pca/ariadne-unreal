// AriadneCore: loads cvc_ue.dll (libcvc's Ariadne runtime behind a C ABI) and drives it.
//
// It sees only cvc_ue.h (the CvcUe module): no libcvc, Boost or Jolt header reaches this module.

using UnrealBuildTool;

public class AriadneCore : ModuleRules
{
	public AriadneCore(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CvcUe" });
		PrivateDependencyModuleNames.AddRange(new string[] { "CoreUObject", "Engine", "Projects" });
	}
}
