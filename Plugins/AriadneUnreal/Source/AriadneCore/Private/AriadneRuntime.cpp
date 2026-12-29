#include "AriadneRuntime.h"

#include "AriadneCoreModule.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Paths.h"

#include <string>
#include <vector>

namespace
{
TAutoConsoleVariable<FString> CVarDocument(TEXT("ariadne.document"), TEXT(""),
	TEXT("The .ari document the sample opens as it starts, and ariadne.report runs when given none."));

TAutoConsoleVariable<FString> CVarNetAllow(TEXT("ariadne.net_allow"), TEXT(""),
	TEXT("Origins Ariadne documents may reach, comma separated (e.g. https://cvcpkg.org, where ")
	TEXT("their cvcpkg:// data comes from). Empty: the network stays off."));

TAutoConsoleVariable<float> CVarFetchTimeout(TEXT("ariadne.fetch_timeout"), 600.0f,
	TEXT("Seconds ariadne.report and ariadne.shot wait for a document's data: entries (0: do not ")
	TEXT("fetch them)."));

void LogFromShim(void* User, int32 Level, const char* Message)
{
	(void)User;
	const FString Text = UTF8_TO_TCHAR(Message);
	switch (Level)
	{
	case CVC_UE_LOG_ERROR:
		UE_LOG(LogAriadne, Error, TEXT("%s"), *Text);
		break;
	case CVC_UE_LOG_WARNING:
		UE_LOG(LogAriadne, Warning, TEXT("%s"), *Text);
		break;
	default:
		UE_LOG(LogAriadne, Log, TEXT("%s"), *Text);
		break;
	}
}
} // namespace

TUniquePtr<FAriadneRuntime> FAriadneRuntime::Open(const FString& Document, const TArray<FString>& Args,
	const FString& NetAllow, FString& OutError)
{
	const FAriadneShim* Shim = FAriadneCoreModule::Get().GetShim();
	if (!Shim)
	{
		OutError = FString::Printf(TEXT("cvc_ue.dll is not loaded: %s"),
			*FAriadneCoreModule::Get().GetShimError());
		return nullptr;
	}
	TUniquePtr<FAriadneRuntime> Runtime(new FAriadneRuntime());
	Runtime->ShimPtr = Shim;
	Runtime->Document = Document;
	Runtime->Handle = Shim->create("ui");
	if (!Runtime->Handle)
	{
		OutError = UTF8_TO_TCHAR(Shim->last_error(nullptr));
		return nullptr;
	}
	Shim->set_log_callback(Runtime->Handle, &LogFromShim, nullptr);

	std::vector<std::string> Utf8;
	for (const FString& Arg : Args)
	{
		Utf8.emplace_back(TCHAR_TO_UTF8(*Arg));
	}
	TArray<const char*> Argv;
	for (const std::string& Arg : Utf8)
	{
		Argv.Add(Arg.c_str());
	}
	if ((!NetAllow.IsEmpty() && Shim->enable_net(Runtime->Handle, TCHAR_TO_UTF8(*NetAllow)) != CVC_UE_OK) ||
		(Argv.Num() > 0 && Shim->set_args(Runtime->Handle, Argv.Num(), Argv.GetData()) != CVC_UE_OK) ||
		Shim->load(Runtime->Handle, TCHAR_TO_UTF8(*Document)) != CVC_UE_OK)
	{
		OutError = Runtime->LastError();
		return nullptr;
	}
	return Runtime;
}

FAriadneRuntime::~FAriadneRuntime()
{
	if (Handle)
	{
		ShimPtr->destroy(Handle);
	}
}

FString FAriadneRuntime::LastError() const
{
	return UTF8_TO_TCHAR(ShimPtr->last_error(Handle));
}

FString FAriadneRuntime::ResolveDocument(const FString& Name)
{
	if (Name.IsEmpty() || Name.StartsWith(TEXT("cvc://")) || !FPaths::IsRelative(Name))
	{
		return Name;
	}
	// ProjectDir() is relative to the engine's binaries: make the whole path absolute.
	return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), Name));
}

FString FAriadneRuntime::DefaultDocument() { return CVarDocument.GetValueOnGameThread(); }
FString FAriadneRuntime::NetAllow() { return CVarNetAllow.GetValueOnGameThread(); }
float FAriadneRuntime::FetchTimeout() { return CVarFetchTimeout.GetValueOnGameThread(); }
