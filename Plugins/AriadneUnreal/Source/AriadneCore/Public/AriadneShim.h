#pragma once

#include "CoreMinimal.h"
#include "cvc_ue.h"

// Every function of cvc_ue.h's C API, by its name without the cvc_ue_ prefix.
#define ARIADNE_SHIM_FUNCTIONS(X)                                                                  \
	X(api_version)                                                                                 \
	X(libcvc_version)                                                                              \
	X(create)                                                                                      \
	X(destroy)                                                                                     \
	X(last_error)                                                                                  \
	X(set_log_callback)                                                                            \
	X(add_component_path)                                                                          \
	X(enable_net)                                                                                  \
	X(set_args)                                                                                    \
	X(load)                                                                                        \
	X(fetch_data)                                                                                  \
	X(tick)                                                                                        \
	X(step)                                                                                        \
	X(set_aspect)                                                                                  \
	X(state_get)                                                                                   \
	X(state_set)                                                                                   \
	X(drain)                                                                                       \
	X(get_report)                                                                                  \
	X(report_text)

/**
 * cvc_ue.dll, loaded at run time, and its C API as function pointers: Shim.create("ui") calls
 * cvc_ue_create. Nothing is linked against it, so the plugin builds without the shim and says
 * at run time when it is missing.
 */
class ARIADNECORE_API FAriadneShim
{
public:
	/**
	 * Load cvc_ue.dll from Dir, which also holds the DLLs it needs (libcvc and its dependencies).
	 * Null on failure, with the reason in OutError.
	 */
	static TUniquePtr<FAriadneShim> Load(const FString& Dir, FString& OutError);

	/** The directory cvc_ue.dll was loaded from. */
	const FString& GetDir() const { return Dir; }

#define ARIADNE_SHIM_MEMBER(Name) decltype(&::cvc_ue_##Name) Name = nullptr;
	ARIADNE_SHIM_FUNCTIONS(ARIADNE_SHIM_MEMBER)
#undef ARIADNE_SHIM_MEMBER

private:
	FAriadneShim() = default;

	FString Dir;
	void* Handle = nullptr;
};
