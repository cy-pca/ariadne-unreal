// AriadneSceneEditor: makes the plugin's material assets (Content/Materials) from code, so that they
// can be read, changed and made again: UnrealEditor-Cmd PROJECT -run=AriadneMaterials.

using UnrealBuildTool;

public class AriadneSceneEditor : ModuleRules
{
	public AriadneSceneEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PrivateDependencyModuleNames.AddRange(new string[] {
			"Core", "CoreUObject", "Engine", "MaterialEditor", "UnrealEd" });
	}
}
