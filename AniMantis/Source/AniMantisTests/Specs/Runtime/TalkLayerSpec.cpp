// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "AniMantisAnimInstance.h"
#include "Animation/AnimSequenceBase.h"
#include "CQTest.h"
#include "Support/AniMantisCompileTestUtils.h"
#include "Support/AniMantisRuntimeTestUtils.h"
#include "UObject/UnrealType.h"

/*
 * M6: the host-input API other plugins use (UAniMantisAnimInstance::SetHostFloat / SetHostBool / SetHostVector, also
 * by name through reflection) driving the docs/examples/talk_layer.xml layer over a walk: the head turns towards
 * talk.look_target within the look_at limit, and an upper-body gesture leaves the feet where the walk puts them.
 */
namespace FAniMantisTalkLayerSpecPrivate
{
	using namespace AniMantisRuntimeTest;

	constexpr float Dt = 1.f / 30.f;
	/** talk_layer.xml's look_at limit. */
	constexpr float Limit = 70.f;
	FString ExamplePath() { return AniMantisTest::PluginFile(TEXT("docs/examples/talk_layer.xml")); }

	FString HostGraph()
	{
		return FString::Printf(TEXT(R"(<animantis version="2">
  <inputs>
    <bool id="talk.speaking" source="host"/>
    <float id="talk.gesture_alpha" source="host" rise="0.15" fall="0.4"/>
    <vector id="talk.look_target" source="host"/>
  </inputs>
  <resources>
    <sequence id="Walk" path="%s/Unarmed/Walk/MF_Unarmed_Walk_Fwd.MF_Unarmed_Walk_Fwd"/>
    <layer_graph id="Talk" path="%s"/>
  </resources>
  <graph output="Talk">
    <layer id="Talk" graph="Talk" source="WalkP"/>
    <sequence id="WalkP" asset="Walk"/>
  </graph>
</animantis>
)"), Anims, *ExamplePath());
	}

	FTransform ComponentBone(const ACharacter& Character, const TCHAR* Bone)
	{
		const USkeletalMeshComponent* Mesh = Character.GetMesh();
		return Mesh->GetBoneTransform(Mesh->GetBoneIndex(Bone), FTransform::Identity);
	}

	float Degrees(const FQuat& A, const FQuat& B)
	{
		return FMath::RadiansToDegrees(static_cast<float>(A.AngularDistance(B)));
	}

	/** Calls UAniMantisAnimInstance::SetHostFloat by name, as a plugin without a module dependency on AniMantis would. */
	bool SetHostFloatByName(UAnimInstance& Instance, const FName Id, const float Value)
	{
		UFunction* Function = Instance.FindFunction(TEXT("SetHostFloat"));
		if (!Function)
		{
			return false;
		}
		uint8* Params = static_cast<uint8*>(FMemory_Alloca_Aligned(Function->ParmsSize, Function->GetMinAlignment()));
		FMemory::Memzero(Params, Function->ParmsSize);
		const FNameProperty* IdProperty = CastField<FNameProperty>(Function->FindPropertyByName(TEXT("Id")));
		const FFloatProperty* ValueProperty = CastField<FFloatProperty>(Function->FindPropertyByName(TEXT("Value")));
		const FBoolProperty* Result = CastField<FBoolProperty>(Function->GetReturnProperty());
		if (!IdProperty || !ValueProperty || !Result)
		{
			return false;
		}
		IdProperty->SetPropertyValue_InContainer(Params, Id);
		ValueProperty->SetPropertyValue_InContainer(Params, Value);
		Instance.ProcessEvent(Function, Params);
		return Result->GetPropertyValue_InContainer(Params);
	}
}

using namespace FAniMantisTalkLayerSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisTalkLayerSpec, "AniMantis.Runtime.TalkLayer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;

	TEST_METHOD(HostApiTurnsTheHeadAndAGestureKeepsTheFeet)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		ANIMANTIS_NEEDS_PLUGIN_IN_PROJECT();
		UAnimSequenceBase* Gesture = LoadObject<UAnimSequenceBase>(nullptr, *FString::Printf(TEXT("%s/Unarmed/Attack/MM_Attack_01.MM_Attack_01"), Anims));
		ASSERT_THAT(IsNotNull(Gesture));

		// A talks, B is the same walk without the talk inputs; both step together, so B is A's reference pose.
		const FString Path = WriteGraph(TEXT("talk_host"), HostGraph());
		ACharacter& A = SpawnManny(Spawner);
		ACharacter& B = SpawnManny(Spawner);
		B.SetActorLocation(A.GetActorLocation() + FVector(0.0, 400.0, 0.0));
		UAniMantisGraphComponent& ComponentA = AddComponent(A);
		UAniMantisGraphComponent& ComponentB = AddComponent(B);
		{ const bool bActivated = ComponentA.UseGraphFile(*A.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(ComponentA))); }
		{ const bool bActivated = ComponentB.UseGraphFile(*B.GetMesh(), Path); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(ComponentB))); }
		UAniMantisAnimInstance* Talker = Cast<UAniMantisAnimInstance>(A.GetMesh()->GetAnimInstance());
		ASSERT_THAT(IsNotNull(Talker));
		ASSERT_THAT(IsTrue(Talker->GetGraphComponent() == &ComponentA, TEXT("the instance knows its component")));
		ASSERT_THAT(IsTrue(Talker->HasHostInput(TEXT("talk.look_target")) && Talker->HasHostInput(TEXT("talk.speaking")) && !Talker->HasHostInput(TEXT("talk.nope"))));
		ASSERT_THAT(IsFalse(Talker->SetHostFloat(TEXT("talk.nope"), 1.f), TEXT("an unknown id is a quiet false")));
		ASSERT_THAT(IsFalse(Talker->SetHostVector(TEXT("talk.gesture_alpha"), FVector::OneVector), TEXT("a float is not a vector")));
		auto StepBoth = [&A, &B](const int32 Frames)
		{
			for (int32 Frame = 0; Frame < Frames; ++Frame)
			{
				Step(A, 1, Dt);
				Step(B, 1, Dt);
			}
		};
		StepBoth(2);

		// Look: targets 30 degrees left, 90 left and 90 right of A's facing, 3 m from the head.
		const FVector Head = A.GetMesh()->GetBoneLocation(TEXT("head"));
		const FVector Forward = A.GetActorForwardVector();
		const FVector Right = A.GetActorRightVector();
		auto LookAngle = [&](const float Yaw, FQuat& OutHead)
		{
			const FVector Direction = Forward * FMath::Cos(FMath::DegreesToRadians(Yaw)) + Right * FMath::Sin(FMath::DegreesToRadians(Yaw));
			Talker->SetHostVector(TEXT("talk.look_target"), Head + Direction * 300.0);
			StepBoth(20);
			OutHead = ComponentBone(A, TEXT("head")).GetRotation();
			return Degrees(OutHead, ComponentBone(B, TEXT("head")).GetRotation());
		};
		ASSERT_THAT(IsTrue(Talker->SetHostBool(TEXT("talk.speaking"), true)));
		FQuat Near, Left, RightHead;
		const float NearAngle = LookAngle(-30.f, Near);
		const float LeftAngle = LookAngle(-90.f, Left);
		const float RightAngle = LookAngle(90.f, RightHead);
		const float Across = Degrees(Left, RightHead);
		AddInfo(FString::Printf(TEXT("head turn against the silent walker: %.1f deg for a target 30 deg left, %.1f for 90 left, %.1f for 90 right (limit %.0f); left to right %.1f"),
			NearAngle, LeftAngle, RightAngle, Limit, Across));
		ASSERT_THAT(IsTrue(NearAngle > 18.f && NearAngle < 42.f, TEXT("a target inside the limit: the head follows it")));
		ASSERT_THAT(IsTrue(LeftAngle > NearAngle + 15.f && LeftAngle <= Limit + 5.f, TEXT("a target beyond the limit: the head stops at the limit")));
		ASSERT_THAT(IsTrue(RightAngle <= Limit + 5.f && Across > 90.f, TEXT("the head turns to the target's side")));

		// Gesture: an upper-body montage on A only, its alpha set by name (reflection), feet compared with B.
		ASSERT_THAT(IsTrue(Talker->PlaySlotAnimationAsDynamicMontage(Gesture, TEXT("UpperBody"), 0.1f, 0.1f) != nullptr));
		ASSERT_THAT(IsTrue(SetHostFloatByName(*Talker, TEXT("talk.gesture_alpha"), 1.f), TEXT("SetHostFloat by name")));
		ASSERT_THAT(IsFalse(SetHostFloatByName(*Talker, TEXT("talk.nope"), 1.f)));
		double TravelA = 0.0;
		double TravelB = 0.0;
		double FeetApart = 0.0;
		double HandsApart = 0.0;
		FVector LastA[2] = {ComponentBone(A, TEXT("foot_l")).GetLocation(), ComponentBone(A, TEXT("foot_r")).GetLocation()};
		FVector LastB[2] = {ComponentBone(B, TEXT("foot_l")).GetLocation(), ComponentBone(B, TEXT("foot_r")).GetLocation()};
		for (int32 Frame = 0; Frame < 30; ++Frame)
		{
			StepBoth(1);
			const TCHAR* Feet[2] = {TEXT("foot_l"), TEXT("foot_r")};
			for (int32 Foot = 0; Foot < 2; ++Foot)
			{
				const FVector NowA = ComponentBone(A, Feet[Foot]).GetLocation();
				const FVector NowB = ComponentBone(B, Feet[Foot]).GetLocation();
				TravelA += FVector::Dist(NowA, LastA[Foot]);
				TravelB += FVector::Dist(NowB, LastB[Foot]);
				FeetApart = FMath::Max(FeetApart, FVector::Dist(NowA, NowB));
				LastA[Foot] = NowA;
				LastB[Foot] = NowB;
			}
			HandsApart = FMath::Max(HandsApart, FVector::Dist(ComponentBone(A, TEXT("hand_r")).GetLocation(), ComponentBone(B, TEXT("hand_r")).GetLocation()));
		}
		AddInfo(FString::Printf(TEXT("gesture: right hand up to %.1f cm off the walker's; feet travel %.1f cm (talker) vs %.1f cm (walker), feet at most %.2f cm apart"),
			HandsApart, TravelA, TravelB, FeetApart));
		ASSERT_THAT(IsTrue(HandsApart > 5.0, TEXT("the gesture shows on the upper body")));
		ASSERT_THAT(IsTrue(TravelB > 1.0 && FMath::Abs(TravelA - TravelB) <= 0.1 * TravelB, TEXT("foot travel within 10% of the walk without a gesture")));
		ASSERT_THAT(IsTrue(FeetApart < 1.0, TEXT("the gesture leaves the legs to the walk")));
	}
};
#endif
