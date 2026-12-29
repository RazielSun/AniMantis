// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Animation/AnimInstance.h"
#include "Animation/AnimSequenceBase.h"
#include "AniMantisTestLayerClasses.generated.h"

/** A weapon's clip set (a struct of clips on the layer class's defaults). */
USTRUCT()
struct FAniMantisTestClipSet
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<UAnimSequenceBase> Forward;
};

/** Stand-in for an AnimBlueprint item-layers base class (Specs/Runtime/LayerRulesSpec.cpp). */
UCLASS(Transient, NotBlueprintable)
class UAniMantisTestLayersBase : public UAnimInstance
{
	GENERATED_BODY()
public:
	UPROPERTY()
	FAniMantisTestClipSet Clips;

	UPROPERTY()
	TArray<TObjectPtr<UAnimSequenceBase>> Breaks;
};

/** A weapon's child of it: only its defaults differ. */
UCLASS(Transient, NotBlueprintable)
class UAniMantisTestLayersChild : public UAniMantisTestLayersBase
{
	GENERATED_BODY()
};

/** Another weapon's child, on the same layer graph (rifle and shotgun share one). */
UCLASS(Transient, NotBlueprintable)
class UAniMantisTestLayersOther : public UAniMantisTestLayersBase
{
	GENERATED_BODY()
};
