// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "AniMantisGraphComponent.h"
#include "AniMantisPoseSearch.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "UObject/Package.h"
#include "Components/ActorTestSpawner.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/Character.h"
#include "HAL/FileManager.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"

/**
 * Runtime specs run on the UE5 template mannequin (/Game/Characters/Mannequins), present in every template host.
 * Without it they report "skipped" and pass, so the plugin stays testable in an empty project.
 */
namespace AniMantisRuntimeTest
{
	inline const TCHAR* Manny = TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple");
	inline const TCHAR* Anims = TEXT("/Game/Characters/Mannequins/Anims");
	inline const TCHAR* UnarmedBlueprint = TEXT("/Game/Characters/Mannequins/Anims/Unarmed/ABP_Unarmed.ABP_Unarmed_C");

	inline bool HasMannequin()
	{
		return FPackageName::DoesPackageExist(TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple"));
	}

	/** Resources block most specs share. */
	inline FString UnarmedResources()
	{
		return FString::Printf(TEXT(R"(  <resources>
    <sequence id="Idle" path="%s/Unarmed/MM_Idle.MM_Idle"/>
    <blendspace id="WalkRun" path="%s/Unarmed/BS_Idle_Walk_Run.BS_Idle_Walk_Run"/>
    <sequence id="Jump" path="%s/Unarmed/Jump/MM_Jump.MM_Jump"/>
    <sequence id="Fall" path="%s/Unarmed/Jump/MM_Fall_Loop.MM_Fall_Loop"/>
    <sequence id="Land" path="%s/Unarmed/Jump/MM_Land.MM_Land"/>
    <control_rig id="FootIK" path="/Game/Characters/Mannequins/Rigs/CR_Mannequin_FootIK.CR_Mannequin_FootIK_C"/>
  </resources>
)"), Anims, Anims, Anims, Anims, Anims);
	}

	/**
	 * A port of the template ABP_Unarmed (locomotion machine cached as a state of the jump machine, the default slot,
	 * foot IK), read from <dir>/AniMantis/Tests/unarmed_port.xml where <dir> is `TemplatePortsDir` (project-relative) in
	 * the `[AniMantisTests]` section of the project's DefaultEngine.ini; empty without it. A port of an engine template
	 * AnimBlueprint is derived from Epic content, so it is not part of the plugin: the specs that need it skip themselves
	 * (ANIMANTIS_NEEDS_TEMPLATE_PORT) in a project that has none.
	 */
	inline FString UnarmedGraph()
	{
		FString Dir, Text;
		if (GConfig && GConfig->GetString(TEXT("AniMantisTests"), TEXT("TemplatePortsDir"), Dir, GEngineIni) && !Dir.IsEmpty())
		{
			FFileHelper::LoadFileToString(Text, *FPaths::ConvertRelativePathToFull(FPaths::ProjectDir(), Dir / TEXT("AniMantis/Tests/unarmed_port.xml")));
		}
		return Text;
	}

	/** Ends a spec that runs the template port (UnarmedGraph) when the project has none; says so in the log. */
#define ANIMANTIS_NEEDS_TEMPLATE_PORT() \
	if (AniMantisRuntimeTest::UnarmedGraph().IsEmpty()) { AddInfo(TEXT("skipped: no port of the template ABP_Unarmed in this project ([AniMantisTests] TemplatePortsDir)")); return; }

	/** An asset the command line names (`<Option><object path>`), else null: for clips the template content has not. */
	template <typename T>
	T* CommandLineAsset(const FString& Option)
	{
		FString Path;
		return FParse::Value(FCommandLine::Get(), *Option, Path) ? LoadObject<T>(nullptr, *Path) : nullptr;
	}

	/** A clip with a distance curve: Stop, Start or Loop, given by -AniMantisDistance<Kind>=; and the mesh it moves. */
	inline UAnimSequence* DistanceClip(const TCHAR* Kind) { return CommandLineAsset<UAnimSequence>(FString::Printf(TEXT("-AniMantisDistance%s="), Kind)); }
	inline USkeletalMesh* DistanceMesh() { return CommandLineAsset<USkeletalMesh>(TEXT("-AniMantisDistanceMesh=")); }

	/** Writes Saved/AniMantisTests/<Name>.xml and returns its project-relative path. */
	inline FString WriteGraph(const FString& Name, const FString& Xml)
	{
		const FString Relative = FString::Printf(TEXT("Saved/AniMantisTests/%s.xml"), *Name.ToLower());
		FFileHelper::SaveStringToFile(Xml, *(FPaths::ProjectDir() / Relative), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		return Relative;
	}

	inline ACharacter& SpawnManny(FActorTestSpawner& Spawner, UClass* AnimClass = nullptr)
	{
		ACharacter& Character = Spawner.SpawnActor<ACharacter>();
		USkeletalMeshComponent* Mesh = Character.GetMesh();
		Mesh->SetSkeletalMesh(LoadObject<USkeletalMesh>(nullptr, Manny));
		// As in the template character Blueprints: the mannequin faces +Y, the actor +X.
		Mesh->SetRelativeLocationAndRotation(FVector(0.0, 0.0, -90.0), FRotator(0.0, -90.0, 0.0));
		Mesh->bEnableUpdateRateOptimizations = false;
		if (AnimClass)
		{
			Mesh->SetAnimInstanceClass(AnimClass);
		}
		return Character;
	}

	inline UAniMantisGraphComponent& AddComponent(ACharacter& Character)
	{
		UAniMantisGraphComponent* Component = NewObject<UAniMantisGraphComponent>(&Character);
		Component->bActivateOnBeginPlay = false;
		Character.AddInstanceComponent(Component);
		Component->RegisterComponent();
		return *Component;
	}

	/** Synchronous update + evaluation, as the game thread would do without parallel animation. */
	inline void Step(ACharacter& Character, const int32 Frames, const float DeltaTime = 1.f / 30.f)
	{
		USkeletalMeshComponent* Mesh = Character.GetMesh();
		for (int32 Frame = 0; Frame < Frames; ++Frame)
		{
			Mesh->TickAnimation(DeltaTime, true);
			Mesh->RefreshBoneTransforms();
		}
	}

	inline FString DiagnosticsOf(const UAniMantisGraphComponent& Component)
	{
		FString All;
		for (const FAniMantisDiagnostic& Item : Component.GetLastDiagnostics().Items)
		{
			All += Item.ToString() + TEXT("; ");
		}
		return All;
	}

#if WITH_EDITOR
	/** An indexed pose search database over MM_Idle and the unarmed jogs, in unsaved packages /Game/AniMantisTests/
	 *  PSS_<Name>_<guid> / PSD_<Name>_<guid> (not the transient package: the pose search DDC key skips transient objects).
	 *  Null with Why on failure. Editor only. */
	inline UPoseSearchDatabase* MakeJogDatabase(const TCHAR* Name, FString& Why)
	{
		USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SK_Mannequin.SK_Mannequin"));
		const TArray<UAnimationAsset*> Clips = AniMantisPoseSearch::ResolveClips({FString::Printf(TEXT("%s/Unarmed/MM_Idle.MM_Idle"), Anims),
			FString::Printf(TEXT("%s/Unarmed/Jog/MF_Unarmed_Jog_*"), Anims)}, Why);
		if (!Skeleton || Clips.Num() < 5)
		{
			Why += TEXT(" (no mannequin skeleton or jog clips)");
			return nullptr;
		}
		const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits);
		UPackage* SchemaPackage = CreatePackage(*FString::Printf(TEXT("/Game/AniMantisTests/PSS_%s_%s"), Name, *Suffix));
		UPackage* DatabasePackage = CreatePackage(*FString::Printf(TEXT("/Game/AniMantisTests/PSD_%s_%s"), Name, *Suffix));
		UPoseSearchDatabase* Database = AniMantisPoseSearch::MakeDatabase(SchemaPackage, FName(FString::Printf(TEXT("PSS_%s"), Name)), DatabasePackage,
			FName(FString::Printf(TEXT("PSD_%s"), Name)), *Skeleton, Clips, RF_Public, Why);
		if (Database && !AniMantisPoseSearch::BuildIndexNow(*Database))
		{
			Why = TEXT("the pose search index did not build");
			return nullptr;
		}
		return Database;
	}
#endif

	inline FVector BoneLocation(const ACharacter& Character, const TCHAR* Bone)
	{
		const USkeletalMeshComponent* Mesh = Character.GetMesh();
		const int32 Index = Mesh->GetBoneIndex(Bone);
		return Index == INDEX_NONE ? FVector::ZeroVector : Mesh->GetBoneTransform(Index, FTransform::Identity).GetLocation();
	}
}
