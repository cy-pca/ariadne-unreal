#include "NavCityGameMode.h"

#include "AriadneRuntime.h"
#include "AriadneSceneActor.h"

ANavCityGameMode::ANavCityGameMode()
{
	DefaultPawnClass = nullptr; // the document's camera is the view
}

void ANavCityGameMode::BeginPlay()
{
	Super::BeginPlay();
	const FString Document = FAriadneRuntime::DefaultDocument();
	if (Document.IsEmpty())
	{
		return; // ariadne.open opens one
	}
	if (AAriadneSceneActor* Scene = AAriadneSceneActor::Find(GetWorld(), true))
	{
		Scene->Open(FAriadneRuntime::ResolveDocument(Document), {});
	}
}
