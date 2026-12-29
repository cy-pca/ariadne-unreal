// ariadne.open and ariadne.shot: a document's scene in the running game world.
//
//   ariadne.open [DOCUMENT] [-- DOCUMENT ARGS...]
//   ariadne.close
//   ariadne.shot FILE.png [FRAMES] [-quit]
//
// DOCUMENT is an .ari path (relative paths are taken from the project directory) or a cvc:// URI;
// without one, ariadne.document names it. ariadne.shot saves the open document's scene after FRAMES
// (120) frames of 1/30 s, as arigl snapshot does:
//
//   UnrealEditor AriadneNavCity.uproject -game -windowed -ResX=960 -ResY=540
//     "-ExecCmds=ariadne.open Documents/nav_fleet_swarm.ari,ariadne.shot fleet.png 120 -quit"

#include "AriadneCoreModule.h"
#include "AriadneRuntime.h"
#include "AriadneSceneActor.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Paths.h"

namespace
{
bool IsRunning(const UWorld* World, const TCHAR* Command)
{
	if (World && World->IsGameWorld())
	{
		return true;
	}
	UE_LOG(LogAriadne, Error, TEXT("%s: no game is running (press Play, or start with -game)"), Command);
	return false;
}

void OpenCommand(const TArray<FString>& Args, UWorld* World)
{
	if (!IsRunning(World, TEXT("ariadne.open")))
	{
		return;
	}
	FString Document;
	TArray<FString> DocumentArgs;
	int32 I = 0;
	if (Args.IsValidIndex(0) && Args[0] != TEXT("--"))
	{
		Document = Args[I++];
	}
	if (Args.IsValidIndex(I) && Args[I] == TEXT("--"))
	{
		DocumentArgs.Append(Args.GetData() + I + 1, Args.Num() - I - 1);
	}
	if (Document.IsEmpty())
	{
		Document = FAriadneRuntime::DefaultDocument();
	}
	if (Document.IsEmpty())
	{
		UE_LOG(LogAriadne, Error,
			TEXT("ariadne.open: no document (ariadne.open DOCUMENT [-- ARGS...], or set ariadne.document)"));
		return;
	}
	if (AAriadneSceneActor* Actor = AAriadneSceneActor::Find(World, true))
	{
		Actor->Open(FAriadneRuntime::ResolveDocument(Document), DocumentArgs);
	}
}

void CloseCommand(const TArray<FString>& Args, UWorld* World)
{
	if (AAriadneSceneActor* Actor = AAriadneSceneActor::Find(World, false))
	{
		Actor->Destroy();
	}
}

void ShotCommand(const TArray<FString>& Args, UWorld* World)
{
	if (!IsRunning(World, TEXT("ariadne.shot")))
	{
		return;
	}
	AAriadneSceneActor* Actor = AAriadneSceneActor::Find(World, false);
	if (!Actor || !Args.IsValidIndex(0))
	{
		UE_LOG(LogAriadne, Error, TEXT("ariadne.shot: %s"),
			Actor ? TEXT("no file (ariadne.shot FILE.png [FRAMES] [-quit])") : TEXT("no document is open"));
		return;
	}
	FString File = Args[0];
	if (FPaths::IsRelative(File))
	{
		File = FPaths::Combine(FPaths::ScreenShotDir(), File);
	}
	int32 Frames = 120;
	bool bQuit = false;
	for (int32 I = 1; I < Args.Num(); ++I)
	{
		if (Args[I].Equals(TEXT("-quit"), ESearchCase::IgnoreCase))
		{
			bQuit = true;
		}
		else if (Args[I].IsNumeric())
		{
			Frames = FMath::Max(0, FCString::Atoi(*Args[I]));
		}
	}
	Actor->TakeShot(FPaths::ConvertRelativePathToFull(File), Frames, bQuit);
}

FAutoConsoleCommandWithWorldAndArgs GOpenCommand(TEXT("ariadne.open"),
	TEXT("ariadne.open [DOCUMENT] [-- ARGS...]: run an Ariadne .ari document and show its scene."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&OpenCommand));

FAutoConsoleCommandWithWorldAndArgs GCloseCommand(TEXT("ariadne.close"),
	TEXT("ariadne.close: end the open Ariadne document and remove its scene."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&CloseCommand));

FAutoConsoleCommandWithWorldAndArgs GShotCommand(TEXT("ariadne.shot"),
	TEXT("ariadne.shot FILE.png [FRAMES] [-quit]: save the open document's scene after FRAMES (120) ")
	TEXT("frames of 1/30 s, as arigl snapshot does."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&ShotCommand));
} // namespace
