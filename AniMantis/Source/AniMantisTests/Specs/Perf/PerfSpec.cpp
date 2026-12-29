// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "AniMantisAdoptionSubsystem.h"
#include "AniMantisAnimInstance.h"
#include "AniMantisGraphAsset.h"
#include "AniMantisSettings.h"
#include "UObject/GarbageCollection.h"
#include "CQTest.h"
#include "Compiler/AniMantisCompiler.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Runtime/AniMantisInputs.h"
#include "Support/AniMantisRuntimeTestUtils.h"

namespace FAniMantisPerfSpecPrivate
{
	using namespace AniMantisRuntimeTest;

	constexpr int32 CrowdSize = 32;
	constexpr int32 WarmupFrames = 30;
	constexpr int32 MeasuredFrames = 150;

	struct FResult
	{
		FString Name;
		double MicrosPerCharacter = 0.0;
		bool bOk = false;
	};

	/** Update + evaluation of every character, synchronously on this thread, timed per frame. */
	double Measure(TArray<ACharacter*>& Characters)
	{
		for (int32 Frame = 0; Frame < WarmupFrames; ++Frame)
		{
			for (ACharacter* Character : Characters)
			{
				Step(*Character, 1);
			}
		}
		const double Start = FPlatformTime::Seconds();
		for (int32 Frame = 0; Frame < MeasuredFrames; ++Frame)
		{
			for (ACharacter* Character : Characters)
			{
				Step(*Character, 1);
			}
		}
		return (FPlatformTime::Seconds() - Start) * 1.0e6 / (static_cast<double>(MeasuredFrames) * Characters.Num());
	}

	FString WithoutFootIk(const FString& Graph)
	{
		return Graph.Replace(TEXT("<graph output=\"IK\">"), TEXT("<graph output=\"Slot\">"))
			.Replace(TEXT("    <control_rig id=\"IK\" asset=\"FootIK\" source=\"Slot\" vars=\"ShouldDoIKTrace=Grounded\"/>\n"), TEXT(""));
	}
}

using namespace FAniMantisPerfSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisPerfSpec, "AniMantis.Perf",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;

	/**
	 * The game-thread share of an update: sampling the pawn, building the input snapshot, and owner members read
	 * through reflection (a property copy vs a UFUNCTION through ProcessEvent). Nanoseconds per call.
	 */
	TEST_METHOD(InputGatheringCostOnTheGameThread)
	{
		ANIMANTIS_NEEDS_TEMPLATE_PORT();
		ACharacter& Character = Spawner.SpawnActor<ACharacter>();
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Definition = AniMantisCompiler::CompileString(TEXT("inputs.xml"), UnarmedGraph(), Out);
		ASSERT_THAT(IsTrue(Definition.IsValid()));
		FAniMantisMemberReader Property;
		FAniMantisMemberReader Function;
		FString Why;
		ASSERT_THAT(IsTrue(FAniMantisMemberReader::Bind(*Character.GetClass(), TEXT("JumpMaxCount"), Property, Why)));
		ASSERT_THAT(IsTrue(FAniMantisMemberReader::Bind(*Character.GetClass(), TEXT("CanJump"), Function, Why)));
		constexpr int32 Calls = 20000;
		FAniMantisInputHistory History;
		FAniMantisPawnSample Sample;
		TArray<float> Values;
		float Sink = 0.f;

		double Start = FPlatformTime::Seconds();
		for (int32 Call = 0; Call < Calls; ++Call)
		{
			AniMantisInputs::SamplePawn(&Character, nullptr, 1.f / 30.f, History, Sample);
			AniMantisInputs::BuildSnapshot(*Definition, Sample, {}, {}, &Character, Values, &History);
			Sink += Values[0];
		}
		const double SnapshotNs = (FPlatformTime::Seconds() - Start) * 1.0e9 / Calls;
		Start = FPlatformTime::Seconds();
		for (int32 Call = 0; Call < Calls; ++Call)
		{
			Sink += Property.Read(&Character);
		}
		const double PropertyNs = (FPlatformTime::Seconds() - Start) * 1.0e9 / Calls;
		Start = FPlatformTime::Seconds();
		for (int32 Call = 0; Call < Calls; ++Call)
		{
			Sink += Function.Read(&Character);
		}
		const double FunctionNs = (FPlatformTime::Seconds() - Start) * 1.0e9 / Calls;
		const FString Text = FString::Printf(TEXT("pawn sample + unarmed snapshot (%d inputs): %.0f ns; owner property: %.0f ns; owner function (ProcessEvent): %.0f ns [%f]"),
			Definition->Inputs.Num(), SnapshotNs, PropertyNs, FunctionNs, Sink * 0.f);
		AddInfo(Text);
		FFileHelper::SaveStringToFile(Text, *(FPaths::ProjectSavedDir() / TEXT("AniMantis/perf_inputs.txt")));
	}

	/**
	 * Same mannequin, same frames, three ways: the template ABP_Unarmed, its AniMantis port, and the port without the
	 * foot IK control rig. Reports microseconds per character per frame (update + evaluation, no parallelism).
	 */
	TEST_METHOD(UnarmedPortAgainstTheAnimBlueprint)
	{
		ANIMANTIS_NEEDS_TEMPLATE_PORT();
		if (!HasMannequin())
		{
			AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project"));
			return;
		}
		UClass* Unarmed = LoadClass<UAnimInstance>(nullptr, UnarmedBlueprint);
		const FString Port = WriteGraph(TEXT("perf_unarmed"), UnarmedGraph());
		const FString PortNoIk = WriteGraph(TEXT("perf_unarmed_noik"), WithoutFootIk(UnarmedGraph()));
		TArray<FResult> Results;

		auto Run = [this, &Results](const FString& Name, TFunctionRef<bool(ACharacter&)> Setup)
		{
			TArray<ACharacter*> Characters;
			FResult Result;
			Result.Name = Name;
			Result.bOk = true;
			for (int32 Index = 0; Index < CrowdSize; ++Index)
			{
				ACharacter& Character = SpawnManny(Spawner);
				Character.SetActorLocation(FVector(Index * 150.0, 0.0, 0.0));
				Result.bOk &= Setup(Character);
				Characters.Add(&Character);
			}
			if (Result.bOk)
			{
				Result.MicrosPerCharacter = Measure(Characters);
			}
			for (ACharacter* Character : Characters)
			{
				Character->Destroy();
			}
			Results.Add(Result);
		};

		if (Unarmed)
		{
			Run(TEXT("ABP_Unarmed"), [Unarmed](ACharacter& Character)
			{
				Character.GetMesh()->SetAnimInstanceClass(Unarmed);
				return Character.GetMesh()->GetAnimInstance() != nullptr;
			});
		}
		Run(TEXT("AniMantis unarmed port"), [&Port](ACharacter& Character)
		{
			return AddComponent(Character).UseGraphFile(*Character.GetMesh(), Port);
		});
		Run(TEXT("AniMantis port, no foot IK"), [&PortNoIk](ACharacter& Character)
		{
			return AddComponent(Character).UseGraphFile(*Character.GetMesh(), PortNoIk);
		});

		FString Json = TEXT("{\n  \"characters\": ") + FString::FromInt(CrowdSize) + TEXT(",\n  \"frames\": ") + FString::FromInt(MeasuredFrames) + TEXT(",\n  \"results\": [\n");
		for (int32 Index = 0; Index < Results.Num(); ++Index)
		{
			const FResult& Result = Results[Index];
			AddInfo(FString::Printf(TEXT("%-28s %s %.2f us/character/frame"), *Result.Name, Result.bOk ? TEXT("ok  ") : TEXT("FAIL"), Result.MicrosPerCharacter));
			Json += FString::Printf(TEXT("    {\"name\": \"%s\", \"ok\": %s, \"us_per_character\": %.3f}%s\n"), *Result.Name,
				Result.bOk ? TEXT("true") : TEXT("false"), Result.MicrosPerCharacter, Index + 1 < Results.Num() ? TEXT(",") : TEXT(""));
		}
		Json += TEXT("  ]\n}\n");
		FFileHelper::SaveStringToFile(Json, *(FPaths::ProjectSavedDir() / TEXT("AniMantis/perf.json")));
		for (const FResult& Result : Results)
		{
			ASSERT_THAT(IsTrue(Result.bOk, Result.Name));
		}
	}

	/**
	 * 128 NPCs on ABP_Unarmed spawned as a wave and adopted onto a graph that
	 * reads owner.* members; then rescans with every pawn adopted; then the wave dies, GC runs and a second wave comes.
	 * Prints "BENCH:" lines (game thread, editor build, synchronous): adoption per NPC (cold first one apart), one
	 * rescan, and the per-frame update of the crowd.
	 */
	/**
	 * What a wrapped skeletal control costs. Each AniMantis skeletal control converts the local pose to component
	 * space and back around its stock node (an AnimBlueprint chains them in one conversion). A sequence alone against the
	 * same sequence under 16 chained modify_bone (additive, a small turn of 16 different bones): the per-control cost is
	 * the most a fused chain could save, conversions included. Logs only.
	 */
	TEST_METHOD(ChainedSkeletalControlCost)
	{
		if (!HasMannequin())
		{
			AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project"));
			return;
		}
		const TCHAR* Bones[] = {TEXT("spine_01"), TEXT("spine_02"), TEXT("spine_03"), TEXT("spine_04"), TEXT("spine_05"), TEXT("neck_01"), TEXT("head"),
			TEXT("clavicle_l"), TEXT("upperarm_l"), TEXT("lowerarm_l"), TEXT("clavicle_r"), TEXT("upperarm_r"), TEXT("lowerarm_r"), TEXT("thigh_l"), TEXT("thigh_r"), TEXT("calf_l")};
		constexpr int32 Chain = UE_ARRAY_COUNT(Bones);
		FString Nodes;
		for (int32 At = 0; At < Chain; ++At)
		{
			Nodes += FString::Printf(TEXT("    <modify_bone id=\"M%d\" source=\"%s\" bone=\"%s\" rotation=\"0 0 1\"/>\n"), At, At + 1 < Chain ? *FString::Printf(TEXT("M%d"), At + 1) : TEXT("IdleP"), Bones[At]);
		}
		const FString Plain = WriteGraph(TEXT("perf_chain_none"), TEXT("<animantis version=\"2\">\n") + UnarmedResources()
			+ TEXT("  <graph output=\"IdleP\">\n    <sequence id=\"IdleP\" asset=\"Idle\"/>\n  </graph>\n</animantis>\n"));
		const FString Chained = WriteGraph(TEXT("perf_chain_16"), TEXT("<animantis version=\"2\">\n") + UnarmedResources()
			+ TEXT("  <graph output=\"M0\">\n") + Nodes + TEXT("    <sequence id=\"IdleP\" asset=\"Idle\"/>\n  </graph>\n</animantis>\n"));
		auto Time = [this](const FString& Path)
		{
			TArray<ACharacter*> Characters;
			bool bOk = true;
			for (int32 Index = 0; Index < CrowdSize; ++Index)
			{
				ACharacter& Character = SpawnManny(Spawner);
				Character.SetActorLocation(FVector(Index * 150.0, 0.0, 0.0));
				bOk &= AddComponent(Character).UseGraphFile(*Character.GetMesh(), Path);
				Characters.Add(&Character);
			}
			const double Us = bOk ? Measure(Characters) : -1.0;
			for (ACharacter* Character : Characters)
			{
				Character->Destroy();
			}
			return Us;
		};
		IConsoleVariable* Fuse = IConsoleManager::Get().FindConsoleVariable(TEXT("AniMantis.FuseControls"));
		ASSERT_THAT(IsTrue(Fuse != nullptr));
		const int32 Was = Fuse->GetInt();
		ON_SCOPE_EXIT { Fuse->Set(Was, ECVF_SetByCode); };
		const double None = Time(Plain);
		Fuse->Set(0, ECVF_SetByCode);
		const double Apart = Time(Chained);
		Fuse->Set(1, ECVF_SetByCode);
		const double With = Time(Chained);
		ASSERT_THAT(IsTrue(None > 0.0 && With > 0.0 && Apart > 0.0, TEXT("a graph did not activate")));
		const FString Line = FString::Printf(TEXT("CHAIN sequence %.2f us/character/frame; under %d modify_bone: each wrapped %.2f (%.2f us a control), chained in component space %.2f (%.2f us a control)"),
			None, Chain, Apart, (Apart - None) / Chain, With, (With - None) / Chain);
		AddInfo(Line);
		UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
	}

	/**
	 * The compile caches per call. A graph file that does not compile (each activation or LinkLayer of it, each
	 * frame with a bridge that retries); a graph asset's text (36 KB, a large production graph) as a cooked build reads it.
	 * Microseconds per call; logs only.
	 */
	TEST_METHOD(CompileCacheCostPerCall)
	{
		constexpr int32 Calls = 200;
		const FString Broken = WriteGraph(TEXT("perf_broken"), TEXT("<animantis version=\"2\">\n  <graph output=\"Nope\"/>\n</animantis>\n"));
		FAniMantisDiagnosticList Out;
		double Start = FPlatformTime::Seconds();
		for (int32 Call = 0; Call < Calls; ++Call)
		{
			AniMantisCompiler::CompileFileCached(Broken, Out);
		}
		const double BrokenUs = (FPlatformTime::Seconds() - Start) * 1e6 / Calls;
		ASSERT_THAT(IsTrue(Out.HasErrors(), TEXT("the broken graph compiled")));

		FString Nodes;
		for (int32 At = 0; At < 60; ++At)
		{
			Nodes += FString::Printf(TEXT("    <blend2 id=\"B%d\" a=\"S%d\" b=\"B%d\" alpha=\"0.5\"/>\n    <sequence id=\"S%d\" asset=\"Idle\"/>\n"), At, At, At + 1, At);
		}
		Nodes += TEXT("    <sequence id=\"B60\" asset=\"Idle\"/>\n");
		// Comments up to a large graph's size (the node limit is 128): the cost is in the text, not the nodes.
		while (Nodes.Len() < 36 * 1024)
		{
			Nodes += TEXT("    <!-- padding to a real graph's length: notes, the way a large graph documents its nodes. -->\n");
		}
		UAniMantisGraphAsset* Asset = NewObject<UAniMantisGraphAsset>(GetTransientPackage(), TEXT("AniMantisPerfGraphAsset"));
		Asset->Source = TEXT("<animantis version=\"2\">\n") + UnarmedResources() + TEXT("  <graph output=\"B0\">\n") + Nodes + TEXT("  </graph>\n</animantis>\n");
		const FString AssetPath = Asset->GetPathName();
		ASSERT_THAT(IsTrue(UAniMantisGraphAsset::CompileCached(AssetPath, Out).IsValid(), Out.Items.Num() ? *Out.Items[0].ToString() : TEXT("no diagnostics")));
		Start = FPlatformTime::Seconds();
		for (int32 Call = 0; Call < Calls; ++Call)
		{
			UAniMantisGraphAsset::CompileCached(AssetPath, Out);
		}
		const double AssetUs = (FPlatformTime::Seconds() - Start) * 1e6 / Calls;
		AddInfo(FString::Printf(TEXT("COMPILECACHE broken file %.1f us a call; graph asset (%d KB of text) %.1f us a call"), BrokenUs, Asset->Source.Len() / 1024, AssetUs));
		UE_LOG(LogTemp, Display, TEXT("COMPILECACHE broken file %.1f us a call; graph asset (%d KB of text) %.1f us a call"), BrokenUs, Asset->Source.Len() / 1024, AssetUs);
	}

	TEST_METHOD(SpawnWaveAdoptionAndRescan)
	{
		ANIMANTIS_NEEDS_TEMPLATE_PORT();
		if (!HasMannequin())
		{
			AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project"));
			return;
		}
		UClass* Unarmed = LoadClass<UAnimInstance>(nullptr, UnarmedBlueprint);
		if (!Unarmed)
		{
			AddInfo(TEXT("skipped: no ABP_Unarmed"));
			return;
		}
		constexpr int32 Wave = 128;
		UAniMantisSettings* Settings = GetMutableDefault<UAniMantisSettings>();
		const TArray<FAniMantisAdoptionRule> Saved = Settings->Adoptions;
		FAniMantisAdoptionRule Rule;
		Rule.AnimClass = Unarmed;
		Rule.Graph = WriteGraph(TEXT("perf_wave"), UnarmedGraph().Replace(TEXT("  <inputs>\n"),
			TEXT("  <inputs>\n    <float id=\"Jumps\" source=\"owner.JumpMaxCount\"/>\n    <bool id=\"CanJump\" source=\"owner.CanJump\"/>\n    <float id=\"Walk\" source=\"owner.CharacterMovement.MaxWalkSpeed\"/>\n")));
		Settings->Adoptions = {Rule};
		UAniMantisAdoptionSubsystem* Subsystem = Spawner.GetWorld().GetSubsystem<UAniMantisAdoptionSubsystem>();
		ASSERT_THAT(IsNotNull(Subsystem));
		AniMantisCompiler::ClearCache();

		auto SpawnWave = [this, Unarmed](TArray<ACharacter*>& Out)
		{
			for (int32 Index = 0; Index < Wave; ++Index)
			{
				ACharacter& Character = SpawnManny(Spawner, Unarmed);
				Character.SetActorLocation(FVector((Index % 16) * 150.0, (Index / 16) * 150.0, 0.0));
				Out.Add(&Character);
			}
		};
		auto AdoptWave = [Subsystem](const TArray<ACharacter*>& Characters, double& OutFirstMs, double& OutRestUs, int32& OutAdopted)
		{
			OutAdopted = 0;
			const double Start = FPlatformTime::Seconds();
			OutAdopted += Subsystem->AdoptActor(*Characters[0]);
			const double First = FPlatformTime::Seconds();
			for (int32 Index = 1; Index < Characters.Num(); ++Index)
			{
				OutAdopted += Subsystem->AdoptActor(*Characters[Index]);
			}
			OutFirstMs = (First - Start) * 1.0e3;
			OutRestUs = (FPlatformTime::Seconds() - First) * 1.0e6 / FMath::Max(1, Characters.Num() - 1);
		};

		TArray<ACharacter*> Characters;
		SpawnWave(Characters);
		double FirstMs = 0.0, RestUs = 0.0;
		int32 Adopted = 0;
		AdoptWave(Characters, FirstMs, RestUs, Adopted);
		AddInfo(FString::Printf(TEXT("BENCH: wave 1 adoption: first NPC %.2f ms (compile + resolve), then %.1f us per NPC (%d adopted)"), FirstMs, RestUs, Adopted));
		const int32 FirstWaveAdopted = Adopted;

		// Rescans with the whole wave adopted (the subsystem rescans every 0.25 s of ticking).
		constexpr int32 Rescans = 20;
		double Start = FPlatformTime::Seconds();
		for (int32 Index = 0; Index < Rescans; ++Index)
		{
			Subsystem->Tick(0.3f);
		}
		const double RescanUs = (FPlatformTime::Seconds() - Start) * 1.0e6 / Rescans;
		AddInfo(FString::Printf(TEXT("BENCH: rescan tick with %d adopted pawns: %.1f us"), Wave, RescanUs));

		// The crowd's frame (update + evaluation, synchronous), owner.* inputs included.
		for (ACharacter* Character : Characters)
		{
			Step(*Character, 2);
		}
		constexpr int32 Frames = 20;
		Start = FPlatformTime::Seconds();
		for (int32 Frame = 0; Frame < Frames; ++Frame)
		{
			for (ACharacter* Character : Characters)
			{
				Step(*Character, 1);
			}
		}
		const double FrameUs = (FPlatformTime::Seconds() - Start) * 1.0e6 / (Frames * Wave);
		AddInfo(FString::Printf(TEXT("BENCH: crowd frame: %.1f us per NPC (update + evaluation)"), FrameUs));

		// The wave dies; GC; the next wave.
		Subsystem->ReleaseAll();
		for (ACharacter* Character : Characters)
		{
			Character->Destroy();
		}
		Characters.Reset();
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS, true);
		SpawnWave(Characters);
		AdoptWave(Characters, FirstMs, RestUs, Adopted);
		AddInfo(FString::Printf(TEXT("BENCH: wave 2 after GC: first NPC %.2f ms, then %.1f us per NPC (%d adopted)"), FirstMs, RestUs, Adopted));
		Subsystem->ReleaseAll();
		Settings->Adoptions = Saved;
		ASSERT_THAT(AreEqual(Wave, FirstWaveAdopted));
		ASSERT_THAT(AreEqual(Wave, Adopted));
	}
};
#endif
