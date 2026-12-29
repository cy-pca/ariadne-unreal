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
#include "AriadneRuntime.h"
#include "Async/Async.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"

#include <atomic>

namespace
{
TAutoConsoleVariable<int32> CVarFrames(TEXT("ariadne.report_frames"), 120,
	TEXT("Frames ariadne.report steps a document when not told how many."));

std::atomic<bool> GReportRunning{false};

struct FReportRequest
{
	FString Document;
	int32 Frames = 120;
	FString NetAllow;
	float FetchTimeout = 600.0f;
};

// Runs on whichever thread calls it; one runtime, created and destroyed here.
void RunReport(const FReportRequest& Request)
{
	const double Start = FPlatformTime::Seconds();
	UE_LOG(LogAriadne, Log, TEXT("ariadne.report: %s, %d frames"), *Request.Document, Request.Frames);

	FString Error;
	const TUniquePtr<FAriadneRuntime> Opened =
		FAriadneRuntime::Open(Request.Document, {}, Request.NetAllow, Error);
	if (!Opened)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne.report: %s"), *Error);
		return;
	}
	const FAriadneShim& Shim = Opened->Shim();
	cvc_ue_runtime* Runtime = Opened->Get();
	if (Request.FetchTimeout > 0.0f && Shim.fetch_data(Runtime, Request.FetchTimeout) < 0)
	{
		UE_LOG(LogAriadne, Warning, TEXT("ariadne.report: %s"), *Opened->LastError());
	}
	if (Shim.step(Runtime, static_cast<uint32>(FMath::Max(0, Request.Frames))) != CVC_UE_OK)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne.report: %s"), *Opened->LastError());
		return;
	}

	const int64 Length = Shim.report_text(Runtime, nullptr, 0);
	if (Length < 0)
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne.report: %s"), *Opened->LastError());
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
	FReportRequest Request;
	Request.Frames = CVarFrames.GetValueOnGameThread();
	Request.NetAllow = FAriadneRuntime::NetAllow();
	Request.FetchTimeout = FAriadneRuntime::FetchTimeout();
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
		Request.Document = FAriadneRuntime::DefaultDocument();
	}
	if (Request.Document.IsEmpty())
	{
		UE_LOG(LogAriadne, Error,
			TEXT("ariadne.report: no document (ariadne.report DOCUMENT [FRAMES] [-wait], or set ariadne.document)"));
		return;
	}
	Request.Document = FAriadneRuntime::ResolveDocument(Request.Document);

	if (GReportRunning.exchange(true))
	{
		UE_LOG(LogAriadne, Warning, TEXT("ariadne.report: one is already running"));
		return;
	}
	if (bWait)
	{
		RunReport(Request);
		GReportRunning = false;
		return;
	}
	Async(EAsyncExecution::Thread, [Request]() {
		RunReport(Request);
		GReportRunning = false;
	});
}

FAutoConsoleCommand GReportCommand(TEXT("ariadne.report"),
	TEXT("ariadne.report [DOCUMENT] [FRAMES] [-wait]: load an Ariadne .ari document through ")
	TEXT("cvc_ue.dll, step it headless and log what its scene holds."),
	FConsoleCommandWithArgsDelegate::CreateStatic(&ReportCommand));
} // namespace
