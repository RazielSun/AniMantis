// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "CQTest.h"
#include "Runtime/Launch/Resources/Version.h"
#include "Support/AniMantisCompileTestUtils.h"

/*
 * M2: the stock FAnimNode_MotionMatching settings on <motion_matching> (pose_jump, reselect_history, throttle,
 * play_rate, inertial, blend_profile, search, reset_on_relevant, warp + ratios on UE 5.8), and M3's trajectory source.
 */
namespace FAniMantisCompilerMatcherSpecPrivate
{
	using namespace AniMantisTest;

	/** One element per line; Attributes go on the motion_matching node (MM), Out is an inertialize above it. */
	FString MatcherXml(const FString& Attributes)
	{
		return FString::Printf(TEXT("<animantis version=\"2\">\n  <inputs>\n    <bool id=\"Go\" source=\"host\"/>\n    <float id=\"Speed\" source=\"pawn.ground_speed\"/>\n  </inputs>\n")
			TEXT("  <resources>\n    <pose_database id=\"Db\" path=\"/Game/Db.Db\"/>\n  </resources>\n  <graph output=\"Out\">\n")
			TEXT("    <inertialize id=\"Out\" source=\"MM\"/>\n    <motion_matching id=\"MM\" database=\"Db\" %s/>\n  </graph>\n</animantis>\n"), *Attributes);
	}

	/** The same matcher with no inertialize node above it. */
	FString BareMatcherXml(const FString& Attributes)
	{
		return FString::Printf(TEXT("<animantis version=\"2\">\n  <resources>\n    <pose_database id=\"Db\" path=\"/Game/Db.Db\"/>\n  </resources>\n  <graph output=\"MM\">\n")
			TEXT("    <motion_matching id=\"MM\" database=\"Db\" %s/>\n  </graph>\n</animantis>\n"), *Attributes);
	}

	FString All(const FAniMantisDiagnosticList& Out)
	{
		FString Text;
		for (const FAniMantisDiagnostic& Item : Out.Items)
		{
			Text += Item.ToString() + TEXT("; ");
		}
		return Text;
	}

	/** The compiled MM node, or null (Why holds the diagnostics). */
	const FAniMantisNodeDesc* Matcher(const FString& Xml, FAniMantisDefinitionPtr& Keep, FString& Why)
	{
		FAniMantisDiagnosticList Out;
		Keep = AniMantisCompiler::CompileString(TEXT("test.xml"), Xml, Out);
		Why = All(Out);
		return Keep.IsValid() ? &Keep->Nodes[Keep->FindNode(TEXT("MM"))] : nullptr;
	}

	constexpr bool bEngineHasMatcherWarp = ENGINE_MAJOR_VERSION > 5 || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 8);
}

using namespace FAniMantisCompilerMatcherSpecPrivate;

#define ANIMANTIS_ROW(Name, Xml, Code, Marker) \
	TEST_METHOD(Name) { ASSERT_THAT(AreEqual(FString(), ExpectOne(Xml, EAniMantisDiagnosticCode::Code, Marker))); }

TEST_CLASS_WITH_FLAGS(FAniMantisCompilerMatcherSpec, "AniMantis.Compiler.Matcher",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TEST_METHOD(DefaultsAreTheStockNodesDefaults)
	{
		FAniMantisDefinitionPtr Keep;
		FString Why;
		const FAniMantisNodeDesc* Node = Matcher(BareMatcherXml(TEXT("")), Keep, Why);
		ASSERT_THAT(IsNotNull(Node, Why));
		ASSERT_THAT(IsTrue(Node->PoseJumpWindow == FVector2f::ZeroVector && Node->PlayRateRange == FVector2f(1.f, 1.f)));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Node->ReselectHistory, 0.3f) && Node->SearchThrottle == 0.f));
		ASSERT_THAT(IsTrue(!Node->bInertialBlend && Node->bResetOnRelevant && Node->MatchBlendProfile.IsNone() && !Node->bWarp));
		ASSERT_THAT(IsTrue(Node->Search.InputIndex == INDEX_NONE && Node->Search.Literal == 1.f, TEXT("search defaults to true")));
		ASSERT_THAT(IsTrue(Node->Trajectory == EAniMantisTrajectorySource::Movement, TEXT("trajectory defaults to movement")));
	}

	TEST_METHOD(TrajectorySource)
	{
		FAniMantisDefinitionPtr Keep;
		FString Why;
		const FAniMantisNodeDesc* Path = Matcher(BareMatcherXml(TEXT("trajectory=\"path\"")), Keep, Why);
		ASSERT_THAT(IsTrue(Path && Path->Trajectory == EAniMantisTrajectorySource::Path, Why));
		const FAniMantisNodeDesc* Movement = Matcher(BareMatcherXml(TEXT("trajectory=\"movement\"")), Keep, Why);
		ASSERT_THAT(IsTrue(Movement && Movement->Trajectory == EAniMantisTrajectorySource::Movement, Why));
		// A trajectory input is not implemented yet: an input name (or any other word) is InvalidEnum.
		ASSERT_THAT(AreEqual(FString(), ExpectOne(MatcherXml(TEXT("trajectory=\"Speed\"")), EAniMantisDiagnosticCode::InvalidEnum, TEXT("<motion_matching"))));
		ASSERT_THAT(AreEqual(FString(), ExpectOne(BareMatcherXml(TEXT("trajectory=\"Path\"")), EAniMantisDiagnosticCode::InvalidEnum, TEXT("<motion_matching"))));
	}

	TEST_METHOD(EverySettingCompiles)
	{
		FAniMantisDefinitionPtr Keep;
		FString Why;
		const FAniMantisNodeDesc* Node = Matcher(MatcherXml(TEXT("pose_jump=\"-0.2..0.5\" reselect_history=\"0.5\" throttle=\"0.25\" play_rate=\"0.9..1.1\" inertial=\"true\" blend_profile=\"Upper\" search=\"Go\" reset_on_relevant=\"false\"")), Keep, Why);
		ASSERT_THAT(IsNotNull(Node, Why));
		ASSERT_THAT(IsTrue(Node->PoseJumpWindow == FVector2f(-0.2f, 0.5f), TEXT("pose_jump")));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Node->ReselectHistory, 0.5f), TEXT("reselect_history")));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Node->SearchThrottle, 0.25f), TEXT("throttle")));
		ASSERT_THAT(IsTrue(Node->PlayRateRange == FVector2f(0.9f, 1.1f), TEXT("play_rate")));
		ASSERT_THAT(IsTrue(Node->bInertialBlend, TEXT("inertial")));
		ASSERT_THAT(IsTrue(Node->MatchBlendProfile == TEXT("Upper"), TEXT("blend_profile")));
		ASSERT_THAT(AreEqual(Keep->FindInput(TEXT("Go")), Node->Search.InputIndex));
		ASSERT_THAT(IsFalse(Node->bResetOnRelevant, TEXT("reset_on_relevant")));
	}

	TEST_METHOD(SingleNumbersAndLiteralSearch)
	{
		FAniMantisDefinitionPtr Keep;
		FString Why;
		const FAniMantisNodeDesc* Node = Matcher(BareMatcherXml(TEXT("play_rate=\"1.2\" pose_jump=\"0.4\" search=\"false\"")), Keep, Why);
		ASSERT_THAT(IsNotNull(Node, Why));
		ASSERT_THAT(IsTrue(Node->PlayRateRange == FVector2f(1.2f, 1.2f), TEXT("one play rate is a fixed rate")));
		ASSERT_THAT(IsTrue(Node->PoseJumpWindow == FVector2f(0.f, 0.4f), TEXT("one pose_jump number is 0..x")));
		ASSERT_THAT(IsTrue(Node->Search.InputIndex == INDEX_NONE && Node->Search.Literal == 0.f));
		const FAniMantisNodeDesc* Float = Matcher(MatcherXml(TEXT("search=\"Speed\"")), Keep, Why);
		ASSERT_THAT(IsTrue(Float && Float->Search.InputIndex == Keep->FindInput(TEXT("Speed")), TEXT("a float input searches above 0.5")));
	}

	TEST_METHOD(WarpCompilesOnlyWhereTheEngineHasIt)
	{
		const FString Xml = BareMatcherXml(TEXT("warp=\"true\" warp_translation=\"0.5\" warp_rotation=\"0.25\""));
		if (bEngineHasMatcherWarp)
		{
			FAniMantisDefinitionPtr Keep;
			FString Why;
			const FAniMantisNodeDesc* Node = Matcher(Xml, Keep, Why);
			ASSERT_THAT(IsNotNull(Node, Why));
			ASSERT_THAT(IsTrue(Node->bWarp && FMath::IsNearlyEqual(Node->WarpTranslation, 0.5f) && FMath::IsNearlyEqual(Node->WarpRotation, 0.25f)));
			ASSERT_THAT(AreEqual(FString(), ExpectOne(BareMatcherXml(TEXT("warp=\"true\" warp_rotation=\"1.5\"")), EAniMantisDiagnosticCode::InvalidNumber, TEXT("<motion_matching"))));
		}
		else
		{
			// UE 5.6 / 5.7: the stock matcher has no bEnableWarp; one error for the element, whatever warp attributes it has.
			ASSERT_THAT(AreEqual(FString(), ExpectOne(Xml, EAniMantisDiagnosticCode::UnsupportedOnEngine, TEXT("<motion_matching"))));
			ASSERT_THAT(AreEqual(FString(), ExpectOne(BareMatcherXml(TEXT("warp_translation=\"0.5\"")), EAniMantisDiagnosticCode::UnsupportedOnEngine, TEXT("<motion_matching"))));
		}
	}

	ANIMANTIS_ROW(PlayRateBelowTheStockClamp, BareMatcherXml(TEXT("play_rate=\"0.1..1\"")), InvalidNumber, TEXT("<motion_matching"))
	ANIMANTIS_ROW(PlayRateReversed, BareMatcherXml(TEXT("play_rate=\"1.2..0.9\"")), InvalidNumber, TEXT("<motion_matching"))
	ANIMANTIS_ROW(PoseJumpMalformed, BareMatcherXml(TEXT("pose_jump=\"a..b\"")), InvalidNumber, TEXT("<motion_matching"))
	ANIMANTIS_ROW(NegativeThrottle, BareMatcherXml(TEXT("throttle=\"-1\"")), InvalidNumber, TEXT("<motion_matching"))
	ANIMANTIS_ROW(NegativeReselectHistory, BareMatcherXml(TEXT("reselect_history=\"-0.1\"")), InvalidNumber, TEXT("<motion_matching"))
	ANIMANTIS_ROW(InertialIsABool, BareMatcherXml(TEXT("inertial=\"yes\"")), InvalidBool, TEXT("<motion_matching"))
	ANIMANTIS_ROW(ResetOnRelevantIsABool, BareMatcherXml(TEXT("reset_on_relevant=\"1\"")), InvalidBool, TEXT("<motion_matching"))
	ANIMANTIS_ROW(InertialNeedsAnInertializer, BareMatcherXml(TEXT("inertial=\"true\"")), MissingInertializer, TEXT("<motion_matching"))
	TEST_METHOD(SearchNamesNoInput)
	{
		// (On UE 5.7 a search attribute also warns, see below: count the errors only.)
		const FString Xml = MatcherXml(TEXT("search=\"Nope\""));
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Xml, Out);
		const TArray<FAniMantisDiagnostic> Errors = Out.Items.FilterByPredicate([](const FAniMantisDiagnostic& Item) { return Item.Severity == EAniMantisSeverity::Error; });
		ASSERT_THAT(IsTrue(!Def.IsValid() && Errors.Num() == 1 && Errors[0].Code == EAniMantisDiagnosticCode::UnresolvedReference
			&& Errors[0].Line == LineOf(Xml, TEXT("<motion_matching")), All(Out)));
	}

	TEST_METHOD(SearchAndThrottleWarnWhereTheMatcherIgnoresThem)
	{
		// UE 5.7's FAnimNode_MotionMatching searches every update (bShouldSearch / SearchThrottleTime unused): a warning
		// there, nothing on 5.6 and 5.8.
		constexpr bool bIgnored = ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION == 7;
		for (const TCHAR* Attributes : {TEXT("search=\"Go\""), TEXT("search=\"false\""), TEXT("throttle=\"0.5\"")})
		{
			FAniMantisDiagnosticList Out;
			const FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), MatcherXml(Attributes), Out);
			ASSERT_THAT(IsTrue(Def.IsValid() && !Out.HasErrors(), All(Out)));
			const bool bWarned = Out.Items.ContainsByPredicate([](const FAniMantisDiagnostic& Item)
			{
				return Item.Severity == EAniMantisSeverity::Warning && Item.Code == EAniMantisDiagnosticCode::UnsupportedOnEngine;
			});
			ASSERT_THAT(IsTrue(bWarned == bIgnored, FString::Printf(TEXT("%s: %s"), Attributes, *All(Out))));
		}
		FAniMantisDiagnosticList Quiet;
		ASSERT_THAT(IsTrue(AniMantisCompiler::CompileString(TEXT("test.xml"), MatcherXml(TEXT("search=\"true\" throttle=\"0\"")), Quiet).IsValid() && Quiet.Items.IsEmpty(), All(Quiet)));
	}
	TEST_METHOD(OffsetRootReadsItsSettingsAndHoldInput)
	{
		FAniMantisDefinitionPtr Keep;
		FString Why;
		const FAniMantisNodeDesc* Off = Matcher(MatcherXml(TEXT("")), Keep, Why);
		ASSERT_THAT(IsTrue(Off && !Off->bOffsetRoot, Why));
		const FAniMantisNodeDesc* Node = Matcher(MatcherXml(TEXT("offset_root=\"true\" offset_root_hold=\"Speed\" offset_root_half_life=\"0.2\" offset_root_hold_half_life=\"0.4\" offset_root_max=\"120\"")), Keep, Why);
		ASSERT_THAT(IsNotNull(Node, Why));
		ASSERT_THAT(IsTrue(Node->bOffsetRoot && FMath::IsNearlyEqual(Node->OffsetRootHalfLife, 0.2f) && FMath::IsNearlyEqual(Node->OffsetRootHoldHalfLife, 0.4f) && FMath::IsNearlyEqual(Node->OffsetRootMaxYaw, 120.f)));
		ASSERT_THAT(IsTrue(Node->Alpha.InputIndex == Keep->FindInput(TEXT("Speed")), TEXT("offset_root_hold binds an input")));
		const FAniMantisNodeDesc* Plain = Matcher(MatcherXml(TEXT("offset_root=\"true\"")), Keep, Why);
		ASSERT_THAT(IsTrue(Plain && Plain->Alpha.InputIndex == INDEX_NONE && Plain->Alpha.Literal == 0.f, TEXT("no hold by default")));
	}
	TEST_METHOD(SetBlendAndOffsetRootTranslationAndRelease)
	{
		FAniMantisDefinitionPtr Keep;
		FString Why;
		const FAniMantisNodeDesc* Node = Matcher(MatcherXml(TEXT("set_blend=\"1,2>0=0.5; *>3=0.15\" offset_root=\"true\" offset_root_release=\"Speed\" ")
			TEXT("offset_root_translation_half_life=\"0.15\" offset_root_translation_hold_half_life=\"0.6\" offset_root_max_translation=\"30\"")), Keep, Why);
		ASSERT_THAT(IsNotNull(Node, Why));
		ASSERT_THAT(IsTrue(Node->SetBlends.Num() == 2 && Node->SetBlends[0].From == TArray<int32>({1, 2}) && Node->SetBlends[0].To == TArray<int32>({0})
			&& FMath::IsNearlyEqual(Node->SetBlends[0].Seconds, 0.5f) && Node->SetBlends[1].From.IsEmpty() && Node->SetBlends[1].To == TArray<int32>({3})));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Node->OffsetRootTranslationHalfLife, 0.15f) && FMath::IsNearlyEqual(Node->OffsetRootTranslationHoldHalfLife, 0.6f)
			&& FMath::IsNearlyEqual(Node->OffsetRootMaxTranslation, 30.f)));
		ASSERT_THAT(IsTrue(Node->Y.InputIndex == Keep->FindInput(TEXT("Speed")), TEXT("offset_root_release binds an input")));
	}
	ANIMANTIS_ROW(SetBlendMalformed, BareMatcherXml(TEXT("set_blend=\"1>=x\"")), InvalidNumber, TEXT("<motion_matching"))
	ANIMANTIS_ROW(OffsetRootSettingsWithoutOffsetRoot, BareMatcherXml(TEXT("offset_root_max=\"90\"")), InvalidNumber, TEXT("<motion_matching"))
	ANIMANTIS_ROW(OffsetRootNegativeHalfLife, BareMatcherXml(TEXT("offset_root=\"true\" offset_root_half_life=\"-1\"")), InvalidNumber, TEXT("<motion_matching"))
	ANIMANTIS_ROW(OffsetRootModeUnknown, BareMatcherXml(TEXT("offset_root=\"true\" offset_root_mode=\"spring\"")), InvalidEnum, TEXT("<motion_matching"))
	ANIMANTIS_ROW(OffsetRootAccumulateWithHalfLife, BareMatcherXml(TEXT("offset_root=\"true\" offset_root_mode=\"accumulate\" offset_root_half_life=\"0.1\"")), InvalidEnum, TEXT("<motion_matching"))
	TEST_METHOD(OffsetRootAccumulates)
	{
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), BareMatcherXml(TEXT("offset_root=\"true\" offset_root_mode=\"accumulate\"")), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		ASSERT_THAT(IsTrue(Def->Nodes.ContainsByPredicate([](const FAniMantisNodeDesc& Node) { return Node.bOffsetRoot && Node.OffsetRootHalfLife < 0.f; })));
	}
	TEST_METHOD(FootPlacementReadsLegsAndPlantSettings)
	{
		const FString Xml = TEXT("<animantis version=\"2\">\n  <inputs>\n    <float id=\"Lock\" source=\"pawn.ground_speed\"/>\n  </inputs>\n")
			TEXT("  <resources>\n    <pose_database id=\"Db\" path=\"/Game/Db.Db\"/>\n  </resources>\n  <graph output=\"FP\">\n")
			TEXT("    <foot_placement id=\"FP\" source=\"MM\" unplant_angle=\"90\" alpha=\"Lock\"/>\n    <motion_matching id=\"MM\" database=\"Db\"/>\n  </graph>\n</animantis>\n");
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Xml, Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& Node = Def->Nodes[Def->FindNode(TEXT("FP"))];
		ASSERT_THAT(IsTrue(Node.Kind == EAniMantisNodeKind::FootPlacement && Node.SecondaryBones.Num() == 6 && Node.SecondaryBones[1] == FName(TEXT("ball_l"))));
		ASSERT_THAT(IsTrue(Node.Name == FName(TEXT("ik_foot_root")) && Node.Bones.Num() == 1 && FMath::IsNearlyEqual(Node.FootUnplantAngle, 90.f)));
		ASSERT_THAT(IsTrue(Node.Alpha.InputIndex == Def->FindInput(TEXT("Lock")), TEXT("alpha binds an input")));
	}

	TEST_METHOD(FootPlacementTakesContactCurvesAndStops)
	{
		const FString Xml = TEXT("<animantis version=\"2\">\n  <inputs>\n    <bool id=\"Stops\" source=\"host\"/>\n  </inputs>\n")
			TEXT("  <resources>\n    <pose_database id=\"Db\" path=\"/Game/Db.Db\"/>\n  </resources>\n  <graph output=\"FP\">\n")
			TEXT("    <foot_placement id=\"FP\" source=\"MM\" speed_threshold=\"1\" unplant_radius=\"20\" replant_radius=\"0.2\" unalign_speed=\"100\" unplant_stiffness=\"100\"")
			TEXT(" pelvis_max_offset=\"250\" pelvis_stiffness=\"100\" max_penetration=\"20\" stops=\"Stops\" stop_unplant_radius=\"40\" stop_replant_radius=\"0.75\"")
			TEXT(" stop_unplant_stiffness=\"250\" contact_curves=\"contact_l contact_r\"/>\n    <motion_matching id=\"MM\" database=\"Db\"/>\n  </graph>\n</animantis>\n");
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Xml, Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& Node = Def->Nodes[Def->FindNode(TEXT("FP"))];
		ASSERT_THAT(IsTrue(Node.FootContactCurves.Num() == 2 && Node.FootContactCurves[1] == FName(TEXT("contact_r")) && Node.FootStops.InputIndex == Def->FindInput(TEXT("Stops"))));
		ASSERT_THAT(IsTrue(Node.FootStopUnplantRadius == 40.f && Node.FootStopReplantRadius == 0.75f && Node.FootStopUnplantStiffness == 250.f && Node.FootPelvisMaxOffset == 250.f));
		ASSERT_THAT(IsTrue(Node.FootReplantRadius == 0.2f && Node.FootUnalignSpeed == 100.f && Node.FootUnplantStiffness == 100.f && Node.FootMaxPenetration == 20.f));
		FAniMantisDiagnosticList Bad;
		ASSERT_THAT(IsFalse(AniMantisCompiler::CompileString(TEXT("test.xml"), Xml.Replace(TEXT("contact_l contact_r"), TEXT("contact_l")), Bad).IsValid(), TEXT("one curve per foot")));
	}

	TEST_METHOD(ClipGraphCompilesOnMatcherAndStack)
	{
		const FString Xml = TEXT("<animantis version=\"2\">\n  <inputs>\n    <vector id=\"Dir\" source=\"host\"/>\n    <float id=\"Yaw\" source=\"host\"/>\n")
			TEXT("    <bool id=\"On\" source=\"host\"/>\n    <bool id=\"Turn\" source=\"host\"/>\n    <float id=\"Speed\" source=\"host\"/>\n  </inputs>\n")
			TEXT("  <resources>\n    <pose_database id=\"Db\" path=\"/Game/Db.Db\"/>\n  </resources>\n  <graph output=\"B\">\n")
			TEXT("    <blend2 id=\"B\" a=\"MM\" b=\"BS\" alpha=\"0\"/>\n")
			TEXT("    <motion_matching id=\"MM\" database=\"Db\" clip_warp=\"Enable_Warping\" clip_warp_direction=\"Dir\" clip_warp_interp=\"8\" clip_warp_threshold=\"135\"")
			TEXT(" clip_steer=\"Yaw\" clip_steer_on=\"On\" clip_steer_time=\"0.4\" clip_steer_min_speed=\"10\" clip_steer_blend=\"0.1\" clip_turn_on=\"Turn\"/>\n")
			TEXT("    <blend_stack id=\"BS\" clip_steer=\"Yaw\" clip_turn_curve=\"Enable_TurnInPlaceSteering\" clip_turn_lookahead=\"0.5\" clip_speed=\"Speed\"")
			TEXT(" clip_warp=\"Enable_Warping\" clip_warp_spine=\"spine_01 head\" clip_warp_foot_root=\"root\" clip_warp_feet=\"foot_l foot_r\"/>\n  </graph>\n</animantis>\n");
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = AniMantisCompiler::CompileString(TEXT("test.xml"), Xml, Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& Matcher = Def->Nodes[Def->FindNode(TEXT("MM"))];
		ASSERT_THAT(IsTrue(Matcher.HasClipGraph() && Matcher.ClipWarpCurve == FName(TEXT("Enable_Warping")) && Matcher.ClipWarpDirection.FirstInput != INDEX_NONE));
		ASSERT_THAT(IsTrue(Matcher.ClipWarpSpine.Num() == 5 && Matcher.ClipWarpInterp == 8.f && Matcher.ClipWarpThreshold == 135.f));
		ASSERT_THAT(IsTrue(Matcher.bClipSteer && Matcher.ClipSteer.InputIndex == Def->FindInput(TEXT("Yaw")) && Matcher.ClipSteerOn.InputIndex == Def->FindInput(TEXT("On"))));
		ASSERT_THAT(IsTrue(Matcher.bClipTurn && Matcher.ClipTurnOn.InputIndex == Def->FindInput(TEXT("Turn")) && Matcher.ClipSteerTime == 0.4f && !Matcher.bClipRate));
		const FAniMantisNodeDesc& Stack = Def->Nodes[Def->FindNode(TEXT("BS"))];
		ASSERT_THAT(IsTrue(Stack.bClipTurn && Stack.ClipTurnCurve == FName(TEXT("Enable_TurnInPlaceSteering")) && Stack.ClipTurnOn.InputIndex == INDEX_NONE && Stack.ClipTurnOn.Literal == 1.f));
		ASSERT_THAT(IsTrue(Stack.bClipRate && Stack.ClipSpeedCurve == FName(TEXT("MoveData_Speed")) && Stack.ClipWarpSpine.Num() == 2));
		// The warp's IK feet default to the mannequin's and can be named.
		ASSERT_THAT(IsTrue(Matcher.ClipWarpFootRoot == FName(TEXT("ik_foot_root")) && Matcher.ClipWarpFeet.Num() == 2 && Matcher.ClipWarpFeet[1] == FName(TEXT("ik_foot_r"))));
		ASSERT_THAT(IsTrue(Stack.ClipWarpFootRoot == FName(TEXT("root")) && Stack.ClipWarpFeet.Num() == 2 && Stack.ClipWarpFeet[0] == FName(TEXT("foot_l"))));
		FAniMantisDiagnosticList Bad;
		ASSERT_THAT(IsFalse(AniMantisCompiler::CompileString(TEXT("test.xml"), Xml.Replace(TEXT(" clip_steer=\"Yaw\" clip_steer_on"), TEXT(" clip_steer_on")), Bad).IsValid(), TEXT("clip_steer_on without clip_steer")));
	}

	ANIMANTIS_ROW(EmptyBlendProfile, BareMatcherXml(TEXT("blend_profile=\"\"")), InvalidEnum, TEXT("<motion_matching"))
	ANIMANTIS_ROW(UnknownMatcherAttribute, BareMatcherXml(TEXT("warp_scale=\"1\"")), UnknownAttribute, TEXT("<motion_matching"))
};

#undef ANIMANTIS_ROW
#endif
