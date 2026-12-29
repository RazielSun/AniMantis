// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#include "Components/PIENetworkComponent.h"
#if WITH_AUTOMATION_TESTS && ENABLE_PIE_NETWORK_TEST

#include "AniMantisAdoptionSubsystem.h"
#include "AniMantisAnimInstance.h"
#include "AniMantisGraphComponent.h"
#include "AniMantisRuntimeSnapshot.h"
#include "AniMantisSettings.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "GameMapsSettings.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Runtime/AniMantisInputs.h"
#include "Runtime/AniMantisPreparedGraph.h"

/*
 * AniMantis in multiplayer : PIE sessions in one process on a new empty map (characters fly: no ground) with
 * the host's game mode (its GlobalDefaultGameMode, or -AniMantisNetGameMode=<class path>). Per role - authority,
 * autonomous proxy, simulated proxy, dedicated server - the specs check that adoption applies, what the graph's pawn
 * inputs read while a player walks and after it stops, the root motion mode against the replaced AnimBlueprint, and that
 * a montage shows on a simulated proxy. Every observation is logged (AddInfo) for the risk baseline.
 */
namespace FAniMantisNetSpecPrivate
{
	TSubclassOf<AGameModeBase> HostGameMode()
	{
		FString Path;
		if (!FParse::Value(FCommandLine::Get(), TEXT("AniMantisNetGameMode="), Path) || Path.IsEmpty())
		{
			Path = UGameMapsSettings::GetGlobalDefaultGameMode();
		}
		UClass* Class = Path.IsEmpty() ? nullptr : LoadClass<AGameModeBase>(nullptr, *Path);
		return Class ? Class : AGameModeBase::StaticClass();
	}

	const TCHAR* RoleName(const ENetRole Role)
	{
		switch (Role)
		{
		case ROLE_Authority: return TEXT("authority");
		case ROLE_AutonomousProxy: return TEXT("autonomous");
		case ROLE_SimulatedProxy: return TEXT("simulated");
		default: return TEXT("none");
		}
	}

	const TCHAR* WorldName(const UWorld& World)
	{
		switch (World.GetNetMode())
		{
		case NM_DedicatedServer: return TEXT("dedicated");
		case NM_ListenServer: return TEXT("listen");
		case NM_Client: return TEXT("client");
		default: return TEXT("standalone");
		}
	}

	TArray<ACharacter*> Characters(UWorld& World)
	{
		TArray<ACharacter*> Out;
		for (TActorIterator<ACharacter> It(&World); It; ++It)
		{
			Out.Add(*It);
		}
		// The same order in every world: by player id (characters without a player state last).
		Out.Sort([](const ACharacter& A, const ACharacter& B)
		{
			const int32 IdA = A.GetPlayerState() ? A.GetPlayerState()->GetPlayerId() : MAX_int32;
			const int32 IdB = B.GetPlayerState() ? B.GetPlayerState()->GetPlayerId() : MAX_int32;
			return IdA < IdB;
		});
		return Out;
	}

	UAniMantisGraphComponent* Driver(const ACharacter& Character)
	{
		TInlineComponentArray<UAniMantisGraphComponent*> Components(&Character);
		for (UAniMantisGraphComponent* Component : Components)
		{
			if (Component && Component->IsDrivingMesh() && Component->GetTargetMesh() == Character.GetMesh())
			{
				return Component;
			}
		}
		return nullptr;
	}

	/** A host may keep bAutoAdopt off: adopt by hand there. Every driving component publishes its inputs. */
	void Adopt(UWorld& World)
	{
		if (UAniMantisAdoptionSubsystem* Adoption = World.GetSubsystem<UAniMantisAdoptionSubsystem>(); Adoption && !GetDefault<UAniMantisSettings>()->bAutoAdopt)
		{
			Adoption->AdoptAll();
		}
		for (ACharacter* Character : Characters(World))
		{
			if (UAniMantisGraphComponent* Component = Driver(*Character))
			{
				Component->bPublishSnapshot = true;
			}
		}
	}

	/** A mesh some adoption rule wants (its anim class or, once adopted, the class it replaced). */
	bool Adoptable(const ACharacter& Character)
	{
		const USkeletalMeshComponent* Mesh = Character.GetMesh();
		if (!Mesh || !Mesh->GetSkeletalMeshAsset())
		{
			return false;
		}
		if (Driver(Character))
		{
			return true;
		}
		const UClass* Class = const_cast<USkeletalMeshComponent*>(Mesh)->GetAnimClass();
		for (const FAniMantisAdoptionRule& Rule : GetDefault<UAniMantisSettings>()->Adoptions)
		{
			const UClass* RuleClass = Rule.AnimClass.Get();
			if (Class && RuleClass && Class->IsChildOf(RuleClass))
			{
				return true;
			}
		}
		return false;
	}

	/** An input's value as the last update read it (by source; -1 when the graph has no such input). */
	float Input(const UAniMantisGraphComponent& Component, const EAniMantisInputSource Source)
	{
		const FAniMantisPreparedGraph* Prepared = Component.GetPreparedGraphForInit();
		const FAniMantisRuntimeSnapshot* Snapshot = Component.GetPublishedSnapshot();
		if (!Prepared || !Snapshot)
		{
			return -1.f;
		}
		const TArray<FAniMantisInputDesc>& Inputs = Prepared->Definition->Inputs;
		for (int32 Index = 0; Index < Inputs.Num(); ++Index)
		{
			if (Inputs[Index].Source == Source && Snapshot->Inputs.IsValidIndex(Index))
			{
				return Snapshot->Inputs[Index].Value;
			}
		}
		return -1.f;
	}

	struct FRow
	{
		FString Text;
		ENetRole Role = ROLE_None;
		bool bLocal = false;
		bool bAdoptable = false;
		bool bDriven = false;
		/** A human player's character (bots and NPCs do not walk in these specs). */
		bool bPlayer = false;
		float Speed = -1.f;
		float ShouldMove = -1.f;
		uint64 Serial = 0;
	};

	FRow Describe(UWorld& World, ACharacter& Character)
	{
		FRow Row;
		Row.Role = Character.GetLocalRole();
		Row.bLocal = Character.IsLocallyControlled();
		Row.bAdoptable = Adoptable(Character);
		Row.bPlayer = Character.GetPlayerState() && !Character.GetPlayerState()->IsABot();
		const UAniMantisGraphComponent* Component = Driver(Character);
		Row.bDriven = Component != nullptr;
		const UCharacterMovementComponent* Movement = Character.GetCharacterMovement();
		const FVector Accel = Movement ? Movement->GetCurrentAcceleration() : FVector::ZeroVector;
		const USkeletalMeshComponent* Mesh = Character.GetMesh();
		const UAnimInstance* Instance = Mesh ? Mesh->GetAnimInstance() : nullptr;
		const FAniMantisRuntimeSnapshot* Snapshot = Component ? Component->GetPublishedSnapshot() : nullptr;
		Row.Serial = Snapshot ? Snapshot->UpdateSerial : 0;
		if (Component)
		{
			Row.Speed = Input(*Component, EAniMantisInputSource::PawnGroundSpeed);
			Row.ShouldMove = Input(*Component, EAniMantisInputSource::PawnShouldMove);
		}
		FString States;
		if (Snapshot)
		{
			for (const FAniMantisRuntimeMachine& Machine : Snapshot->Machines)
			{
				States += FString::Printf(TEXT(" %s=%s"), *Machine.NodeId.ToString(), *Machine.State.ToString());
			}
		}
		static const UEnum* TickEnum = StaticEnum<EVisibilityBasedAnimTickOption>();
		static const UEnum* RootEnum = StaticEnum<ERootMotionMode::Type>();
		Row.Text = FString::Printf(TEXT("[%s] %s %s%s: %s, anim %s, root motion %s, tick %s, serial %llu, vel %.0f, accel (%.2f %.2f %.2f) |%.2f|, speed %.1f, should_move %.0f,%s"),
			WorldName(World), *Character.GetName(), RoleName(Row.Role), Row.bLocal ? TEXT(" local") : TEXT(""),
			Row.bDriven ? TEXT("ADOPTED") : Row.bAdoptable ? TEXT("NOT ADOPTED") : TEXT("no rule"),
			*GetNameSafe(Instance ? Instance->GetClass() : nullptr), Instance ? *RootEnum->GetNameStringByValue(static_cast<int64>(Instance->RootMotionMode.GetValue())) : TEXT("-"),
			Mesh ? *TickEnum->GetNameStringByValue(static_cast<int64>(Mesh->VisibilityBasedAnimTickOption)) : TEXT("-"), Row.Serial,
			Character.GetVelocity().Size2D(), Accel.X, Accel.Y, Accel.Z, Accel.Size(), Row.Speed, Row.ShouldMove, *States);
		return Row;
	}

	/** Every character of every world; Visit gets the world and its rows. */
	void Report(FAutomationTestBase& Test, const TCHAR* Phase, TConstArrayView<UWorld*> Worlds, TFunctionRef<void(UWorld&, TConstArrayView<FRow>)> Visit)
	{
		for (UWorld* World : Worlds)
		{
			TArray<FRow> Rows;
			for (ACharacter* Character : Characters(*World))
			{
				Rows.Add(Describe(*World, *Character));
				Test.AddInfo(FString::Printf(TEXT("%s: %s"), Phase, *Rows.Last().Text));
			}
			Visit(*World, Rows);
		}
	}

	/** The local player's character of a world (null on a dedicated server). */
	ACharacter* LocalCharacter(UWorld& World, const int32 Player = 0)
	{
		int32 Seen = 0;
		for (FConstPlayerControllerIterator It = World.GetPlayerControllerIterator(); It; ++It)
		{
			APlayerController* Controller = It->Get();
			if (Controller && Controller->IsLocalController() && Seen++ == Player)
			{
				return Cast<ACharacter>(Controller->GetPawn());
			}
		}
		return nullptr;
	}

	/** The graph's first montage slot (DefaultSlot in the templates, FullBody in some hosts). */
	FName FirstSlot(const UAniMantisGraphComponent& Component)
	{
		const FAniMantisPreparedGraph* Prepared = Component.GetPreparedGraphForInit();
		if (Prepared)
		{
			for (const FAniMantisNodeDesc& Node : Prepared->Definition->Nodes)
			{
				if (Node.Kind == EAniMantisNodeKind::Slot)
				{
					return Node.Name;
				}
			}
		}
		return NAME_None;
	}

	/** Root motion mode of the AnimBlueprint adoption replaced (its class default). */
	TOptional<ERootMotionMode::Type> ReplacedRootMotion(const UAniMantisGraphComponent& Component)
	{
		const FAniMantisAdoptionRule* Found = nullptr;
		for (const FAniMantisAdoptionRule& Rule : GetDefault<UAniMantisSettings>()->Adoptions)
		{
			if (Rule.Graph == Component.GraphPath || Rule.Graph == Component.GetSourcePath())
			{
				Found = &Rule;
				break;
			}
		}
		const UClass* Class = Found ? Found->AnimClass.Get() : nullptr;
		if (!Class)
		{
			return {};
		}
		return Class->GetDefaultObject<UAnimInstance>()->RootMotionMode.GetValue();
	}
}

using namespace FAniMantisNetSpecPrivate;

/** Walk / stop / montage on every role; Worlds are the server's first. */
struct FAniMantisNetScenario
{
	FAutomationTestBase& Test;
	TArray<UWorld*> Worlds;
	double PhaseStart = -1.0;
	/** Characters (by world) driven during the walk, with the inputs read 1.5 s in and 0.6 s after the stop. */
	FString Walkers;

	explicit FAniMantisNetScenario(FAutomationTestBase& InTest) : Test(InTest) {}

	/**
	 * Game time on the server's world, not wall time: tests run at a fixed 60 Hz step, faster or slower than real time
	 * with the host's load, and a wall-clock wait let a 0.87 s montage finish before the 0.25 s check.
	 */
	double Now() const
	{
		return Worlds.Num() > 0 && Worlds[0] ? Worlds[0]->GetTimeSeconds() : FPlatformTime::Seconds();
	}

	bool Elapsed(const double Seconds)
	{
		if (PhaseStart < 0.0)
		{
			PhaseStart = Now();
		}
		if (Now() - PhaseStart < Seconds)
		{
			return false;
		}
		PhaseStart = -1.0;
		return true;
	}

	void Setup()
	{
		for (UWorld* World : Worlds)
		{
			// The new map has no ground: the characters fly (no gravity, no movement base to send across the network),
			// braking as on the ground, side by side (the default start spot is the origin for every player).
			int32 Slot = 0;
			for (ACharacter* Character : Characters(*World))
			{
				UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
				Movement->BrakingDecelerationFlying = Movement->BrakingDecelerationWalking > 0.f ? Movement->BrakingDecelerationWalking : 2048.f;
				if (World->GetNetMode() != NM_Client || Character->IsLocallyControlled())
				{
					Movement->SetMovementMode(MOVE_Flying);
					Character->SetActorLocation(FVector(0.0, 400.0 * Slot, 120.0), false, nullptr, ETeleportType::TeleportPhysics);
				}
				++Slot;
			}
		}
	}

	/** Every local player walks forward (each world moves its own locally controlled characters). */
	void Walk()
	{
		for (UWorld* World : Worlds)
		{
			for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
			{
				APlayerController* Controller = It->Get();
				if (Controller && Controller->IsLocalController() && Controller->GetPawn())
				{
					Controller->GetPawn()->AddMovementInput(FVector::ForwardVector, 1.f);
				}
			}
		}
	}

	void CheckAdopted(const TCHAR* Phase)
	{
		Report(Test, Phase, Worlds, [this](UWorld& World, TConstArrayView<FRow> Rows)
		{
			for (const FRow& Row : Rows)
			{
				if (Row.bAdoptable)
				{
					Test.TestTrue(FString::Printf(TEXT("adopted on %s (%s)"), WorldName(World), RoleName(Row.Role)), Row.bDriven);
				}
			}
		});
	}

	void CheckWalking()
	{
		Report(Test, TEXT("walking"), Worlds, [this](UWorld& World, TConstArrayView<FRow> Rows)
		{
			for (const FRow& Row : Rows)
			{
				if (!Row.bDriven || !Row.bPlayer || Row.ShouldMove < 0.f)
				{
					continue;
				}
				// Every local player walks; every role must see it moving (the template rule: speed > 3 and accelerating).
				Test.TestTrue(FString::Printf(TEXT("speed while walking on %s (%s)"), WorldName(World), RoleName(Row.Role)), Row.Speed > 100.f);
				Test.TestEqual(FString::Printf(TEXT("should_move while walking on %s (%s)"), WorldName(World), RoleName(Row.Role)), Row.ShouldMove, 1.f);
			}
		});
	}

	/** 0.15 s after the input stopped every character still slides; no role may read input then (pawn.should_move). */
	void CheckBraking()
	{
		Report(Test, TEXT("braking"), Worlds, [this](UWorld& World, TConstArrayView<FRow> Rows)
		{
			for (const FRow& Row : Rows)
			{
				if (Row.bDriven && Row.ShouldMove >= 0.f && Row.Speed > 50.f)
				{
					Test.TestEqual(FString::Printf(TEXT("should_move while braking on %s (%s)"), WorldName(World), RoleName(Row.Role)), Row.ShouldMove, 0.f);
				}
			}
		});
	}

	void CheckStopped()
	{
		Report(Test, TEXT("stopped"), Worlds, [this](UWorld& World, TConstArrayView<FRow> Rows)
		{
			for (const FRow& Row : Rows)
			{
				if (Row.bDriven && Row.ShouldMove >= 0.f)
				{
					Test.TestEqual(FString::Printf(TEXT("should_move 0.6 s after the stop on %s (%s)"), WorldName(World), RoleName(Row.Role)), Row.ShouldMove, 0.f);
				}
			}
		});
	}

	void CheckRootMotion()
	{
		for (UWorld* World : Worlds)
		{
			for (ACharacter* Character : Characters(*World))
			{
				const UAniMantisGraphComponent* Component = Driver(*Character);
				const TOptional<ERootMotionMode::Type> Replaced = Component ? ReplacedRootMotion(*Component) : TOptional<ERootMotionMode::Type>();
				if (Replaced.IsSet())
				{
					Test.TestEqual(FString::Printf(TEXT("root motion mode of %s on %s = the replaced AnimBlueprint's"), *Character->GetName(), WorldName(*World)),
						static_cast<int32>(Character->GetMesh()->GetAnimInstance()->RootMotionMode.GetValue()), static_cast<int32>(Replaced.GetValue()));
				}
			}
		}
	}

	/** A montage played on a simulated proxy (as a game's multicast would) shows in the graph's slot. */
	UAnimInstance* ProxyMontageInstance = nullptr;
	FName ProxySlot;
	void PlayMontageOnAProxy()
	{
		UAnimSequence* Clip = LoadObject<UAnimSequence>(nullptr, TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Jump/MM_Land.MM_Land"));
		for (UWorld* World : Worlds)
		{
			for (ACharacter* Character : Characters(*World))
			{
				const UAniMantisGraphComponent* Component = Driver(*Character);
				if (Character->GetLocalRole() != ROLE_SimulatedProxy || !Component || !Clip || ProxyMontageInstance)
				{
					continue;
				}
				ProxySlot = FirstSlot(*Component);
				ProxyMontageInstance = Character->GetMesh()->GetAnimInstance();
				if (!ProxySlot.IsNone() && ProxyMontageInstance)
				{
					ProxyMontageInstance->PlaySlotAnimationAsDynamicMontage(Clip, ProxySlot, 0.05f, 0.05f, 1.f, 1);
				}
			}
		}
		if (!ProxyMontageInstance)
		{
			Test.AddInfo(TEXT("montage on a proxy: skipped (no adopted simulated proxy or no MM_Land clip)"));
		}
	}

	void CheckMontageOnTheProxy()
	{
		if (!ProxyMontageInstance || ProxySlot.IsNone())
		{
			return;
		}
		const float Weight = ProxyMontageInstance->GetSlotMontageGlobalWeight(ProxySlot);
		Test.AddInfo(FString::Printf(TEXT("montage on a simulated proxy: slot %s global weight %.2f"), *ProxySlot.ToString(), Weight));
		Test.TestTrue(TEXT("a montage shows on a simulated proxy"), Weight > 0.5f);
	}
};

/** Listen server + 1 client: the host's character is a simulated proxy on the client, the client's an authority on the server. */
NETWORK_TEST_CLASS(FAniMantisNetListenSpec, "AniMantis.Net.ListenServer")
{
	FPIENetworkComponent<FBasePIENetworkComponentState> Network{TestRunner, TestCommandBuilder, bInitializing};
	TUniquePtr<FAniMantisNetScenario> Scenario;

	BEFORE_EACH()
	{
		FNetworkComponentBuilder<FBasePIENetworkComponentState>().AsListenServer().WithClients(1).WithGameMode(HostGameMode()).Build(Network);
		Scenario = MakeUnique<FAniMantisNetScenario>(*TestRunner);
		// The host's own Blueprints on an empty map (TopDown's controller spawning from an empty list, weapon effects
		// without a renderer) are not what these specs check: ignored, whether they occur or not.
		TestRunner->AddExpectedError(TEXT("Blueprint Runtime Error"), EAutomationExpectedErrorFlags::Contains, -1);
	}

	void Worlds(FBasePIENetworkComponentState& State)
	{
		Scenario->Worlds.AddUnique(State.World);
	}

	TEST_METHOD(RolesAdoptWalkStopAndShowMontages)
	{
		Network.ThenServer([this](FBasePIENetworkComponentState& State) { Worlds(State); })
			.ThenClients([this](FBasePIENetworkComponentState& State) { Worlds(State); })
			.Then(TEXT("floor"), [this] { Scenario->Setup(); })
			.Until(TEXT("settle 1.5 s"), [this] { return Scenario->Elapsed(1.5); })
			.Then(TEXT("adopt"), [this] { for (UWorld* World : Scenario->Worlds) { Adopt(*World); } })
			.Until(TEXT("updates 0.5 s"), [this] { return Scenario->Elapsed(0.5); })
			.Then(TEXT("adoption per role"), [this] { Scenario->CheckAdopted(TEXT("adoption")); Scenario->CheckRootMotion(); })
			.Until(TEXT("walk 1.5 s"), [this] { Scenario->Walk(); return Scenario->Elapsed(1.5); })
			.Then(TEXT("inputs while walking"), [this] { Scenario->Walk(); Scenario->CheckWalking(); })
			.Until(TEXT("stop 0.15 s"), [this] { return Scenario->Elapsed(0.15); })
			.Then(TEXT("inputs while braking"), [this] { Scenario->CheckBraking(); })
			.Until(TEXT("stop 0.45 s more"), [this] { return Scenario->Elapsed(0.45); })
			.Then(TEXT("inputs after the stop"), [this] { Scenario->CheckStopped(); Scenario->PlayMontageOnAProxy(); })
			.Until(TEXT("montage 0.25 s"), [this] { return Scenario->Elapsed(0.25); })
			.Then(TEXT("montage on the proxy"), [this] { Scenario->CheckMontageOnTheProxy(); });
	}

	/** A second local player on the listen server (split-screen), then the client's pawn respawns. */
	TEST_METHOD(SplitScreenPlayerAndRespawnedPawnAreAdopted)
	{
		Network.ThenServer([this](FBasePIENetworkComponentState& State) { Worlds(State); })
			.ThenClients([this](FBasePIENetworkComponentState& State) { Worlds(State); })
			.Then(TEXT("floor"), [this] { Scenario->Setup(); for (UWorld* World : Scenario->Worlds) { Adopt(*World); } })
			.Then(TEXT("split-screen player"), [this]
			{
				// -AniMantisNetNoSplitScreen: a host whose UI cannot take a second local player in automation (CommonUI
				// ensures without a Slate user for it).
				if (FParse::Param(FCommandLine::Get(), TEXT("AniMantisNetNoSplitScreen")))
				{
					AddInfo(TEXT("split-screen: skipped (-AniMantisNetNoSplitScreen)"));
					return;
				}
				UWorld* Server = Scenario->Worlds[0];
				APlayerController* Second = UGameplayStatics::CreatePlayer(Server, -1, true);
				AddInfo(FString::Printf(TEXT("CreatePlayer: %s, pawn %s"), *GetNameSafe(Second), Second ? *GetNameSafe(Second->GetPawn()) : TEXT("-")));
				Scenario->Setup();
			})
			.Until(TEXT("1.5 s"), [this] { return Scenario->Elapsed(1.5); })
			.Then(TEXT("split-screen adopted"), [this]
			{
				for (UWorld* World : Scenario->Worlds) { Adopt(*World); }
				Scenario->CheckAdopted(TEXT("split-screen"));
				ASSERT_THAT(IsTrue(FParse::Param(FCommandLine::Get(), TEXT("AniMantisNetNoSplitScreen")) || Scenario->Worlds[0]->GetNumPlayerControllers() >= 3, TEXT("the second local player joined the server")));
				const int32 AdoptableCount = Characters(*Scenario->Worlds[0]).FilterByPredicate([](const ACharacter* Character) { return Adoptable(*Character); }).Num();
				AddInfo(FString::Printf(TEXT("server: %d players, %d characters an adoption rule wants"), Scenario->Worlds[0]->GetNumPlayerControllers(), AdoptableCount));
			})
			.Then(TEXT("respawn the client's pawn"), [this]
			{
				UWorld* Server = Scenario->Worlds[0];
				for (FConstPlayerControllerIterator It = Server->GetPlayerControllerIterator(); It; ++It)
				{
					APlayerController* Controller = It->Get();
					if (Controller && !Controller->IsLocalController())
					{
						APawn* Old = Controller->GetPawn();
						Controller->UnPossess();
						if (Old)
						{
							Old->Destroy();
						}
						Server->GetAuthGameMode()->RestartPlayer(Controller);
						AddInfo(FString::Printf(TEXT("respawned %s -> %s"), *GetNameSafe(Old), *GetNameSafe(Controller->GetPawn())));
					}
				}
				Scenario->Setup();
			})
			.Until(TEXT("1.5 s"), [this] { return Scenario->Elapsed(1.5); })
			.Then(TEXT("respawned pawn adopted"), [this]
			{
				for (UWorld* World : Scenario->Worlds) { Adopt(*World); }
				Scenario->CheckAdopted(TEXT("respawn"));
			});
	}
};

/** Dedicated server + 2 clients: the server has no local player; each client sees the other as a simulated proxy. */
NETWORK_TEST_CLASS(FAniMantisNetDedicatedSpec, "AniMantis.Net.DedicatedServer")
{
	FPIENetworkComponent<FBasePIENetworkComponentState> Network{TestRunner, TestCommandBuilder, bInitializing};
	TUniquePtr<FAniMantisNetScenario> Scenario;
	TMap<TWeakObjectPtr<ACharacter>, uint64> ServerSerials;

	BEFORE_EACH()
	{
		FNetworkComponentBuilder<FBasePIENetworkComponentState>().AsDedicatedServer().WithClients(2).WithGameMode(HostGameMode()).Build(Network);
		Scenario = MakeUnique<FAniMantisNetScenario>(*TestRunner);
		// The host's own Blueprints on an empty map (TopDown's controller spawning from an empty list, weapon effects
		// without a renderer) are not what these specs check: ignored, whether they occur or not.
		TestRunner->AddExpectedError(TEXT("Blueprint Runtime Error"), EAutomationExpectedErrorFlags::Contains, -1);
	}

	void Worlds(FBasePIENetworkComponentState& State)
	{
		Scenario->Worlds.AddUnique(State.World);
	}

	/** The server runs a graph as the mesh's VisibilityBasedAnimTickOption says (no rendering on a dedicated server). */
	void RecordServerSerials()
	{
		for (ACharacter* Character : Characters(*Scenario->Worlds[0]))
		{
			const UAniMantisGraphComponent* Component = Driver(*Character);
			const FAniMantisRuntimeSnapshot* Snapshot = Component ? Component->GetPublishedSnapshot() : nullptr;
			ServerSerials.Add(Character, Snapshot ? Snapshot->UpdateSerial : 0);
		}
	}

	void CheckServerTicks()
	{
		for (ACharacter* Character : Characters(*Scenario->Worlds[0]))
		{
			const UAniMantisGraphComponent* Component = Driver(*Character);
			const FAniMantisRuntimeSnapshot* Snapshot = Component ? Component->GetPublishedSnapshot() : nullptr;
			if (!Snapshot)
			{
				continue;
			}
			const uint64 Updates = Snapshot->UpdateSerial - ServerSerials.FindRef(Character);
			const EVisibilityBasedAnimTickOption Option = Character->GetMesh()->VisibilityBasedAnimTickOption;
			const bool bAlways = Option == EVisibilityBasedAnimTickOption::AlwaysTickPose || Option == EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
			AddInfo(FString::Printf(TEXT("dedicated server: %s graph updates over 1.5 s of walking: %llu (tick option %d)"), *Character->GetName(), Updates, static_cast<int32>(Option)));
			if (bAlways)
			{
				TestRunner->TestTrue(TEXT("the graph updates on the dedicated server when the mesh always ticks its pose"), Updates > 10);
			}
			else
			{
				TestRunner->TestTrue(TEXT("the graph does not update on the dedicated server when the mesh ticks its pose only when rendered"), Updates <= 1);
			}
		}
	}

	TEST_METHOD(ServerAndTwoClientsAdoptWalkAndStop)
	{
		Network.ThenServer([this](FBasePIENetworkComponentState& State) { Worlds(State); })
			.ThenClients([this](FBasePIENetworkComponentState& State) { Worlds(State); })
			.Then(TEXT("floor"), [this] { Scenario->Setup(); })
			.Until(TEXT("settle 1.5 s"), [this] { return Scenario->Elapsed(1.5); })
			.Then(TEXT("adopt"), [this] { for (UWorld* World : Scenario->Worlds) { Adopt(*World); } })
			.Until(TEXT("updates 0.5 s"), [this] { return Scenario->Elapsed(0.5); })
			.Then(TEXT("adoption per role"), [this] { Scenario->CheckAdopted(TEXT("adoption")); Scenario->CheckRootMotion(); RecordServerSerials(); })
			.Until(TEXT("walk 1.5 s"), [this] { Scenario->Walk(); return Scenario->Elapsed(1.5); })
			.Then(TEXT("inputs while walking"), [this] { Scenario->Walk(); Scenario->CheckWalking(); CheckServerTicks(); })
			.Until(TEXT("stop 0.15 s"), [this] { return Scenario->Elapsed(0.15); })
			.Then(TEXT("inputs while braking"), [this] { Scenario->CheckBraking(); })
			.Until(TEXT("stop 0.45 s more"), [this] { return Scenario->Elapsed(0.45); })
			.Then(TEXT("inputs after the stop"), [this] { Scenario->CheckStopped(); Scenario->PlayMontageOnAProxy(); })
			.Until(TEXT("montage 0.25 s"), [this] { return Scenario->Elapsed(0.25); })
			.Then(TEXT("montage on the proxy"), [this] { Scenario->CheckMontageOnTheProxy(); });
	}
};

#endif
