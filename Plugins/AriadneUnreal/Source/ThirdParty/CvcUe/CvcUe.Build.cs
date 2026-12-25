// cvc_ue.dll, the C-ABI shim over libcvc (../../../../../shim), as an external module: its plain C
// header, and the DLLs `cmake --install` staged into the plugin's Binaries/ThirdParty/CvcUe.
//
// Nothing is linked: AriadneCore loads cvc_ue.dll at run time (FPlatformProcess::GetDllHandle).
// The staged files are run-time dependencies, so a packaged build carries them at the same place
// under the plugin: Win64/ (cvc_ue.dll, cvc.dll and the DLLs they load) and share/ (libcvc's
// component documents, which libcvc finds beside cvc.dll).

using System.IO;
using Microsoft.Extensions.Logging;
using UnrealBuildTool;

public class CvcUe : ModuleRules
{
	public CvcUe(ReadOnlyTargetRules Target) : base(Target)
	{
		Type = ModuleType.External;
		PublicSystemIncludePaths.Add(Path.Combine(ModuleDirectory, "include"));

		if (Target.Platform != UnrealTargetPlatform.Win64)
		{
			return;
		}

		string Staged = Path.Combine(PluginDirectory, "Binaries", "ThirdParty", "CvcUe");
		if (!File.Exists(Path.Combine(Staged, "Win64", "cvc_ue.dll")))
		{
			Logger.LogWarning(
				"CvcUe: {Dir} has no Win64/cvc_ue.dll: build and stage the shim first (shim/build.cmd)",
				Staged);
			return;
		}
		foreach (string FilePath in Directory.EnumerateFiles(Staged, "*", SearchOption.AllDirectories))
		{
			string Relative = Path.GetRelativePath(PluginDirectory, FilePath).Replace('\\', '/');
			RuntimeDependencies.Add("$(PluginDir)/" + Relative);
		}
	}
}
