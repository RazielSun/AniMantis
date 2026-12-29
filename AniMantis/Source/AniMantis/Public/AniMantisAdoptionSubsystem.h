// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Subsystems/WorldSubsystem.h"
#include "AniMantisAdoptionSubsystem.generated.h"

class APawn;
class UAniMantisGraphComponent;
class USkeletalMeshComponent;
struct FAniMantisAdoptionRule;

/**
 * Game worlds only. Applies UAniMantisSettings::Adoptions to actors (at world BeginPlay and one tick after each spawn
 * when bAutoAdopt), and owns the debug "crowd" (AniMantis.Crowd) used as an in-level performance scene.
 */
UCLASS()
class ANIMANTIS_API UAniMantisAdoptionSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** Adopts every matching mesh of the actor; returns how many meshes now run a graph. */
	int32 AdoptActor(AActor& Actor);
	/** Adopts every actor of the world; returns the number of adopted meshes. */
	int32 AdoptAll();
	/** Hands every adopted mesh back to its previous anim class; returns how many were released. */
	int32 ReleaseAll();
	/** Every rule adopts onto Graph instead of its own from now on (empty: the rules' graphs again); the
	 *  -AniMantisGraph= launch option. Adopted meshes keep their graph until adopted again. */
	void SetGraphOverride(const FString& Graph) { GraphOverride = Graph; }

	/** Spawns Count copies of the class around Origin that wander in circles; 0 removes the crowd. */
	int32 SpawnCrowd(TSubclassOf<APawn> PawnClass, const FVector& Origin, int32 Count, bool bAdopt);
	int32 GetCrowdSize() const { return Crowd.Num(); }

	int32 GetAdoptedCount() const;
	int32 GetFailedCount() const { return Failed; }
	/** Component was created by this subsystem (not one the actor brought). */
	bool IsAdoptionComponent(const UAniMantisGraphComponent* Component) const;

private:
	const FAniMantisAdoptionRule* FindRule(const AActor& Actor, const USkeletalMeshComponent& Mesh) const;
	void OnActorSpawned(AActor* Actor);
	FDelegateHandle SpawnHandle;
	/** Components this subsystem created (a set: IsAdoptionComponent runs per mesh on every rescan, crowds included). */
	TSet<TWeakObjectPtr<UAniMantisGraphComponent>> Adopted;
	TArray<TWeakObjectPtr<APawn>> Crowd;
	float CrowdTime = 0.f;
	float RescanTime = 0.f;
	/** Time since the last full pawn scan started, and the pawns that scan still has to visit. */
	float ScanTime = 0.f;
	TArray<TWeakObjectPtr<APawn>> ScanQueue;
	/** Actors whose adopted mesh got another class: adopted again on the next rescan (no full scan needed). */
	TSet<TWeakObjectPtr<AActor>> Dirty;
	/** ReleaseAll stops automatic adoption in this world until AdoptAll. */
	bool bSuspended = false;
	/**
	 * Meshes whose adoption failed (mesh component + its anim class + its skeletal mesh asset), with when and under
	 * which compile environment. Retried after AdoptionRetrySeconds, when the compile environment changed (a graph file
	 * edited and recompiled, ClearCache), when the mesh asset or class changed (another key) and on AdoptAll. Failures
	 * that say "not now" (MeshNotEligible, ComponentConflict) are not recorded at all.
	 */
	struct FFailedKey
	{
		TWeakObjectPtr<USkeletalMeshComponent> Mesh;
		TWeakObjectPtr<UClass> AnimClass;
		TWeakObjectPtr<UObject> Asset;
		bool operator==(const FFailedKey& Other) const { return Mesh == Other.Mesh && AnimClass == Other.AnimClass && Asset == Other.Asset; }
		friend uint32 GetTypeHash(const FFailedKey& Key) { return HashCombineFast(GetTypeHash(Key.Mesh), HashCombineFast(GetTypeHash(Key.AnimClass), GetTypeHash(Key.Asset))); }
	};
	struct FFailure
	{
		double Time = 0.0;
		uint32 Environment = 0;
		/** The graph file's time stamp (an edit retries). */
		FDateTime SourceTime;
	};
	TMap<FFailedKey, FFailure> FailedPairs;
	static FFailedKey FailedKeyOf(USkeletalMeshComponent& Mesh);
	bool IsKnownFailure(const FFailedKey& Key, const FString& Graph);
	static FDateTime GraphFileTime(const FString& Graph);
	/** A Level Sequence spawnable (tag SequencerActor), unless the settings adopt them. */
	static bool IsSequencerSpawnable(const AActor& Actor);

public:
	/** Specs: meshes currently remembered as failed. */
	int32 GetRememberedFailures() const { return FailedPairs.Num(); }

private:
	/** Gameplay may swap a mesh's anim class (weapons): hand stale graphs back and adopt the new class. every
	 *  0.25 s over the adopted components only; the world's pawns are scanned every AdoptionScanSeconds, a slice per tick. */
	void Rescan();
	int32 Failed = 0;
	/** Resolved rule classes, parallel to the settings array. */
	TArray<TWeakObjectPtr<UClass>> RuleAnimClasses;
	TArray<TWeakObjectPtr<UClass>> RuleActorClasses;
	bool bRulesResolved = false;
	void ResolveRules();

	/**
	 * Launch options (development builds), for packaged runs and perf captures: -AniMantisGraph=<path> runs every adopted
	 * mesh on that graph instead of its rule's; -AniMantisCrowd=<n> spawns the crowd a second after BeginPlay;
	 * -AniMantisWatch=<seconds> logs frame time, instances, the motion matching clips, machine states and linked layers at
	 * that interval; -AniMantisLayer=<layer>=<graph>[,...] links those graphs into every active graph 3 s in;
	 * -AniMantisCrowdAbp keeps the launch crowd on its AnimBlueprints (the baseline of a packaged perf run).
	 */
	FString GraphOverride;
	int32 LaunchCrowd = 0;
	bool bLaunchCrowdAbp = false;
	float WatchInterval = 0.f;
	/** -AniMantisLayer: layer id -> graph, linked once into each active graph. */
	TArray<TPair<FName, FString>> LayerLinks;
	TSet<TWeakObjectPtr<UAniMantisGraphComponent>> LinkedComponents;
	float WatchTime = 0.f;
	float LaunchTime = 0.f;
	int32 WatchFrames = 0;
	void ParseLaunchOptions();
	void TickLaunchOptions(float DeltaTime);
};
