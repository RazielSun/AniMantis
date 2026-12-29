// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "AniMantisConsole.h"

#if !UE_BUILD_SHIPPING

#include "AniMantisAdoptionSubsystem.h"
#include "AniMantisGraphAsset.h"
#include "AniMantisGraphComponent.h"
#include "AniMantisMirrorTable.h"
#include "AniMantisLog.h"
#include "AniMantisPoseSearch.h"
#include "Animation/Skeleton.h"
#include "PoseSearch/PoseSearchDatabase.h"
#include "Compiler/AniMantisCompiler.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Paths.h"

namespace
{
	ACharacter* ResolveCharacter(UWorld* World)
	{
		if (!World || !World->IsGameWorld())
		{
			UE_LOG(LogAniMantis, Warning, TEXT("AniMantis console: no game world"));
			return nullptr;
		}
		const APlayerController* Controller = World->GetFirstPlayerController();
		ACharacter* Character = Controller ? Cast<ACharacter>(Controller->GetPawn()) : nullptr;
		if (!Character || !Character->GetMesh())
		{
			UE_LOG(LogAniMantis, Warning, TEXT("AniMantis console: no player character with a mesh"));
			return nullptr;
		}
		return Character;
	}

	/** The component driving the character's main mesh (adoption may have added several). */
	UAniMantisGraphComponent* FindComponent(const ACharacter& Character)
	{
		TInlineComponentArray<UAniMantisGraphComponent*> Components(&Character);
		for (UAniMantisGraphComponent* Component : Components)
		{
			if (Component && Component->GetTargetMesh() == Character.GetMesh())
			{
				return Component;
			}
		}
		for (UAniMantisGraphComponent* Component : Components)
		{
			if (Component && !Component->GetTargetMesh())
			{
				return Component;
			}
		}
		return nullptr;
	}

	void LogDiagnostics(const UAniMantisGraphComponent& Component)
	{
		for (const FAniMantisDiagnostic& Diagnostic : Component.GetLastDiagnostics().Items)
		{
			UE_LOG(LogAniMantis, Warning, TEXT("%s"), *Diagnostic.ToString());
		}
	}

	void Use(const TArray<FString>& Args, UWorld* World)
	{
		if (Args.Num() != 1)
		{
			UE_LOG(LogAniMantis, Warning, TEXT("Usage: AniMantis.Use <project-relative xml path>"));
			return;
		}
		ACharacter* Character = ResolveCharacter(World);
		if (!Character)
		{
			return;
		}
		UAniMantisGraphComponent* Component = FindComponent(*Character);
		if (!Component)
		{
			Component = NewObject<UAniMantisGraphComponent>(Character, NAME_None, RF_Transient);
			Component->bActivateOnBeginPlay = false;
			Character->AddInstanceComponent(Component);
			Component->RegisterComponent();
		}
		if (Component->UseGraphFile(*Character->GetMesh(), Args[0]))
		{
			UE_LOG(LogAniMantis, Log, TEXT("AniMantis using %s, revision %d"), *Component->GetSourcePath(), Component->GetRevision());
		}
		else
		{
			LogDiagnostics(*Component);
		}
	}

	UAniMantisGraphComponent* RequireComponent(UWorld* World)
	{
		ACharacter* Character = ResolveCharacter(World);
		if (!Character)
		{
			return nullptr;
		}
		UAniMantisGraphComponent* Component = FindComponent(*Character);
		if (!Component || !Component->IsGraphActive())
		{
			UE_LOG(LogAniMantis, Warning, TEXT("AniMantis is not active on the player character"));
			return nullptr;
		}
		return Component;
	}

	void Reload(const TArray<FString>& Args, UWorld* World)
	{
		if (Args.Num() == 1 && Args[0] == TEXT("all"))
		{
			// Compile each file once (dropping the cache), then every instance reloads from the cache and shares it.
			AniMantisCompiler::ClearCache();
			int32 Ok = 0;
			int32 Bad = 0;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				TInlineComponentArray<UAniMantisGraphComponent*> Components(*It);
				for (UAniMantisGraphComponent* Component : Components)
				{
					// Only meshes the graph still drives (a mesh gameplay moved to another class is let go by Reload).
					if (Component && Component->IsDrivingMesh())
					{
						(Component->Reload(false) ? Ok : Bad)++;
					}
				}
			}
			UE_LOG(LogAniMantis, Log, TEXT("AniMantis reloaded %d instances, %d failed"), Ok, Bad);
			return;
		}
		if (UAniMantisGraphComponent* Component = RequireComponent(World))
		{
			if (Component->Reload())
			{
				UE_LOG(LogAniMantis, Log, TEXT("AniMantis reloaded %s, revision %d (playback carried over by node id)"), *Component->GetSourcePath(), Component->GetRevision());
			}
			else
			{
				LogDiagnostics(*Component);
			}
		}
	}

	void Off(const TArray<FString>&, UWorld* World)
	{
		if (UAniMantisGraphComponent* Component = RequireComponent(World))
		{
			if (Component->DeactivateGraph())
			{
				UE_LOG(LogAniMantis, Log, TEXT("AniMantis off"));
			}
			else
			{
				LogDiagnostics(*Component);
			}
		}
	}

	void Dump(const TArray<FString>&, UWorld* World)
	{
		UAniMantisGraphComponent* Component = RequireComponent(World);
		if (!Component)
		{
			return;
		}
		const bool bWasPublishing = Component->bPublishSnapshot;
		Component->bPublishSnapshot = true;
		const FAniMantisRuntimeSnapshot* Snapshot = Component->GetPublishedSnapshot();
		if (!Snapshot || !Snapshot->bFull)
		{
			UE_LOG(LogAniMantis, Warning, TEXT("AniMantis snapshot publishing %s; run AniMantis.Dump again after the next update"),
				bWasPublishing ? TEXT("is on") : TEXT("is now on"));
			return;
		}
		UE_LOG(LogAniMantis, Log, TEXT("AniMantis revision %d hash %s serial %llu, updated on %s"), Snapshot->Revision, *Snapshot->SourceHash.ToString(), Snapshot->UpdateSerial,
			Snapshot->bWorkerUpdate ? TEXT("a worker thread") : TEXT("the game thread"));
		for (const FAniMantisRuntimeMachine& Machine : Snapshot->Machines)
		{
			UE_LOG(LogAniMantis, Log, TEXT("  machine %s state %s time %.2f weight %.2f transitions %d"), *Machine.NodeId.ToString(),
				*Machine.State.ToString(), Machine.StateTime, Machine.StateWeight, Machine.TransitionCount);
		}
		for (const FAniMantisRuntimeInput& Input : Snapshot->Inputs)
		{
			UE_LOG(LogAniMantis, Log, TEXT("  input %s = %.3f"), *Input.Id.ToString(), Input.Value);
		}
		for (const FAniMantisRuntimeNode& Node : Snapshot->Nodes)
		{
			UE_LOG(LogAniMantis, Log, TEXT("  node %s kind %d resource %s weight %.3f time %.3f position (%.2f, %.2f)"),
				*Node.Id.ToString(), static_cast<int32>(Node.Kind), *Node.ResourceName.ToString(), Node.Weight, Node.Time, Node.PositionX, Node.PositionY);
		}
	}

	void State(const TArray<FString>&, UWorld* World)
	{
		UAniMantisGraphComponent* Component = RequireComponent(World);
		const FAniMantisRuntimeSnapshot* Snapshot = Component ? Component->GetPublishedSnapshot() : nullptr;
		if (!Snapshot)
		{
			return;
		}
		for (const FAniMantisRuntimeMachine& Machine : Snapshot->Machines)
		{
			UE_LOG(LogAniMantis, Log, TEXT("AniMantis %s: %s (%.2fs, weight %.2f, %d transitions)"), *Machine.NodeId.ToString(),
				*Machine.State.ToString(), Machine.StateTime, Machine.StateWeight, Machine.TransitionCount);
		}
		for (const FAniMantisRuntimeMatch& Match : Snapshot->Matches)
		{
			UE_LOG(LogAniMantis, Log, TEXT("AniMantis %s matches %s at %.2fs from %s (input %d): cost %.3f, %s, play rate %.2f; trajectory: a.AnimNode.PoseHistory.DebugDrawTrajectory 1, candidates: Rewind Debugger > Pose Search"),
				*Match.NodeId.ToString(), *Match.Asset.ToString(), Match.Time, *Match.DatabaseName.ToString(), Match.Database, Match.Cost,
				Match.bContinuing ? TEXT("continuing pose") : TEXT("new pose"), Match.PlayRate);
		}
		for (const FAniMantisRuntimeLayer& Layer : Snapshot->Layers)
		{
			UE_LOG(LogAniMantis, Log, TEXT("AniMantis layer %s: %s"), *Layer.LayerId.ToString(), Layer.Graph.IsEmpty() ? TEXT("none") : *Layer.Graph);
		}
	}

	void Layer(const TArray<FString>& Args, UWorld* World)
	{
		if (Args.Num() != 2)
		{
			UE_LOG(LogAniMantis, Warning, TEXT("Usage: AniMantis.Layer <layer id> <graph path | none | default>"));
			return;
		}
		if (UAniMantisGraphComponent* Component = RequireComponent(World))
		{
			const FName LayerId(*Args[0]);
			const bool bOk = Args[1] == TEXT("default") ? Component->ResetLayer(LayerId)
				: Component->LinkLayer(LayerId, Args[1] == TEXT("none") ? FString() : Args[1]);
			if (bOk)
			{
				const FString Linked = Component->GetLinkedLayer(LayerId);
				UE_LOG(LogAniMantis, Log, TEXT("AniMantis layer %s: %s"), *Args[0], Linked.IsEmpty() ? TEXT("none") : *Linked);
			}
			else
			{
				LogDiagnostics(*Component);
			}
		}
	}

	UAniMantisAdoptionSubsystem* Adoption(UWorld* World)
	{
		UAniMantisAdoptionSubsystem* Subsystem = World ? World->GetSubsystem<UAniMantisAdoptionSubsystem>() : nullptr;
		if (!Subsystem)
		{
			UE_LOG(LogAniMantis, Warning, TEXT("AniMantis console: no game world"));
		}
		return Subsystem;
	}

	void Adopt(const TArray<FString>& Args, UWorld* World)
	{
		if (UAniMantisAdoptionSubsystem* Subsystem = Adoption(World))
		{
			if (Args.Num() == 1 && Args[0] == TEXT("off"))
			{
				UE_LOG(LogAniMantis, Log, TEXT("AniMantis released %d adopted meshes"), Subsystem->ReleaseAll());
			}
			else if (Args.Num() == 1)
			{
				// AniMantis.Adopt <graph>: every rule onto that graph (rule: the rules' own graphs again).
				Subsystem->ReleaseAll();
				Subsystem->SetGraphOverride(Args[0] == TEXT("rule") ? FString() : Args[0]);
				UE_LOG(LogAniMantis, Log, TEXT("AniMantis adoption onto %s: %d meshes on graphs, %d failures"), Args[0] == TEXT("rule") ? TEXT("the rules' graphs") : *Args[0],
					Subsystem->AdoptAll(), Subsystem->GetFailedCount());
			}
			else
			{
				UE_LOG(LogAniMantis, Log, TEXT("AniMantis adoption: %d meshes on graphs, %d failures"), Subsystem->AdoptAll(), Subsystem->GetFailedCount());
			}
		}
	}

	void Crowd(const TArray<FString>& Args, UWorld* World)
	{
		UAniMantisAdoptionSubsystem* Subsystem = Adoption(World);
		ACharacter* Character = Subsystem ? ResolveCharacter(World) : nullptr;
		if (!Character || Args.IsEmpty())
		{
			UE_LOG(LogAniMantis, Warning, TEXT("Usage: AniMantis.Crowd <count> [abp]: spawn copies of the player's class (abp keeps their AnimBlueprint)"));
			return;
		}
		const int32 Count = FMath::Clamp(FCString::Atoi(*Args[0]), 0, 1024);
		const bool bKeepBlueprint = Args.Num() > 1 && Args[1] == TEXT("abp");
		const int32 Spawned = Subsystem->SpawnCrowd(Character->GetClass(), Character->GetActorLocation(), Count, !bKeepBlueprint);
		UE_LOG(LogAniMantis, Log, TEXT("AniMantis crowd: %d %s pawns (use 'stat anim' / 'stat AniMantis' to compare)"), Spawned,
			bKeepBlueprint ? TEXT("AnimBlueprint") : TEXT("AniMantis"));
	}

	void Stats(const TArray<FString>&, UWorld* World)
	{
		int32 Active = 0;
		if (World)
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				TInlineComponentArray<UAniMantisGraphComponent*> Components(*It);
				for (const UAniMantisGraphComponent* Component : Components)
				{
					Active += Component && Component->IsGraphActive() ? 1 : 0;
				}
			}
		}
		const UAniMantisAdoptionSubsystem* Subsystem = World ? World->GetSubsystem<UAniMantisAdoptionSubsystem>() : nullptr;
		UE_LOG(LogAniMantis, Log, TEXT("AniMantis: %d active instances, %d adopted, %d adoption failures, crowd %d, %d cached definitions"),
			Active, Subsystem ? Subsystem->GetAdoptedCount() : 0, Subsystem ? Subsystem->GetFailedCount() : 0,
			Subsystem ? Subsystem->GetCrowdSize() : 0, AniMantisCompiler::GetCacheSize());
	}

	void MakePoseDatabase(const TArray<FString>& Args, UWorld*)
	{
#if WITH_EDITOR
		if (Args.Num() < 4)
		{
			UE_LOG(LogAniMantis, Warning, TEXT("Usage: AniMantis.MakePoseDatabase <folder> <name> <skeleton> [base_bias=n] [continuing_bias=n] [looping_bias=n] <clip|folder/wildcard>..."));
			return;
		}
		USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, *Args[2]);
		// key=value options (cost biases) anywhere after the skeleton; everything else is a clip argument.
		FString OptionWhy;
		FAniMantisDatabaseBias Bias;
		TArray<FString> ClipArgs;
		for (const FString& Argument : MakeArrayView(Args).RightChop(3))
		{
			if (!AniMantisPoseSearch::ParseBiasOption(Argument, Bias, OptionWhy))
			{
				ClipArgs.Add(Argument);
			}
		}
		if (!OptionWhy.IsEmpty())
		{
			UE_LOG(LogAniMantis, Error, TEXT("AniMantis.MakePoseDatabase: %s"), *OptionWhy);
			return;
		}
		FString Why;
		const TArray<UAnimationAsset*> Clips = AniMantisPoseSearch::ResolveClips(ClipArgs, Why);
		if (!Skeleton || Clips.IsEmpty())
		{
			UE_LOG(LogAniMantis, Error, TEXT("AniMantis.MakePoseDatabase: %s%s"), Skeleton ? TEXT("") : TEXT("no skeleton; "), *Why);
			return;
		}
		const FString Path = AniMantisPoseSearch::SaveDatabaseAssets(Args[0], Args[1], *Skeleton, Clips, Why, Bias);
		if (Path.IsEmpty())
		{
			UE_LOG(LogAniMantis, Error, TEXT("AniMantis.MakePoseDatabase failed: %s"), *Why);
			return;
		}
		UE_LOG(LogAniMantis, Display, TEXT("AniMantis pose database %s: %d clips%s"), *Path, Clips.Num(), Why.IsEmpty() ? TEXT("") : *(TEXT(" (") + Why + TEXT(")")));
#else
		UE_LOG(LogAniMantis, Warning, TEXT("AniMantis.MakePoseDatabase needs the editor"));
#endif
	}

	/** AniMantis.MakeGraphAsset <xml|all> [folder]: GA_<name> graph assets (text + resource references) for cooked builds. */
	void MakeGraphAsset(const TArray<FString>& Args, UWorld*)
	{
#if WITH_EDITOR
		if (Args.IsEmpty())
		{
			UE_LOG(LogAniMantis, Warning, TEXT("Usage: AniMantis.MakeGraphAsset <Content/AniMantis/x.xml|x.anim.ng|all> [/Game/AniMantis/Graphs]"));
			return;
		}
		const FString Folder = Args.Num() > 1 ? Args[1] : FString(TEXT("/Game/AniMantis/Graphs"));
		TArray<FString> Files;
		if (Args[0] == TEXT("all"))
		{
			Files = UAniMantisGraphAsset::CollectProjectGraphFiles();
		}
		else
		{
			Files.Add(Args[0]);
		}
		int32 Made = 0;
		for (const FString& File : Files)
		{
			FString Why;
			const FString Path = UAniMantisGraphAsset::SaveFromFile(File, Folder, Why);
			if (Path.IsEmpty())
			{
				UE_LOG(LogAniMantis, Error, TEXT("AniMantis.MakeGraphAsset %s failed: %s"), *File, *Why);
				continue;
			}
			++Made;
			UE_LOG(LogAniMantis, Display, TEXT("AniMantis graph asset %s from %s"), *Path, *File);
		}
		UE_LOG(LogAniMantis, Display, TEXT("AniMantis.MakeGraphAsset: %d of %d"), Made, Files.Num());
#else
		UE_LOG(LogAniMantis, Warning, TEXT("AniMantis.MakeGraphAsset needs the editor"));
#endif
	}

	/** AniMantis.MakeMirrorTable <folder> <name> <skeleton>: MDT_<name> for <mirror_table> resources. */
	void MakeMirrorTable(const TArray<FString>& Args, UWorld*)
	{
#if WITH_EDITOR
		USkeleton* Skeleton = Args.Num() == 3 ? LoadObject<USkeleton>(nullptr, *Args[2]) : nullptr;
		if (!Skeleton)
		{
			UE_LOG(LogAniMantis, Warning, TEXT("Usage: AniMantis.MakeMirrorTable <folder> <name> <skeleton object path>"));
			return;
		}
		FString Why;
		const FString Path = AniMantisMirrorTable::Save(Args[0], Args[1], *Skeleton, Why);
		if (Path.IsEmpty())
		{
			UE_LOG(LogAniMantis, Error, TEXT("AniMantis.MakeMirrorTable failed: %s"), *Why);
			return;
		}
		UE_LOG(LogAniMantis, Display, TEXT("AniMantis mirror table %s"), *Path);
#else
		UE_LOG(LogAniMantis, Warning, TEXT("AniMantis.MakeMirrorTable needs the editor"));
#endif
	}

	IConsoleObject* Add(const TCHAR* Name, const TCHAR* Help, void (*Handler)(const TArray<FString>&, UWorld*))
	{
		return IConsoleManager::Get().RegisterConsoleCommand(Name, Help, FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(Handler), ECVF_Default);
	}
}

void AniMantisConsole::Register(TArray<IConsoleObject*>& OutCommands)
{
	OutCommands.Add(Add(TEXT("AniMantis.Use"), TEXT("AniMantis.Use <path.xml>: run the player on a native AniMantis graph."), &Use));
	OutCommands.Add(Add(TEXT("AniMantis.Reload"), TEXT("AniMantis.Reload [all]: recompile and swap the player's (or every) active graph."), &Reload));
	OutCommands.Add(Add(TEXT("AniMantis.Off"), TEXT("Restore the player's original anim class."), &Off));
	OutCommands.Add(Add(TEXT("AniMantis.Dump"), TEXT("Turn on and log the player's full AniMantis snapshot."), &Dump));
	OutCommands.Add(Add(TEXT("AniMantis.State"), TEXT("Log the player's state machine states."), &State));
	OutCommands.Add(Add(TEXT("AniMantis.Layer"), TEXT("AniMantis.Layer <layer> <graph|none|default>: link a graph into a layer of the player's graph (LinkAnimClassLayers)."), &Layer));
	OutCommands.Add(Add(TEXT("AniMantis.Adopt"), TEXT("AniMantis.Adopt [off | <graph> | rule]: apply (or undo) the project's adoption rules to every actor; <graph> adopts onto that graph instead of the rules' own, rule goes back to theirs."), &Adopt));
	OutCommands.Add(Add(TEXT("AniMantis.Crowd"), TEXT("AniMantis.Crowd <count> [abp]: spawn wandering copies of the player's class as a perf scene; 0 removes."), &Crowd));
	OutCommands.Add(Add(TEXT("AniMantis.MakePoseDatabase"), TEXT("AniMantis.MakePoseDatabase <folder> <name> <skeleton> [base_bias=n] [continuing_bias=n] [looping_bias=n] <clip|folder/wildcard>...: editor, creates and indexes PSS_<name> + PSD_<name> for motion_matching (options: the database's search cost biases)."), &MakePoseDatabase));
	OutCommands.Add(Add(TEXT("AniMantis.MakeGraphAsset"), TEXT("AniMantis.MakeGraphAsset <xml|all> [folder]: editor, saves GA_<name> graph assets (text + resource references) for cooked builds; use their object path as a graph path."), &MakeGraphAsset));
	OutCommands.Add(Add(TEXT("AniMantis.MakeMirrorTable"), TEXT("AniMantis.MakeMirrorTable <folder> <name> <skeleton>: editor, saves MDT_<name> (left / right pairs of the skeleton) for <mirror_table>."), &MakeMirrorTable));
	OutCommands.Add(Add(TEXT("AniMantis.Stats"), TEXT("Log AniMantis instance, adoption, crowd and cache counts."), &Stats));
}

void AniMantisConsole::Unregister(TArray<IConsoleObject*>& Commands)
{
	for (IConsoleObject* Command : Commands)
	{
		if (Command)
		{
			IConsoleManager::Get().UnregisterConsoleObject(Command);
		}
	}
	Commands.Reset();
}

#endif // !UE_BUILD_SHIPPING
