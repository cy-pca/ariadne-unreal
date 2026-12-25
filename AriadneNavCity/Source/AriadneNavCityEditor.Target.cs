using UnrealBuildTool;

public class AriadneNavCityEditorTarget : TargetRules
{
	public AriadneNavCityEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.V6;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_7;
		ExtraModuleNames.Add("AriadneNavCity");
	}
}
