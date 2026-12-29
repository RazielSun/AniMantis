// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Engine/DeveloperSettings.h"
#include "AniMantisAnimInstance.h"
#include "AniMantisSettings.generated.h"

class UAnimInstance;

/** One adoption rule: a skeletal mesh running AnimClass (or a child of it) is moved onto Graph. */
USTRUCT()
struct FAniMantisAdoptionRule
{
	GENERATED_BODY()

	/** The AnimBlueprint class to replace, e.g. /Game/Characters/Mannequins/Anims/Unarmed/ABP_Unarmed.ABP_Unarmed_C. */
	UPROPERTY(EditAnywhere, Config, Category = "AniMantis")
	TSoftClassPtr<UAnimInstance> AnimClass;

	/** Project-relative graph file. */
	UPROPERTY(EditAnywhere, Config, Category = "AniMantis")
	FString Graph;

	/** Optional: only actors of this class (or children). */
	UPROPERTY(EditAnywhere, Config, Category = "AniMantis")
	TSoftClassPtr<AActor> ActorClass;

	/** Optional: only the skeletal mesh component with this name. */
	UPROPERTY(EditAnywhere, Config, Category = "AniMantis")
	FName MeshComponent;

	/** Optional: the anim instance class (a C++ subclass of UAniMantisAnimInstance; UAniMantisGraphComponent::InstanceClass). */
	UPROPERTY(EditAnywhere, Config, Category = "AniMantis")
	TSoftClassPtr<UAniMantisAnimInstance> InstanceClass;
};

/**
 * One weapon-layer rule. When gameplay links an AnimBlueprint layer class (LinkAnimClassLayers, as weapon
 * equipment often does) into a mesh AniMantis runs, and that class is LayerClass or a child of it, AniMantis links Layers instead; each
 * linked layer graph takes, for its resources named in Resources, the object the linked class's defaults hold at that
 * property path. UnlinkAnimClassLayers resets the layers this rule linked. Rules are tried most derived LayerClass first.
 */
USTRUCT()
struct FAniMantisLayerRule
{
	GENERATED_BODY()

	/** The layer class gameplay links, or a parent of it, e.g. /Game/.../ABP_WeaponLayersBase.ABP_WeaponLayersBase_C. */
	UPROPERTY(EditAnywhere, Config, Category = "AniMantis")
	TSoftClassPtr<UAnimInstance> LayerClass;

	/** Layer node id ("Outer.Inner" for a nested one) -> graph path (a file or a graph asset). */
	UPROPERTY(EditAnywhere, Config, Category = "AniMantis")
	TMap<FName, FString> Layers;

	/**
	 * Graph resource id -> property path on the linked class's defaults ("Jog_Cardinals.Forward", "Idle_Breaks[0]";
	 * a Blueprint struct member by its display name). Applied to every layer graph above that has the resource; a path
	 * that holds nothing leaves the graph's own resource.
	 */
	UPROPERTY(EditAnywhere, Config, Category = "AniMantis")
	TMap<FName, FString> Resources;
};

/**
 * Project settings (DefaultGame.ini, [/Script/AniMantis.AniMantisSettings]). With bAutoAdopt every game world moves
 * matching meshes onto their graphs at BeginPlay and on spawn: no Blueprint or C++ change in the project.
 */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "AniMantis"))
class ANIMANTIS_API UAniMantisSettings : public UDeveloperSettings
{
	GENERATED_BODY()
public:
	virtual FName GetCategoryName() const override { return TEXT("Plugins"); }

	UPROPERTY(EditAnywhere, Config, Category = "Adoption")
	bool bAutoAdopt = false;

	/**
	 * Actors a Level Sequence spawned (spawnables, tagged SequencerActor by the engine on 5.6-5.8) are left on
	 * their AnimBlueprints, so a cutscene does not show one frame of the ABP and then a graph switch. True adopts them too.
	 */
	UPROPERTY(EditAnywhere, Config, Category = "Adoption")
	bool bAdoptSequencerSpawnables = false;

	/**
	 * Seconds between full scans of the world's pawns for meshes gameplay gave an adoptable class (a weapon ABP
	 * swap). Spawns are adopted on their own event and meshes the graph lost are re-adopted at once; the scan is the
	 * fallback, spread over several ticks (AdoptionScanPawnsPerTick per tick).
	 */
	UPROPERTY(EditAnywhere, Config, Category = "Adoption", meta = (ClampMin = "0.25"))
	float AdoptionScanSeconds = 2.f;

	UPROPERTY(EditAnywhere, Config, Category = "Adoption", meta = (ClampMin = "1"))
	int32 AdoptionScanPawnsPerTick = 32;

	/** Seconds before a mesh whose adoption failed is tried again (AdoptAll and a changed graph retry at once). */
	UPROPERTY(EditAnywhere, Config, Category = "Adoption", meta = (ClampMin = "0"))
	float AdoptionRetrySeconds = 5.f;

	/**
	 * Montage slots a graph without them plays in another of its slots: key = the slot a montage asks for, value = the
	 * graph's slot. Sequencer animation sections play in `DefaultSlot`; some graphs only have `FullBody`, so
	 * `DefaultSlot -> FullBody` makes cutscene animation show on them. Ignored by graphs that have the key slot.
	 * Montage route only: with the MovieSceneAnimMixer plugin loaded and Sequencer.AnimMixer.OverrideAnimationTrack on
	 * (its default), sections are mixed by the Anim Mixer and never reach a slot (README, Sequencer).
	 */
	UPROPERTY(EditAnywhere, Config, Category = "Slots")
	TMap<FName, FName> SlotAliases;
	/** First matching rule wins. */
	UPROPERTY(EditAnywhere, Config, Category = "Adoption")
	TArray<FAniMantisAdoptionRule> Adoptions;

	/** AnimBlueprint layer classes gameplay links (LinkAnimClassLayers) -> AniMantis layer graphs. */
	UPROPERTY(EditAnywhere, Config, Category = "Layers")
	TArray<FAniMantisLayerRule> LayerRules;
};
