#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"

#include "NavCityGameMode.generated.h"

/** The sample's game: an empty map, and in it the document ariadne.document names. */
UCLASS()
class ANavCityGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	ANavCityGameMode();
	virtual void BeginPlay() override;
};
