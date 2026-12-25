#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleInterface.h"

class FAriadneShim;

ARIADNECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogAriadne, Log, All);

/**
 * The AriadneCore module: loads cvc_ue.dll from the plugin's Binaries/ThirdParty/CvcUe/Win64 when
 * it starts, and offers it to the rest of the plugin.
 */
class ARIADNECORE_API FAriadneCoreModule : public IModuleInterface
{
public:
	static FAriadneCoreModule& Get();

	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

	/** The loaded shim, or null when cvc_ue.dll could not be loaded (GetShimError says why). */
	const FAriadneShim* GetShim() const { return Shim.Get(); }
	const FString& GetShimError() const { return ShimError; }

private:
	TUniquePtr<FAriadneShim> Shim;
	FString ShimError;
};
