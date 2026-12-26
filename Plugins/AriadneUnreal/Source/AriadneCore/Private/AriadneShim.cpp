#include "AriadneShim.h"

#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"

TUniquePtr<FAriadneShim> FAriadneShim::Load(const FString& Dir, FString& OutError)
{
	const FString DllPath = FPaths::Combine(Dir, TEXT("cvc_ue.dll"));
	if (!FPaths::FileExists(DllPath))
	{
		OutError = FString::Printf(
			TEXT("%s is missing: build and stage the shim (shim/build.cmd) before running the editor"),
			*DllPath);
		return nullptr;
	}

	// cvc_ue.dll's own dependencies (cvc.dll and the rest) are in the same directory.
	FPlatformProcess::PushDllDirectory(*Dir);
	void* Handle = FPlatformProcess::GetDllHandle(*DllPath);
	FPlatformProcess::PopDllDirectory(*Dir);
	if (!Handle)
	{
		OutError = FString::Printf(
			TEXT("could not load %s or a DLL it needs (Windows error %u)"), *DllPath,
			FPlatformMisc::GetLastError());
		return nullptr;
	}

	TUniquePtr<FAriadneShim> Shim(new FAriadneShim());
	Shim->Dir = Dir;
	Shim->Handle = Handle;
#define ARIADNE_SHIM_BIND(Name)                                                                    \
	Shim->Name = reinterpret_cast<decltype(Shim->Name)>(                                           \
		FPlatformProcess::GetDllExport(Handle, TEXT("cvc_ue_" #Name)));                            \
	if (!Shim->Name)                                                                               \
	{                                                                                              \
		OutError = FString::Printf(TEXT("%s does not export cvc_ue_" #Name), *DllPath);            \
		return nullptr;                                                                            \
	}
	ARIADNE_SHIM_FUNCTIONS(ARIADNE_SHIM_BIND)
#undef ARIADNE_SHIM_BIND

	const uint32 Version = Shim->api_version();
	if (Version != CVC_UE_API_VERSION)
	{
		OutError = FString::Printf(TEXT("%s implements C API v%u; this plugin was built for v%u"),
			*DllPath, Version, CVC_UE_API_VERSION);
		return nullptr;
	}
	// The handle is never freed: libcvc keeps threads of its own (data loads, the network), and
	// unloading it under them is unsafe. The process ends with it loaded.
	return Shim;
}
