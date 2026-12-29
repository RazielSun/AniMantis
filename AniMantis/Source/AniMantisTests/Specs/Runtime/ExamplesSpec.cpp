// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "CQTest.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/FileManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Support/AniMantisCompileTestUtils.h"
#include "Support/AniMantisRuntimeTestUtils.h"

/*
 * The graphs under docs/examples: each compiles without a diagnostic (no content needed), and locomotion.xml, the one
 * the repository README shows, runs on the template mannequin: it stands, moves when the pawn moves, stands again.
 */
namespace FAniMantisExamplesSpecPrivate
{
	using namespace AniMantisRuntimeTest;

	FString ExamplesDir()
	{
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("AniMantis"));
		return Plugin.IsValid() ? Plugin->GetBaseDir() / TEXT("docs/examples") : FString();
	}

	void SetMotion(ACharacter& Character, const FVector& Velocity)
	{
		UCharacterMovementComponent* Movement = Character.GetCharacterMovement();
		Movement->SetMovementMode(MOVE_Walking);
		Movement->Velocity = Velocity;
		FProperty* Acceleration = UCharacterMovementComponent::StaticClass()->FindPropertyByName(TEXT("Acceleration"));
		*Acceleration->ContainerPtrToValuePtr<FVector>(Movement) = Velocity.GetSafeNormal() * 1000.0;
	}
}

using namespace FAniMantisExamplesSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisExamplesSpec, "AniMantis.Runtime.Examples",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;

	TEST_METHOD(EveryExampleCompilesClean)
	{
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *(ExamplesDir() / TEXT("*.xml")), true, false);
		Files.Sort();
		ASSERT_THAT(IsTrue(Files.Contains(TEXT("locomotion.xml")), *FString::Printf(TEXT("examples in '%s'"), *ExamplesDir())));
		for (const FString& File : Files)
		{
			FString Text;
			ASSERT_THAT(IsTrue(FFileHelper::LoadFileToString(Text, *(ExamplesDir() / File)), *File));
			FAniMantisDiagnosticList Out;
			const FAniMantisDefinitionPtr Definition = AniMantisCompiler::CompileString(TEXT("Content/AniMantis/") + File, Text, Out);
			FString All;
			for (const FAniMantisDiagnostic& Item : Out.Items) All += Item.ToString() + TEXT("; ");
			ASSERT_THAT(IsTrue(Definition.IsValid() && Out.Items.IsEmpty(), *FString::Printf(TEXT("%s: %s"), *File, *All)));
		}
		AddInfo(FString::Printf(TEXT("%d examples compile"), Files.Num()));
	}

	TEST_METHOD(LocomotionStandsMovesAndStands)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		ANIMANTIS_NEEDS_PLUGIN_IN_PROJECT();
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), AniMantisTest::PluginFile(TEXT("docs/examples/locomotion.xml"))); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		Step(Character, 5);
		ASSERT_THAT(AreEqual(FName(TEXT("Stand")), Component.GetCurrentState(TEXT("Feet"))));
		SetMotion(Character, FVector(300.0, 0.0, 0.0));
		Step(Character, 15);
		ASSERT_THAT(AreEqual(FName(TEXT("Go")), Component.GetCurrentState(TEXT("Feet"))));
		SetMotion(Character, FVector::ZeroVector);
		Step(Character, 15);
		ASSERT_THAT(AreEqual(FName(TEXT("Stand")), Component.GetCurrentState(TEXT("Feet"))));
	}
};
#endif
