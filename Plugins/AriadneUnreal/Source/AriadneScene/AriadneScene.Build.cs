// AriadneScene: draws an Ariadne document's scene (its libcvc SceneMirror, through cvc_ue.dll) with
// Unreal components, materials and lights.
//
// Like AriadneCore it sees only cvc_ue.h: no libcvc, Boost or Jolt header reaches this module.

using UnrealBuildTool;

public class AriadneScene : ModuleRules
{
	public AriadneScene(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new string[] {
			"Core", "CoreUObject", "Engine", "AriadneCore", "CvcUe" });
		PrivateDependencyModuleNames.AddRange(new string[] {
			"GeometryCore",         // FDynamicMesh3
			"GeometryFramework",    // UDynamicMeshComponent
			"MeshConversion",       // FMeshDescriptionBuilder
			"MeshDescription",
			"StaticMeshDescription",
			"RenderCore",
			"RHI" });               // the GPU's frame time
	}
}
