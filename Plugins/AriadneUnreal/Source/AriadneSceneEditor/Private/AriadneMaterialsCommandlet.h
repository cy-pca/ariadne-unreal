#pragma once

#include "Commandlets/Commandlet.h"

#include "AriadneMaterialsCommandlet.generated.h"

/**
 * -run=AriadneMaterials: makes (or makes again) /AriadneUnreal/Materials, the materials an Ariadne
 * scene is drawn with. One master, M_Ariadne, with a parameter for each thing a document's
 * material: says, and an instance of it for what cannot change at run time: MI_AriadneTranslucent
 * and MI_AriadneUnlit. And M_AriadneBackground, what a document has behind its scene.
 */
UCLASS()
class UAriadneMaterialsCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	virtual int32 Main(const FString& Params) override;
};
