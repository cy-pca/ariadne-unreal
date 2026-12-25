// ariadne.report: load an Ariadne document through cvc_ue.dll, step it headless, and log what its
// scene holds (the B0 smoke test; shim/tests/cvc_ue_report.c prints the same report).
//
//   ariadne.report [DOCUMENT] [FRAMES] [-wait]
//
// DOCUMENT is an .ari path (relative paths are taken from the project directory) or a cvc:// URI;
// without one, ariadne.document names it. It runs on a thread of its own, so the editor keeps
// going while a first run downloads the document's data; -wait runs it on the game thread instead
// (for -ExecCmds, where the next command would not wait):
//
//   UnrealEditor-Cmd AriadneNavCity.uproject -nullrhi -unattended
//     "-ExecCmds=ariadne.report Documents/nav_fleet_swarm.ari -wait,QUIT_EDITOR"

#include "AriadneCoreModule.h"
#include "AriadneShim.h"
#include "Async/Async.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"

#include <atomic>

namespace
{
TAutoConsoleVariable<FString> CVarDocument(TEXT("ariadne.document"), TEXT(""),
	TEXT("The .ari document ariadne.report runs when given none."));

TAutoConsoleVariable<FString> CVarNetAllow(TEXT("ariadne.net_allow"), TEXT(""),
	TEXT("Origins Ariadne documents may reach, comma separated (e.g. https://cvcpkg.org, where ")
	TEXT("their cvcpkg:// data comes from). Empty: the network stays off."));

TAutoConsoleVariable<int32> CVarFrames(TEXT("ariadne.report_frames"), 120,
	TEXT("Frames ariadne.report steps a document when not told how many."));

TAutoConsoleVariable<float> CVarFetchTimeout(TEXT("ariadne.fetch_timeout"), 600.0f,
	TEXT("Seconds ariadne.report waits for a document's data: entries (0: do not fetch them)."));

std::atomic<bool> GReportRunning{false};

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

struct FReportRequest
{
	FString Document;
	int32 Frames = 120;
	FString NetAllow;
	float FetchTimeout = 600.0f;
};

// Runs on whichever thread calls it; one runtime, created and destroyed here.
void RunReport(const FAriadneShim& Shim, const FReportRequest& Request)
{
	const double Start = FPlatformTime::Seconds();
	UE_LOG(LogAriadne, Log, TEXT("ariadne.report: %s, %d frames"), *Request.Document, Request.Frames);

	cvc_ue_runtime* Runtime = Shim.create("ui");
	if (!Runtime)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne.report: %s"), UTF8_TO_TCHAR(Shim.last_error(nullptr)));
		return;
	}
	ON_SCOPE_EXIT
	{
		Shim.destroy(Runtime);
	};
	Shim.set_log_callback(Runtime, &LogFromShim, nullptr);

	if (!Request.NetAllow.IsEmpty() &&
		Shim.enable_net(Runtime, TCHAR_TO_UTF8(*Request.NetAllow)) != CVC_UE_OK)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne.report: %s"), UTF8_TO_TCHAR(Shim.last_error(Runtime)));
		return;
	}
	if (Shim.load(Runtime, TCHAR_TO_UTF8(*Request.Document)) != CVC_UE_OK)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne.report: %s"), UTF8_TO_TCHAR(Shim.last_error(Runtime)));
		return;
	}
	if (Request.FetchTimeout > 0.0f && Shim.fetch_data(Runtime, Request.FetchTimeout) < 0)
	{
		UE_LOG(LogAriadne, Warning, TEXT("ariadne.report: %s"), UTF8_TO_TCHAR(Shim.last_error(Runtime)));
	}
	if (Shim.step(Runtime, static_cast<uint32>(FMath::Max(0, Request.Frames))) != CVC_UE_OK)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne.report: %s"), UTF8_TO_TCHAR(Shim.last_error(Runtime)));
		return;
	}

	const int64 Length = Shim.report_text(Runtime, nullptr, 0);
	if (Length < 0)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne.report: %s"), UTF8_TO_TCHAR(Shim.last_error(Runtime)));
		return;
	}
	TArray<ANSICHAR> Buffer;
	Buffer.SetNumZeroed(static_cast<int32>(Length) + 1);
	Shim.report_text(Runtime, Buffer.GetData(), Buffer.Num());
	TArray<FString> Lines;
	FString(UTF8_TO_TCHAR(Buffer.GetData())).ParseIntoArrayLines(Lines, true);
	for (const FString& Line : Lines)
	{
		UE_LOG(LogAriadne, Display, TEXT("ariadne.report | %s"), *Line);
	}
	UE_LOG(LogAriadne, Display, TEXT("ariadne.report: done in %.1f s"), FPlatformTime::Seconds() - Start);
}

void ReportCommand(const TArray<FString>& Args)
{
	const FAriadneShim* Shim = FAriadneCoreModule::Get().GetShim();
	if (!Shim)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne.report: cvc_ue.dll is not loaded: %s"),
			*FAriadneCoreModule::Get().GetShimError());
		return;
	}

	FReportRequest Request;
	Request.Frames = CVarFrames.GetValueOnGameThread();
	Request.NetAllow = CVarNetAllow.GetValueOnGameThread();
	Request.FetchTimeout = CVarFetchTimeout.GetValueOnGameThread();
	bool bWait = false;
	for (const FString& Arg : Args)
	{
		if (Arg.Equals(TEXT("-wait"), ESearchCase::IgnoreCase))
		{
			bWait = true;
		}
		else if (Request.Document.IsEmpty() && !Arg.IsNumeric())
		{
			Request.Document = Arg;
		}
		else if (Arg.IsNumeric())
		{
			Request.Frames = FCString::Atoi(*Arg);
		}
	}
	if (Request.Document.IsEmpty())
	{
		Request.Document = CVarDocument.GetValueOnGameThread();
	}
	if (Request.Document.IsEmpty())
	{
		UE_LOG(LogAriadne, Error,
			TEXT("ariadne.report: no document (ariadne.report DOCUMENT [FRAMES] [-wait], or set ariadne.document)"));
		return;
	}
	if (!Request.Document.StartsWith(TEXT("cvc://")) && FPaths::IsRelative(Request.Document))
	{
		// ProjectDir() is relative to the engine's binaries: make the whole path absolute.
		Request.Document =
			FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), Request.Document));
	}

	if (GReportRunning.exchange(true))
	{
		UE_LOG(LogAriadne, Warning, TEXT("ariadne.report: one is already running"));
		return;
	}
	if (bWait)
	{
		RunReport(*Shim, Request);
		GReportRunning = false;
		return;
	}
	Async(EAsyncExecution::Thread, [Shim, Request]() {
		RunReport(*Shim, Request);
		GReportRunning = false;
	});
}

FAutoConsoleCommand GReportCommand(TEXT("ariadne.report"),
	TEXT("ariadne.report [DOCUMENT] [FRAMES] [-wait]: load an Ariadne .ari document through ")
	TEXT("cvc_ue.dll, step it headless and log what its scene holds."),
	FConsoleCommandWithArgsDelegate::CreateStatic(&ReportCommand));
} // namespace
