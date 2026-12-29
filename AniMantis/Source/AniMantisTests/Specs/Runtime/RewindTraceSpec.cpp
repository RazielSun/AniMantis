// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "AniMantisRuntimeSnapshot.h"
#include "CQTest.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "ObjectPropertyTrace.h"
#include "PoseSearch/PoseSearchDatabase.h"
#include "Support/AniMantisRuntimeTestUtils.h"
#include "Trace/Trace.h"
#include "Trace/Detail/Channel.h"

/*
 * M11: what the Rewind Debugger records of an AniMantis graph. A Rewind Debugger recording turns on the trace channels
 * Object, ObjectProperties, Frame, Animation and PoseSearch; the engine then traces the properties of registered
 * objects every frame. AniMantis registers its components (AniMantis.RewindTrace) and fills their RewindTrace property
 * (machines, matchers: database, clip, time, cost; inputs; node weights) after each update while that is on.
 *
 * Automated here: with those channels on (no trace session needed to switch them), the component is registered and its
 * RewindTrace follows the graph; with them off nothing is written; the stock trace paths (anim graph, Pose Search's
 * motion matching state) run for an AniMantis instance without errors. Not automated: the Rewind Debugger UI itself
 * (see docs/xml_v2.md, Rewind Debugger, for the manual check).
 */
namespace FAniMantisRewindTraceSpecPrivate
{
	using namespace AniMantisRuntimeTest;

	const TCHAR* const Channels[] = {TEXT("Object"), TEXT("ObjectProperties"), TEXT("Frame"), TEXT("Animation"), TEXT("PoseSearch")};

	bool ChannelOn(const TCHAR* Name)
	{
		const UE::Trace::FChannel* Channel = UE::Trace::FindChannel(Name);
		return Channel && Channel->IsEnabled();
	}
}

using namespace FAniMantisRewindTraceSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisRewindTraceSpec, "AniMantis.Runtime.RewindTrace",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;
	TArray<TPair<const TCHAR*, bool>> Restore;

	AFTER_EACH()
	{
		for (const TPair<const TCHAR*, bool>& Channel : Restore)
		{
			UE::Trace::ToggleChannel(Channel.Key, Channel.Value);
		}
		Restore.Reset();
	}

	TEST_METHOD(GraphStateReachesTheTracedComponentOnlyWhileRecording)
	{
#if !OBJECT_PROPERTY_TRACE_ENABLED
		AddInfo(TEXT("skipped: object property trace is compiled out of this build"));
#else
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
#if WITH_EDITOR
		FString Why;
		UPoseSearchDatabase* Database = MakeJogDatabase(TEXT("Rewind"), Why);
		ASSERT_THAT(IsNotNull(Database, Why));
		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const FString Xml = FString::Printf(TEXT(R"(<animantis version="2">
  <inputs>
    <bool id="Moving" source="pawn.should_move"/>
    <float id="Speed" source="pawn.ground_speed"/>
  </inputs>
  <resources>
    <sequence id="Idle" path="%s/Unarmed/MM_Idle.MM_Idle"/>
    <pose_database id="Loco" path="%s"/>
  </resources>
  <graph output="Main">
    <state_machine id="Main" entry="Still">
      <state id="Still" pose="IdleP"/>
      <state id="Walk" pose="MM"/>
      <transition from="Still" to="Walk" when="Moving" blend="0.1"/>
      <transition from="Walk" to="Still" when="not Moving" blend="0.1"/>
    </state_machine>
    <sequence id="IdleP" asset="Idle"/>
    <motion_matching id="MM" database="Loco"/>
  </graph>
</animantis>
)"), Anims, *Database->GetPathName());
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(TEXT("rewind_trace"), Xml)); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }

		// Not recording: nothing is written or registered.
		for (const TCHAR* Channel : Channels)
		{
			Restore.Add({Channel, ChannelOn(Channel)});
			UE::Trace::ToggleChannel(Channel, false);
		}
		Step(Character, 5);
		ASSERT_THAT(IsTrue(Component.RewindTrace.UpdateSerial == 0 && Component.RewindTrace.Machines.IsEmpty(), TEXT("no trace while the channels are off")));
		ASSERT_THAT(IsFalse(FObjectPropertyTrace::IsObjectRegistered(&Component)));

		// Recording (the channels a Rewind Debugger recording turns on).
		for (const TCHAR* Channel : Channels)
		{
			UE::Trace::ToggleChannel(Channel, true);
		}
		if (!FObjectPropertyTrace::IsEnabled())
		{
			AddInfo(TEXT("skipped: the ObjectProperties trace channel cannot be switched on in this process"));
			return;
		}
		Step(Character, 10);
		ASSERT_THAT(IsTrue(FObjectPropertyTrace::IsObjectRegistered(&Component), TEXT("AniMantis.RewindTrace registers the component")));
		const FAniMantisTrace& Still = Component.RewindTrace;
		ASSERT_THAT(IsTrue(Still.UpdateSerial > 0 && Still.Machines.Num() == 1));
		ASSERT_THAT(IsTrue(Still.Machines[0].Machine == TEXT("Main") && Still.Machines[0].State == TEXT("Still"), *Still.Machines[0].State.ToString()));
		ASSERT_THAT(IsTrue(Still.Inputs.Contains(TEXT("Speed")) && Still.Inputs.Contains(TEXT("Moving")), TEXT("inputs by id")));
		ASSERT_THAT(IsTrue(Still.NodeWeights.Contains(TEXT("IdleP")) && FMath::IsNearlyEqual(Still.NodeWeights[TEXT("IdleP")], 1.f, 0.01f), TEXT("node weights by id")));
		ASSERT_THAT(IsTrue(Still.Matches.Num() == 1 && Still.Matches[0].Node == TEXT("MM")));

		UCharacterMovementComponent* Movement = Character.GetCharacterMovement();
		Movement->SetMovementMode(MOVE_Walking);
		Movement->Velocity = FVector(400.0, 0.0, 0.0);
		FProperty* AccelerationProperty = UCharacterMovementComponent::StaticClass()->FindPropertyByName(TEXT("Acceleration"));
		ASSERT_THAT(IsNotNull(AccelerationProperty));
		*AccelerationProperty->ContainerPtrToValuePtr<FVector>(Movement) = FVector(1000.0, 0.0, 0.0);
		Step(Character, 20);
		const FAniMantisTrace& Moving = Component.RewindTrace;
		ASSERT_THAT(IsTrue(Moving.Machines[0].State == TEXT("Walk"), *Moving.Machines[0].State.ToString()));
		const FAniMantisTraceMatch& Match = Moving.Matches[0];
		AddInfo(FString::Printf(TEXT("traced: Main=%s (%.2f s), MM plays %s at %.2f s from %s, cost %.3f, Speed %.0f, MM weight %.2f"),
			*Moving.Machines[0].State.ToString(), Moving.Machines[0].StateTime, *Match.Clip.ToString(), Match.Time, *Match.Database.ToString(), Match.Cost,
			Moving.Inputs.FindRef(TEXT("Speed")), Moving.NodeWeights.FindRef(TEXT("MM"))));
		ASSERT_THAT(IsTrue(Match.Clip.ToString().Contains(TEXT("Jog")) && Match.Database == Database->GetFName() && Match.Cost >= 0.f, TEXT("database, clip and cost of the matcher")));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Moving.Inputs.FindRef(TEXT("Speed")), 400.f, 1.f) && Moving.NodeWeights.FindRef(TEXT("MM")) > 0.99f));
		const int64 Serial = Moving.UpdateSerial;

		// Recording stopped: the trace stays as it was.
		for (const TCHAR* Channel : Channels)
		{
			UE::Trace::ToggleChannel(Channel, false);
		}
		Step(Character, 3);
		ASSERT_THAT(IsTrue(Component.RewindTrace.UpdateSerial == Serial, TEXT("nothing is written once the recording stops")));
		FObjectPropertyTrace::UnregisterObject(&Component);
#else
		AddInfo(TEXT("skipped: pose search databases are built in the editor"));
#endif
#endif
	}
};
#endif
