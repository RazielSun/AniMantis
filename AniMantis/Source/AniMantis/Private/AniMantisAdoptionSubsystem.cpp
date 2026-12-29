// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "AniMantisAdoptionSubsystem.h"

#include "AniMantisGraphComponent.h"
#include "AniMantisLog.h"
#include "AniMantisSettings.h"
#include "AIController.h"
#include "Animation/AnimInstance.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "TimerManager.h"
#include "AniMantisRuntimeSnapshot.h"
#include "GameFramework/PlayerController.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Compiler/AniMantisCompiler.h"
#include "Engine/SkeletalMesh.h"
#include "HAL/FileManager.h"

bool UAniMantisAdoptionSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld() && Super::ShouldCreateSubsystem(Outer);
}

TStatId UAniMantisAdoptionSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UAniMantisAdoptionSubsystem, STATGROUP_Tickables);
}

void UAniMantisAdoptionSubsystem::ResolveRules()
{
	if (bRulesResolved)
	{
		return;
	}
	bRulesResolved = true;
	const UAniMantisSettings* Settings = GetDefault<UAniMantisSettings>();
	RuleAnimClasses.Reset();
	RuleActorClasses.Reset();
	for (const FAniMantisAdoptionRule& Rule : Settings->Adoptions)
	{
		UClass* AnimClass = Rule.AnimClass.IsNull() ? nullptr : Rule.AnimClass.LoadSynchronous();
		UClass* ActorClass = Rule.ActorClass.IsNull() ? nullptr : Rule.ActorClass.LoadSynchronous();
		if (!Rule.AnimClass.IsNull() && !AnimClass)
		{
			UE_LOG(LogAniMantis, Warning, TEXT("AniMantis adoption: anim class %s not found"), *Rule.AnimClass.ToString());
		}
		RuleAnimClasses.Add(AnimClass);
		RuleActorClasses.Add(ActorClass);
	}
}

void UAniMantisAdoptionSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	ParseLaunchOptions();
	if (!GetDefault<UAniMantisSettings>()->bAutoAdopt)
	{
		return;
	}
	AdoptAll();
	SpawnHandle = InWorld.AddOnActorSpawnedHandler(FOnActorSpawned::FDelegate::CreateUObject(this, &UAniMantisAdoptionSubsystem::OnActorSpawned));
}

void UAniMantisAdoptionSubsystem::Deinitialize()
{
	UE_LOG(LogAniMantis, Verbose, TEXT("Deinitialize adoption, %d adopted, crowd %d"), Adopted.Num(), Crowd.Num());
	if (UWorld* World = GetWorld(); World && SpawnHandle.IsValid())
	{
		World->RemoveOnActorSpawnedHandler(SpawnHandle);
	}
	SpawnHandle.Reset();
	Super::Deinitialize();
}

void UAniMantisAdoptionSubsystem::OnActorSpawned(AActor* Actor)
{
	// One tick later: spawn-time code (BeginPlay, possession, Blueprint construction) may still change the mesh.
	if (UWorld* World = GetWorld(); World && Actor && !bSuspended)
	{
		TWeakObjectPtr<AActor> Weak(Actor);
		TWeakObjectPtr<UAniMantisAdoptionSubsystem> Self(this);
		World->GetTimerManager().SetTimerForNextTick([Weak, Self]()
		{
			// A ReleaseAll before this tick suspends adoption; it is checked again here.
			if (Weak.IsValid() && Self.IsValid() && !Self->bSuspended)
			{
				Self->AdoptActor(*Weak.Get());
			}
		});
	}
}

const FAniMantisAdoptionRule* UAniMantisAdoptionSubsystem::FindRule(const AActor& Actor, const USkeletalMeshComponent& Mesh) const
{
	const UAniMantisSettings* Settings = GetDefault<UAniMantisSettings>();
	const UClass* MeshClass = const_cast<USkeletalMeshComponent&>(Mesh).GetAnimClass();
	if (!MeshClass)
	{
		return nullptr;
	}
	for (int32 Index = 0; Index < Settings->Adoptions.Num() && Index < RuleAnimClasses.Num(); ++Index)
	{
		const FAniMantisAdoptionRule& Rule = Settings->Adoptions[Index];
		const UClass* AnimClass = RuleAnimClasses[Index].Get();
		const UClass* ActorClass = RuleActorClasses[Index].Get();
		if (!AnimClass || !MeshClass->IsChildOf(AnimClass) || Rule.Graph.IsEmpty())
		{
			continue;
		}
		if (!Rule.ActorClass.IsNull() && (!ActorClass || !Actor.IsA(ActorClass)))
		{
			continue;
		}
		if (!Rule.MeshComponent.IsNone() && Mesh.GetFName() != Rule.MeshComponent)
		{
			continue;
		}
		return &Rule;
	}
	return nullptr;
}

bool UAniMantisAdoptionSubsystem::IsAdoptionComponent(const UAniMantisGraphComponent* Component) const
{
	return Adopted.Contains(TWeakObjectPtr<UAniMantisGraphComponent>(const_cast<UAniMantisGraphComponent*>(Component)));
}

UAniMantisAdoptionSubsystem::FFailedKey UAniMantisAdoptionSubsystem::FailedKeyOf(USkeletalMeshComponent& Mesh)
{
	FFailedKey Key;
	Key.Mesh = &Mesh;
	Key.AnimClass = Mesh.GetAnimClass();
	Key.Asset = Mesh.GetSkeletalMeshAsset();
	return Key;
}

FDateTime UAniMantisAdoptionSubsystem::GraphFileTime(const FString& Graph)
{
	// Graph assets have no file here (FDateTime::MinValue); a file graph's edit time.
	return Graph.StartsWith(TEXT("/")) ? FDateTime::MinValue() : IFileManager::Get().GetTimeStamp(*(FPaths::ProjectDir() / Graph));
}

bool UAniMantisAdoptionSubsystem::IsKnownFailure(const FFailedKey& Key, const FString& Graph)
{
	const FFailure* Failure = FailedPairs.Find(Key);
	if (!Failure)
	{
		return false;
	}
	const UWorld* World = GetWorld();
	const double Now = World ? World->GetRealTimeSeconds() : 0.0;
	if (Now - Failure->Time >= GetDefault<UAniMantisSettings>()->AdoptionRetrySeconds || Failure->Environment != AniMantisCompiler::EnvironmentStamp()
		|| Failure->SourceTime != GraphFileTime(Graph))
	{
		FailedPairs.Remove(Key);
		return false;
	}
	return true;
}

bool UAniMantisAdoptionSubsystem::IsSequencerSpawnable(const AActor& Actor)
{
	// The engine's tag for actors a sequence spawned (LevelSequenceActorSpawner, MovieSceneSpawnableBinding and
	// MovieSceneSpawnableActorBinding on 5.6-5.8), added right after the spawn: adoption runs a tick later and sees it.
	static const FName SequencerActorTag(TEXT("SequencerActor"));
	return Actor.ActorHasTag(SequencerActorTag) && !GetDefault<UAniMantisSettings>()->bAdoptSequencerSpawnables;
}

int32 UAniMantisAdoptionSubsystem::AdoptActor(AActor& Actor)
{
	ResolveRules();
	int32 Count = 0;
	if (IsSequencerSpawnable(Actor))
	{
		return 0;
	}
	TInlineComponentArray<USkeletalMeshComponent*> Meshes(&Actor);
	TInlineComponentArray<UAniMantisGraphComponent*> Existing(&Actor);
	for (USkeletalMeshComponent* Mesh : Meshes)
	{
		if (!Mesh || !Mesh->IsRegistered())
		{
			continue;
		}
		if (Existing.ContainsByPredicate([Mesh](const UAniMantisGraphComponent* Component) { return Component && Component->GetTargetMesh() == Mesh && (Component->IsDrivingMesh() || Component->HasStalledGraph()); }))
		{
			++Count;
			continue;
		}
		// A mesh the actor gives its own AniMantis component to belongs to that component: adoption runs in
		// OnWorldBeginPlay, before the component's BeginPlay activates it, and must neither take the mesh first
		// (a ComponentConflict for the owner's component) nor reuse, retarget or destroy that component.
		if (Existing.ContainsByPredicate([this, Mesh](const UAniMantisGraphComponent* Component)
			{
				return Component && !IsAdoptionComponent(Component) && (Component->GetTargetMesh() == Mesh || Component->FindDefaultMesh() == Mesh);
			}))
		{
			continue;
		}
		const FAniMantisAdoptionRule* Rule = FindRule(Actor, *Mesh);
		const FFailedKey Key = FailedKeyOf(*Mesh);
		if (!Rule || IsKnownFailure(Key, GraphOverride.IsEmpty() ? Rule->Graph : GraphOverride))
		{
			continue;
		}
		// Reuse an idle component of this mesh (left behind when gameplay swapped the class), else add one.
		UAniMantisGraphComponent* Component = nullptr;
		for (UAniMantisGraphComponent* Candidate : Existing)
		{
			if (Candidate && IsAdoptionComponent(Candidate) && !Candidate->IsGraphActive() && Candidate->MeshComponentName == Mesh->GetFName())
			{
				Component = Candidate;
				break;
			}
		}
		if (!Component)
		{
			Component = NewObject<UAniMantisGraphComponent>(&Actor, NAME_None, RF_Transient);
			Component->bActivateOnBeginPlay = false;
			Component->MeshComponentName = Mesh->GetFName();
			Actor.AddInstanceComponent(Component);
			Component->RegisterComponent();
		}
		const FString& Graph = GraphOverride.IsEmpty() ? Rule->Graph : GraphOverride;
		Component->GraphPath = Graph;
		Component->InstanceClass = Rule->InstanceClass.LoadSynchronous();
		if (Component->UseGraphFile(*Mesh, Graph))
		{
			Adopted.Add(Component);
			++Count;
			UE_LOG(LogAniMantis, Log, TEXT("AniMantis adopted %s.%s -> %s"), *Actor.GetName(), *Mesh->GetName(), *Graph);
		}
		else
		{
			++Failed;
			// A mesh not ready yet (no asset, another component holds it) is tried again on the next scan.
			const bool bTransient = Component->GetLastDiagnostics().Items.ContainsByPredicate([](const FAniMantisDiagnostic& Diagnostic)
			{
				return Diagnostic.Code == EAniMantisDiagnosticCode::MeshNotEligible || Diagnostic.Code == EAniMantisDiagnosticCode::ComponentConflict;
			});
			if (!bTransient)
			{
				FFailure& Failure = FailedPairs.Add(Key);
				Failure.Time = GetWorld() ? GetWorld()->GetRealTimeSeconds() : 0.0;
				Failure.Environment = AniMantisCompiler::EnvironmentStamp();
				Failure.SourceTime = GraphFileTime(Graph);
			}
			for (const FAniMantisDiagnostic& Diagnostic : Component->GetLastDiagnostics().Items)
			{
				UE_LOG(LogAniMantis, Warning, TEXT("AniMantis adoption of %s failed: %s"), *Actor.GetName(), *Diagnostic.ToString());
			}
			Component->DestroyComponent();
		}
	}
	return Count;
}

int32 UAniMantisAdoptionSubsystem::AdoptAll()
{
	bSuspended = false;
	// An explicit request tries every earlier failure again.
	FailedPairs.Reset();
	int32 Count = 0;
	if (UWorld* World = GetWorld())
	{
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			Count += AdoptActor(**It);
		}
	}
	return Count;
}

int32 UAniMantisAdoptionSubsystem::ReleaseAll()
{
	bSuspended = true;
	int32 Count = 0;
	for (const TWeakObjectPtr<UAniMantisGraphComponent>& Weak : Adopted)
	{
		if (UAniMantisGraphComponent* Component = Weak.Get())
		{
			if (Component->IsGraphActive() && Component->DeactivateGraph())
			{
				++Count;
			}
			Component->DestroyComponent();
		}
	}
	Adopted.Reset();
	return Count;
}

void UAniMantisAdoptionSubsystem::Rescan()
{
	TArray<UAniMantisGraphComponent*, TInlineAllocator<4>> Stalled;
	for (const TWeakObjectPtr<UAniMantisGraphComponent>& Weak : Adopted)
	{
		UAniMantisGraphComponent* Component = Weak.Get();
		if (Component && Component->IsGraphActive() && !Component->IsDrivingMesh())
		{
			if (Component->HasStalledGraph())
			{
				// Still our class, but its re-initialization ran no graph (another skeleton): released below with
				// the prior class restored, and adopted again for the mesh as it is now.
				Stalled.Add(Component);
			}
			else
			{
				Component->ForgetMesh();
			}
			// The new class may have a rule of its own: this actor is looked at again below, without a full scan.
			Dirty.Add(Component->GetOwner());
		}
	}
	for (UAniMantisGraphComponent* Component : Stalled)
	{
		Component->DeactivateGraph();
	}
	for (auto It = Adopted.CreateIterator(); It; ++It)
	{
		if (!It->IsValid())
		{
			It.RemoveCurrent();
		}
	}
	// Failures of meshes that are gone, and launch-option bookkeeping of destroyed components.
	for (auto It = FailedPairs.CreateIterator(); It; ++It)
	{
		if (!It->Key.Mesh.IsValid())
		{
			It.RemoveCurrent();
		}
	}
	for (auto It = LinkedComponents.CreateIterator(); It; ++It)
	{
		if (!It->IsValid())
		{
			It.RemoveCurrent();
		}
	}
	const UAniMantisSettings* Settings = GetDefault<UAniMantisSettings>();
	if (!Settings->bAutoAdopt || bSuspended)
	{
		Dirty.Reset();
		ScanQueue.Reset();
		return;
	}
	for (const TWeakObjectPtr<AActor>& Weak : Dirty)
	{
		if (AActor* Actor = Weak.Get())
		{
			AdoptActor(*Actor);
		}
	}
	Dirty.Reset();
	// The full scan (gameplay swapping an unadopted mesh to an adoptable class) is the rare fallback: one pass
	// every AdoptionScanSeconds, AdoptionScanPawnsPerTick pawns per rescan, so a big world has no spike every 15 frames.
	UWorld* World = GetWorld();
	if (ScanQueue.IsEmpty() && ScanTime >= Settings->AdoptionScanSeconds && World)
	{
		ScanTime = 0.f;
		for (TActorIterator<APawn> It(World); It; ++It)
		{
			ScanQueue.Add(*It);
		}
	}
	for (int32 Budget = FMath::Max(1, Settings->AdoptionScanPawnsPerTick); Budget > 0 && !ScanQueue.IsEmpty(); --Budget)
	{
		if (APawn* Pawn = ScanQueue.Pop(EAllowShrinking::No).Get())
		{
			AdoptActor(*Pawn);
		}
	}
}

int32 UAniMantisAdoptionSubsystem::GetAdoptedCount() const
{
	int32 Count = 0;
	for (const TWeakObjectPtr<UAniMantisGraphComponent>& Weak : Adopted)
	{
		Count += Weak.IsValid() && Weak->IsGraphActive() ? 1 : 0;
	}
	return Count;
}

int32 UAniMantisAdoptionSubsystem::SpawnCrowd(TSubclassOf<APawn> PawnClass, const FVector& Origin, const int32 Count, const bool bAdopt)
{
	for (const TWeakObjectPtr<APawn>& Weak : Crowd)
	{
		if (APawn* Pawn = Weak.Get())
		{
			Pawn->Destroy();
		}
	}
	Crowd.Reset();
	UWorld* World = GetWorld();
	if (!World || !PawnClass || Count <= 0)
	{
		return 0;
	}
	const int32 Side = FMath::CeilToInt(FMath::Sqrt(static_cast<float>(Count)));
	const float Spacing = 200.f;
	for (int32 Index = 0; Index < Count; ++Index)
	{
		const FVector Offset((Index / Side - Side * 0.5f) * Spacing, (Index % Side - Side * 0.5f) * Spacing, 0.f);
		const FTransform Transform(FRotator::ZeroRotator, Origin + Offset + FVector(400.f, 0.f, 0.f));
		APawn* Pawn = World->SpawnActorDeferred<APawn>(PawnClass, Transform, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn);
		if (!Pawn)
		{
			continue;
		}
		// A neutral AI controller, set before spawning finishes (auto possession): the crowd is an animation load, and
		// a class's own AI (state trees, perception) may expect another pawn class.
		Pawn->AIControllerClass = AAIController::StaticClass();
		Pawn->FinishSpawning(Transform);
		if (Pawn->GetController() == nullptr)
		{
			Pawn->SpawnDefaultController();
		}
		Crowd.Add(Pawn);
		if (bAdopt)
		{
			AdoptActor(*Pawn);
		}
	}
	return Crowd.Num();
}

void UAniMantisAdoptionSubsystem::Tick(const float DeltaTime)
{
	Super::Tick(DeltaTime);
	RescanTime += DeltaTime;
	ScanTime += DeltaTime;
	if (RescanTime >= 0.25f && (GetDefault<UAniMantisSettings>()->bAutoAdopt || !Adopted.IsEmpty()))
	{
		RescanTime = 0.f;
		Rescan();
	}
	TickLaunchOptions(DeltaTime);
	if (Crowd.IsEmpty())
	{
		return;
	}
	// Each member walks a slow circle, pausing every few seconds, so locomotion state machines cycle idle/move.
	CrowdTime += DeltaTime;
	for (int32 Index = 0; Index < Crowd.Num(); ++Index)
	{
		APawn* Pawn = Crowd[Index].Get();
		if (!Pawn)
		{
			continue;
		}
		const float Phase = CrowdTime + Index * 0.37f;
		if (FMath::Fmod(Phase, 6.f) < 4.f)
		{
			const float Angle = Phase * 0.8f;
			Pawn->AddMovementInput(FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0.f), 1.f);
		}
	}
}

void UAniMantisAdoptionSubsystem::ParseLaunchOptions()
{
#if !UE_BUILD_SHIPPING
	FParse::Value(FCommandLine::Get(), TEXT("AniMantisGraph="), GraphOverride);
	FParse::Value(FCommandLine::Get(), TEXT("AniMantisCrowd="), LaunchCrowd);
	FParse::Value(FCommandLine::Get(), TEXT("AniMantisWatch="), WatchInterval);
	// -AniMantisLayer=<layer>=<graph>[,<layer>=<graph>...]: linked into every active graph 3 s in (with -AniMantisWatch).
	FString LayerArg;
	FParse::Value(FCommandLine::Get(), TEXT("AniMantisLayer="), LayerArg, false);
	TArray<FString> Links;
	LayerArg.ParseIntoArray(Links, TEXT(","));
	for (const FString& Link : Links)
	{
		FString Layer;
		FString Graph;
		if (Link.Split(TEXT("="), &Layer, &Graph))
		{
			LayerLinks.Add({FName(*Layer), Graph});
		}
	}
	LaunchCrowd = FMath::Clamp(LaunchCrowd, 0, 1024);
	// -AniMantisCrowdAbp: the launch crowd keeps its AnimBlueprints (the baseline of a packaged perf run).
	bLaunchCrowdAbp = FParse::Param(FCommandLine::Get(), TEXT("AniMantisCrowdAbp"));
	if (!GraphOverride.IsEmpty() || LaunchCrowd > 0 || WatchInterval > 0.f)
	{
		UE_LOG(LogAniMantis, Display, TEXT("AniMantis launch options: graph '%s', crowd %d%s, watch %.1fs"), *GraphOverride, LaunchCrowd,
			bLaunchCrowdAbp ? TEXT(" (AnimBlueprints)") : TEXT(""), WatchInterval);
	}
#endif
}

void UAniMantisAdoptionSubsystem::TickLaunchOptions(const float DeltaTime)
{
#if !UE_BUILD_SHIPPING
	LaunchTime += DeltaTime;
	UWorld* World = GetWorld();
	if (LaunchCrowd > 0 && LaunchTime > 1.f && World)
	{
		const APlayerController* Controller = World->GetFirstPlayerController();
		if (const APawn* Player = Controller ? Controller->GetPawn() : nullptr)
		{
			// An AnimBlueprint crowd: adoption stops taking new actors (the player keeps its graph).
			bSuspended = bSuspended || bLaunchCrowdAbp;
			const int32 Spawned = SpawnCrowd(Player->GetClass(), Player->GetActorLocation(), LaunchCrowd, !bLaunchCrowdAbp);
			UE_LOG(LogAniMantis, Display, TEXT("AniMantis launch crowd: %d pawns%s"), Spawned, bLaunchCrowdAbp ? TEXT(" on their AnimBlueprints") : TEXT(""));
			LaunchCrowd = 0;
		}
	}
	if (WatchInterval <= 0.f || !World)
	{
		return;
	}
	WatchTime += DeltaTime;
	++WatchFrames;
	if (WatchTime < WatchInterval)
	{
		return;
	}
	int32 Active = 0;
	// Counts over all active instances: matched clips, machine states and the graphs linked into layers.
	TMap<FString, int32> Clips;
	TMap<FString, int32> States;
	TMap<FString, int32> Layers;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		TInlineComponentArray<UAniMantisGraphComponent*> Components(*It);
		for (UAniMantisGraphComponent* Component : Components)
		{
			if (!Component || !Component->IsGraphActive())
			{
				continue;
			}
			++Active;
			if (!LayerLinks.IsEmpty() && LaunchTime > 3.f && !LinkedComponents.Contains(Component))
			{
				LinkedComponents.Add(Component);
				for (const TPair<FName, FString>& Link : LayerLinks)
				{
					if (!Component->LinkLayer(Link.Key, Link.Value))
					{
						UE_LOG(LogAniMantis, Warning, TEXT("AniMantis launch layer %s -> %s failed"), *Link.Key.ToString(), *Link.Value);
					}
				}
			}
			if (const FAniMantisRuntimeSnapshot* Snapshot = Component->GetPublishedSnapshot())
			{
				for (const FAniMantisRuntimeMatch& Match : Snapshot->Matches)
				{
					++Clips.FindOrAdd(Match.Asset.ToString());
				}
				for (const FAniMantisRuntimeMachine& Machine : Snapshot->Machines)
				{
					++States.FindOrAdd(Machine.NodeId.ToString() + TEXT("=") + Machine.State.ToString());
				}
				for (const FAniMantisRuntimeLayer& Layer : Snapshot->Layers)
				{
					// x.xml, x.anim.ng and GA_x all show as x.
					FString Name = Layer.Graph.IsEmpty() ? FString(TEXT("none")) : FPaths::GetBaseFilename(Layer.Graph);
					Name.RemoveFromEnd(TEXT(".anim"));
					++Layers.FindOrAdd(Layer.LayerId.ToString() + TEXT("=") + Name);
				}
			}
		}
	}
	auto Summary = [](const TMap<FString, int32>& Counts)
	{
		FString Text;
		for (const TPair<FString, int32>& Item : Counts)
		{
			Text += FString::Printf(TEXT(" %s x%d"), *Item.Key, Item.Value);
		}
		return Text.IsEmpty() ? FString(TEXT(" none")) : Text;
	};
	UE_LOG(LogAniMantis, Display, TEXT("AniMantis watch: %.2f ms/frame over %d frames, %d active instances, crowd %d, matched:%s; states:%s; layers:%s"),
		WatchTime * 1000.f / FMath::Max(1, WatchFrames), WatchFrames, Active, Crowd.Num(), *Summary(Clips), *Summary(States), *Summary(Layers));
	WatchTime = 0.f;
	WatchFrames = 0;
#endif
}