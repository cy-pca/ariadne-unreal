#include "AriadneCoreModule.h"

#include "AriadneShim.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"

DEFINE_LOG_CATEGORY(LogAriadne);

FAriadneCoreModule& FAriadneCoreModule::Get()
{
	return FModuleManager::LoadModuleChecked<FAriadneCoreModule>(TEXT("AriadneCore"));
}

void FAriadneCoreModule::StartupModule()
{
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("AriadneUnreal"));
	if (!Plugin.IsValid())
	{
		ShimError = TEXT("the AriadneUnreal plugin is not known to the plugin manager");
		UE_LOG(LogAriadne, Error, TEXT("%s"), *ShimError);
		return;
	}
	const FString Dir = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(Plugin->GetBaseDir(), TEXT("Binaries/ThirdParty/CvcUe/Win64")));
	Shim = FAriadneShim::Load(Dir, ShimError);
	if (!Shim)
	{
		UE_LOG(LogAriadne, Error, TEXT("cvc_ue: %s"), *ShimError);
		return;
	}
	UE_LOG(LogAriadne, Log, TEXT("cvc_ue: C API v%u, libcvc %s, from %s"), Shim->api_version(),
		UTF8_TO_TCHAR(Shim->libcvc_version()), *Dir);
}

void FAriadneCoreModule::ShutdownModule()
{
	Shim.Reset();
}

IMPLEMENT_MODULE(FAriadneCoreModule, AriadneCore)
