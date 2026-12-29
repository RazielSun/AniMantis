// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "Animation/BlendProfile.h"
#include "Animation/Skeleton.h"
#include "CQTest.h"
#include "Compiler/AniMantisCompiler.h"
#include "Support/AniMantisRuntimeTestUtils.h"

/**
 * Skeletal controls: `layered mask=` (an upper / lower split by a blend-mask profile),
 * `hand_ik_retarget` (the IK hand bones follow the FK hands), `alpha_curve` + `alpha_scale_bias` (an alpha from an
 * animation curve) and `modify_bone scale=`.
 */
namespace FAniMantisSkeletalControlsSpecPrivate
{
	using namespace AniMantisRuntimeTest;

	/** Body over the frozen Idle pose (IdleP), and Land (LandP) when Body names it. */
	FString Graph(const FString& Body)
	{
		FString Poses = TEXT("    <sequence id=\"IdleP\" asset=\"Idle\" play_rate=\"0\"/>\n");
		if (Body.Contains(TEXT("LandP")))
		{
			Poses += TEXT("    <sequence id=\"LandP\" asset=\"Land\" play_rate=\"0\"/>\n");
		}
		return TEXT("<animantis version=\"2\">\n") + UnarmedResources() + TEXT("  <graph output=\"Out\">\n") + Body + Poses
			+ TEXT("  </graph>\n</animantis>\n");
	}

	FVector Bone(ACharacter& Who, const TCHAR* Name)
	{
		return Who.GetMesh()->GetSocketTransform(Name, RTS_Component).GetLocation();
	}
}

using namespace FAniMantisSkeletalControlsSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisSkeletalControlsSpec, "AniMantis.Runtime.SkeletalControls",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;

	/** Runs Body on a fresh Manny for a few frames; false (with the diagnostics) when it does not activate. */
	bool Run(ACharacter& Character, const TCHAR* Name, const FString& Body)
	{
		UAniMantisGraphComponent& Component = AddComponent(Character);
		const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), WriteGraph(Name, Graph(Body)));
		if (!bActivated)
		{
			AddError(DiagnosticsOf(Component));
			return false;
		}
		Step(Character, 5);
		return true;
	}

	TEST_METHOD(ABlendMaskLayersTheUpperBodyOnly)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SK_Mannequin.SK_Mannequin"));
		ASSERT_THAT(IsNotNull(Skeleton));
		const FName MaskName(TEXT("AniMantisTestMask"));
		UBlendProfile* Mask = Skeleton->GetBlendProfile(MaskName);
		if (!Mask)
		{
			Mask = Skeleton->CreateNewBlendProfile(MaskName);
		}
		ASSERT_THAT(IsNotNull(Mask));
		Mask->Mode = EBlendProfileMode::BlendMask;
		Mask->SetBoneBlendScale(FName(TEXT("spine_01")), 1.f, true, true);
		ON_SCOPE_EXIT { Skeleton->BlendProfiles.Remove(Mask); };

		ACharacter& Masked = SpawnManny(Spawner);
		ACharacter& Branch = SpawnManny(Spawner);
		ACharacter& Idle = SpawnManny(Spawner);
		ASSERT_THAT(IsTrue(Run(Masked, TEXT("mask"), TEXT("    <layered id=\"Out\" base=\"IdleP\" layer=\"LandP\" mask=\"AniMantisTestMask\"/>\n"))));
		ASSERT_THAT(IsTrue(Run(Branch, TEXT("mask_branch"), TEXT("    <layered id=\"Out\" base=\"IdleP\" layer=\"LandP\" bone=\"spine_01\"/>\n"))));
		ASSERT_THAT(IsTrue(Run(Idle, TEXT("mask_idle"), TEXT("    <layered id=\"Out\" base=\"IdleP\" layer=\"LandP\" bone=\"spine_01\" alpha=\"0\"/>\n"))));
		// A mask weighting spine_01 and everything below it 1 is the branch filter on spine_01.
		const double HandToBranch = FVector::Dist(Bone(Masked, TEXT("hand_r")), Bone(Branch, TEXT("hand_r")));
		const double HandToIdle = FVector::Dist(Bone(Masked, TEXT("hand_r")), Bone(Idle, TEXT("hand_r")));
		const double FootToIdle = FVector::Dist(Bone(Masked, TEXT("foot_l")), Bone(Idle, TEXT("foot_l")));
		AddInfo(FString::Printf(TEXT("masked: hand_r %.3f cm from the spine_01 branch layering, %.2f cm from Idle; foot_l %.3f cm from Idle"),
			HandToBranch, HandToIdle, FootToIdle));
		ASSERT_THAT(IsTrue(HandToIdle > 5.0, TEXT("the upper body takes the layer")));
		ASSERT_THAT(IsTrue(HandToBranch < 0.1, TEXT("the mask layers as the spine_01 branch does")));
		ASSERT_THAT(IsTrue(FootToIdle < 0.1, TEXT("the legs keep the base")));

		FAniMantisDiagnosticList Out;
		AniMantisCompiler::CompileString(TEXT("x.xml"), Graph(TEXT("    <layered id=\"Out\" base=\"IdleP\" layer=\"LandP\" mask=\"M\" bone=\"spine_01\"/>\n")), Out);
		ASSERT_THAT(IsTrue(Out.HasErrors(), TEXT("bone and mask together are an error")));
	}

	TEST_METHOD(HandIKRetargetMovesTheIKBonesByTheFKHands)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		ACharacter& Plain = SpawnManny(Spawner);
		ACharacter& Right = SpawnManny(Spawner);
		ASSERT_THAT(IsTrue(Run(Plain, TEXT("hands_off"), FString(TEXT("    <modify_bone id=\"Moved\" source=\"IdleP\" bone=\"hand_r\" translation=\"0 0 10\" space=\"component\"/>\n")) + TEXT("    <hand_ik_retarget id=\"Out\" source=\"Moved\" fk=\"hand_r hand_l\" ik=\"ik_hand_r ik_hand_l\" move=\"ik_hand_gun\" alpha=\"0\"/>\n"))));
		ASSERT_THAT(IsTrue(Run(Right, TEXT("hands_right"), FString(TEXT("    <modify_bone id=\"Moved\" source=\"IdleP\" bone=\"hand_r\" translation=\"0 0 10\" space=\"component\"/>\n")) + TEXT("    <hand_ik_retarget id=\"Out\" source=\"Moved\" fk=\"hand_r hand_l\" ik=\"ik_hand_r ik_hand_l\" move=\"ik_hand_gun\" fk_weight=\"1\"/>\n"))));
		// hand_r is moved 10 cm up; FK weight 1: the IK bones follow by hand_r minus ik_hand_r.
		const FVector Expected = Bone(Plain, TEXT("ik_hand_gun")) + (Bone(Plain, TEXT("hand_r")) - Bone(Plain, TEXT("ik_hand_r")));
		const double Error = FVector::Dist(Bone(Right, TEXT("ik_hand_gun")), Expected);
		AddInfo(FString::Printf(TEXT("ik_hand_gun moved %.2f cm, %.3f cm off hand_r - ik_hand_r"),
			FVector::Dist(Bone(Right, TEXT("ik_hand_gun")), Bone(Plain, TEXT("ik_hand_gun"))), Error));
		ASSERT_THAT(IsTrue(FVector::Dist(Bone(Right, TEXT("ik_hand_gun")), Bone(Plain, TEXT("ik_hand_gun"))) > 5.0, TEXT("the IK bones moved")));
		ASSERT_THAT(IsTrue(Error < 0.5));
	}

	TEST_METHOD(AnAlphaCurveDrivesTheControlAndScaleModifiesTheBone)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		ACharacter& On = SpawnManny(Spawner);
		ACharacter& Off = SpawnManny(Spawner);
		// The Idle clip has no such curve (0): scale -1 bias 1 makes alpha 1, scale 1 bias 0 makes it 0.
		ASSERT_THAT(IsTrue(Run(On, TEXT("curve_on"),
			TEXT("    <modify_bone id=\"Out\" source=\"IdleP\" bone=\"hand_r\" scale=\"0.5 0.5 0.5\" mode=\"replace\" alpha_curve=\"DisableAniMantisTest\" alpha_scale_bias=\"-1 1\"/>\n"))));
		ASSERT_THAT(IsTrue(Run(Off, TEXT("curve_off"),
			TEXT("    <modify_bone id=\"Out\" source=\"IdleP\" bone=\"hand_r\" scale=\"0.5 0.5 0.5\" mode=\"replace\" alpha_curve=\"DisableAniMantisTest\"/>\n"))));
		const double ScaleOn = On.GetMesh()->GetSocketTransform(TEXT("hand_r"), RTS_Component).GetScale3D().X;
		const double ScaleOff = Off.GetMesh()->GetSocketTransform(TEXT("hand_r"), RTS_Component).GetScale3D().X;
		AddInfo(FString::Printf(TEXT("hand_r scale: %.3f with the curve alpha 1, %.3f with it 0"), ScaleOn, ScaleOff));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(ScaleOn, 0.5, 0.01)));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(ScaleOff, 1.0, 0.01)));
	}
};

#endif
