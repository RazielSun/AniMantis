// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#include "AlphaBlend.h"
#include "Animation/AnimationAsset.h"
#if WITH_AUTOMATION_TESTS
#include "CQTest.h"
#include "Support/AniMantisCompileTestUtils.h"

namespace FAniMantisCompilerV2SpecPrivate
{
	using namespace AniMantisTest;

	/** One element per line, so a marker substring identifies the expected line. */
	struct FV2Parts
	{
		FString Inputs = TEXT("    <float id=\"Speed\" source=\"pawn.ground_speed\"/>\n    <bool id=\"Falling\" source=\"pawn.is_falling\"/>\n    <float id=\"Pitch\" source=\"pawn.aim_pitch\"/>");
		FString Resources = FString::Printf(TEXT("    <sequence id=\"Idle\" path=\"%s\"/>\n    <blendspace id=\"Jog\" path=\"%s\"/>\n    <control_rig id=\"Rig\" path=\"/Game/Rig.Rig_C\"/>"), IdlePath, JogPath);
		FString Output = TEXT("Out");
		FString Nodes = TEXT(
			"    <slot id=\"Out\" source=\"M\"/>\n"
			"    <state_machine id=\"M\" entry=\"Idle\">\n"
			"      <state id=\"Idle\" pose=\"IdleP\"/>\n"
			"      <state id=\"Move\" pose=\"JogP\"/>\n"
			"      <transition from=\"Idle\" to=\"Move\" when=\"Speed gt 3 and not Falling\" blend=\"0.25\"/>\n"
			"      <transition from=\"*\" to=\"Idle\" when=\"Speed le 3 or Falling\"/>\n"
			"    </state_machine>\n"
			"    <sequence id=\"IdleP\" asset=\"Idle\" sync=\"Feet\" start=\"0.5\"/>\n"
			"    <blendspace id=\"JogP\" asset=\"Jog\" x=\"0\" y=\"Speed\" sync=\"Feet\"/>");

		FString ToString() const
		{
			return FString::Printf(TEXT("<animantis version=\"2\">\n  <inputs>\n%s\n  </inputs>\n  <resources>\n%s\n  </resources>\n  <graph output=\"%s\">\n%s\n  </graph>\n</animantis>\n"),
				*Inputs, *Resources, *Output, *Nodes);
		}
	};

	FString WithNodes(const FString& Nodes, const FString& Output = TEXT("Out"))
	{
		FV2Parts Parts;
		Parts.Nodes = Nodes;
		Parts.Output = Output;
		return Parts.ToString();
	}

	/** Out is a state machine M with states A (sequence) and B (blendspace); Transitions is spliced in. */
	FString WithTransitions(const FString& Transitions)
	{
		return WithNodes(FString::Printf(TEXT(
			"    <state_machine id=\"Out\">\n"
			"      <state id=\"A\" pose=\"IdleP\"/>\n"
			"      <state id=\"B\" pose=\"JogP\"/>\n"
			"%s\n"
			"    </state_machine>\n"
			"    <sequence id=\"IdleP\" asset=\"Idle\"/>\n"
			"    <blendspace id=\"JogP\" asset=\"Jog\" x=\"0\" y=\"Speed\"/>"), *Transitions));
	}

	/** Extra inputs (vectors) appended to the standard ones, with the given nodes. */
	FString WithInputs(const FString& ExtraInputs, const FString& Nodes)
	{
		FV2Parts Parts;
		Parts.Inputs += TEXT("\n") + ExtraInputs;
		Parts.Nodes = Nodes;
		return Parts.ToString();
	}

	FAniMantisDefinitionPtr Compile(const FString& Xml, FAniMantisDiagnosticList& Out)
	{
		return AniMantisCompiler::CompileString(TEXT("test.xml"), Xml, Out);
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
}

using namespace FAniMantisCompilerV2SpecPrivate;

#define ANIMANTIS_ROW(Name, Xml, Code, Marker) \
	TEST_METHOD(Name) { ASSERT_THAT(AreEqual(FString(), ExpectOne(Xml, EAniMantisDiagnosticCode::Code, Marker))); }

TEST_CLASS_WITH_FLAGS(FAniMantisCompilerV2Spec, "AniMantis.Compiler.V2",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TEST_METHOD(StandardV2DocumentCompiles)
	{
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(FV2Parts().ToString(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		ASSERT_THAT(AreEqual(2, Def->FormatVersion));
		ASSERT_THAT(AreEqual(1, Def->Machines.Num()));
		const FAniMantisMachineDesc& Machine = Def->Machines[0];
		ASSERT_THAT(AreEqual(2, Machine.States.Num()));
		ASSERT_THAT(AreEqual(2, Machine.Transitions.Num()));
		ASSERT_THAT(AreEqual(Def->FindNode(TEXT("M")), Machine.Node));
		const FAniMantisTransitionDesc& First = Machine.Transitions[0];
		ASSERT_THAT(AreEqual(0, First.From));
		ASSERT_THAT(AreEqual(1, First.To));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(First.BlendTime, 0.25f)));
		ASSERT_THAT(AreEqual(2, First.Condition.Num()));
		ASSERT_THAT(IsTrue(First.Condition[0].Compare == EAniMantisCompare::Greater && First.Condition[0].Left.InputIndex == 0 && First.Condition[0].Right.Literal == 3.f));
		ASSERT_THAT(IsTrue(First.Condition[1].bNot && !First.Condition[1].bOrBefore && First.Condition[1].Compare == EAniMantisCompare::Truthy));
		const FAniMantisTransitionDesc& Any = Machine.Transitions[1];
		ASSERT_THAT(AreEqual(INDEX_NONE, Any.From));
		ASSERT_THAT(IsTrue(Any.Condition[1].bOrBefore));
		const FAniMantisNodeDesc& Idle = Def->Nodes[Def->FindNode(TEXT("IdleP"))];
		ASSERT_THAT(IsTrue(Idle.SyncGroup == TEXT("Feet") && Idle.StartPosition == 0.5f));
		ASSERT_THAT(IsTrue(Def->Nodes[0].Kind == EAniMantisNodeKind::Slot && Def->Nodes[0].Name == TEXT("DefaultSlot")));
		ASSERT_THAT(IsTrue(Def->Inputs[1].bBool && Def->Inputs[1].Source == EAniMantisInputSource::PawnIsFalling));
	}

	TEST_METHOD(LayeredAdditiveAimOffsetInertializeControlRigAndCopyPoseCompile)
	{
		FAniMantisDiagnosticList Out;
		const FString Xml = WithNodes(TEXT(
			"    <inertialize id=\"Out\" source=\"R\" kind=\"dead\"/>\n"
			"    <control_rig id=\"R\" asset=\"Rig\" source=\"L\" vars=\"ShouldDoIKTrace=Falling Strength=0.5\" lod=\"1\"/>\n"
			"    <layered id=\"L\" base=\"Ad\" layer=\"Ao\" bone=\"spine_01 neck_01\" depth=\"2\" alpha=\"Pitch\" mesh_space_rotation=\"false\"/>\n"
			"    <additive id=\"Ad\" base=\"IdleP\" additive=\"Copy\" alpha=\"0.5\"/>\n"
			"    <copy_pose id=\"Copy\" component=\"Body\" curves=\"false\"/>\n"
			"    <aim_offset id=\"Ao\" asset=\"Jog\" base=\"Seq2\" x=\"0\" y=\"Pitch\"/>\n"
			"    <sequence id=\"IdleP\" asset=\"Idle\"/>\n"
			"    <sequence id=\"Seq2\" asset=\"Idle\"/>"));
		const FAniMantisDefinitionPtr Def = Compile(Xml, Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& Rig = Def->Nodes[Def->FindNode(TEXT("R"))];
		ASSERT_THAT(AreEqual(2, Rig.RigVariables.Num()));
		ASSERT_THAT(IsTrue(Rig.RigVariables[0].Name == TEXT("ShouldDoIKTrace") && Rig.RigVariables[0].Value.InputIndex == 1));
		ASSERT_THAT(IsTrue(Rig.RigVariables[1].Value.InputIndex == INDEX_NONE && Rig.RigVariables[1].Value.Literal == 0.5f));
		ASSERT_THAT(AreEqual(1, Rig.LodThreshold));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Rig.Alpha.Literal, 1.f)));
		const FAniMantisNodeDesc& Layered = Def->Nodes[Def->FindNode(TEXT("L"))];
		ASSERT_THAT(IsTrue(Layered.Bones.Num() == 2 && Layered.BlendDepth == 2 && !Layered.bMeshSpaceRotation && Layered.Alpha.InputIndex == 2));
		const FAniMantisNodeDesc& Copy = Def->Nodes[Def->FindNode(TEXT("Copy"))];
		ASSERT_THAT(IsTrue(Copy.Name == TEXT("Body") && !Copy.bCopyCurves));
		ASSERT_THAT(IsTrue(Def->Nodes[0].InertialKind == EAniMantisInertialKind::Dead));
	}

	TEST_METHOD(RetargetCompilesWithItsRetargeterComponentAndLod)
	{
		FAniMantisDiagnosticList Out;
		FV2Parts Parts;
		Parts.Resources += TEXT("\n    <retargeter id=\"Rtg\" path=\"/Game/Rigs/RTG_A_to_B.RTG_A_to_B\"/>");
		Parts.Nodes = TEXT("    <retarget id=\"Out\" retargeter=\"Rtg\" component=\"Leader\" lod=\"2\"/>");
		const FAniMantisDefinitionPtr Def = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& Node = Def->Nodes[Def->FindNode(TEXT("Out"))];
		ASSERT_THAT(IsTrue(Node.Kind == EAniMantisNodeKind::Retarget));
		ASSERT_THAT(IsTrue(Node.Name == TEXT("Leader")));
		ASSERT_THAT(AreEqual(2, Node.LodThreshold));
		ASSERT_THAT(IsTrue(Def->Resources[Node.ResourceIndex].Kind == EAniMantisResourceKind::Retargeter));

		// Without 'component' the source is the attach parent (NAME_None).
		Parts.Nodes = TEXT("    <retarget id=\"Out\" retargeter=\"Rtg\"/>");
		const FAniMantisDefinitionPtr Parent = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Parent.IsValid(), All(Out)));
		ASSERT_THAT(IsTrue(Parent->Nodes[Parent->FindNode(TEXT("Out"))].Name.IsNone()));
	}

	TEST_METHOD(AdditiveIdentityFeedsAnAdditiveSlot)
	{
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(WithNodes(TEXT(
			"    <additive id=\"Out\" base=\"IdleP\" additive=\"AddSlot\"/>\n"
			"    <slot id=\"AddSlot\" name=\"FullBodyAdditivePreAim\" source=\"Zero\"/>\n"
			"    <additive_identity id=\"Zero\"/>\n"
			"    <sequence id=\"IdleP\" asset=\"Idle\"/>")), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		ASSERT_THAT(IsTrue(Def->Nodes[Def->FindNode(TEXT("Zero"))].Kind == EAniMantisNodeKind::AdditiveIdentity));
	}

	TEST_METHOD(TimeRemainingAndInertializeCompileOnAValidMachine)
	{
		FAniMantisDiagnosticList Out;
		const FString Xml = WithNodes(TEXT(
			"    <inertialize id=\"Out\" source=\"M\"/>\n"
			"    <state_machine id=\"M\">\n"
			"      <state id=\"A\" pose=\"IdleP\"/>\n"
			"      <state id=\"B\" pose=\"JogP\"/>\n"
			"      <transition from=\"A\" to=\"B\" when=\"time_remaining lt 0.1 or state_time ge 2\" mode=\"inertialize\" blend=\"0.3\"/>\n"
			"    </state_machine>\n"
			"    <sequence id=\"IdleP\" asset=\"Idle\" loop=\"false\"/>\n"
			"    <blendspace id=\"JogP\" asset=\"Jog\" x=\"0\" y=\"Speed\"/>"));
		const FAniMantisDefinitionPtr Def = Compile(Xml, Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisTransitionDesc& Transition = Def->Machines[0].Transitions[0];
		ASSERT_THAT(IsTrue(Transition.bInertialize));
		ASSERT_THAT(IsTrue(Transition.Condition[0].Left.Kind == EAniMantisOperandKind::TimeRemaining));
		ASSERT_THAT(IsTrue(Transition.Condition[1].Left.Kind == EAniMantisOperandKind::StateTime && Transition.Condition[1].bOrBefore));
	}

	TEST_METHOD(OwnerMemberSourcesCompile)
	{
		FV2Parts Parts;
		Parts.Inputs += TEXT("\n    <bool id=\"Wall\" source=\"owner.HasWallJumped\"/>\n    <float id=\"Pr\" source=\"owner.bIsCrouched\"/>");
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		ASSERT_THAT(IsTrue(Def->Inputs[3].Source == EAniMantisInputSource::OwnerMember && Def->Inputs[3].OwnerMember == TEXT("HasWallJumped")));
	}

	TEST_METHOD(CacheMayHaveSeveralParentsAndLookAtCompiles)
	{
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(WithNodes(TEXT(
			"    <look_at id=\"Out\" source=\"L\" bone=\"spine_03 head\" yaw=\"Pitch\" pitch=\"-10\" limit=\"45\" forward=\"-x\" lod=\"0\"/>\n"
			"    <layered id=\"L\" base=\"C\" layer=\"B\" bone=\"spine_01\"/>\n"
			"    <blend2 id=\"B\" a=\"C\" b=\"Two\" alpha=\"0.5\"/>\n"
			"    <cache id=\"C\" source=\"IdleP\"/>\n"
			"    <sequence id=\"IdleP\" asset=\"Idle\"/>\n"
			"    <sequence id=\"Two\" asset=\"Idle\"/>")), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& Look = Def->Nodes[0];
		ASSERT_THAT(IsTrue(Look.Kind == EAniMantisNodeKind::LookAt && Look.Bones.Num() == 2 && Look.ForwardAxis == 3 && Look.Limit == 45.f));
		ASSERT_THAT(IsTrue(Look.X.InputIndex == 2 && Look.Y.Literal == -10.f && Look.LodThreshold == 0));
	}

	TEST_METHOD(MotionMatchingCompiles)
	{
		FV2Parts Parts;
		Parts.Resources += TEXT("\n    <pose_database id=\"Db\" path=\"/Game/MM/PSD_A.PSD_A\"/>\n    <pose_database id=\"Db2\" path=\"/Game/MM/PSD_B.PSD_B\"/>");
		Parts.Nodes = TEXT("    <slot id=\"Out\" source=\"MM\"/>\n    <motion_matching id=\"MM\" database=\"Db Db2\" database_input=\"Speed\" blend=\"0.3\" prediction_samples=\"6\" prediction_interval=\"0.25\" history_samples=\"4\"/>");
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& MM = Def->Nodes[1];
		ASSERT_THAT(IsTrue(MM.Kind == EAniMantisNodeKind::MotionMatching && MM.ExtraResources.Num() == 1 && MM.BlendTime == 0.3f));
		ASSERT_THAT(IsTrue(MM.PredictionSamples == 6 && MM.PredictionInterval == 0.25f && MM.HistorySamples == 4));
		ASSERT_THAT(IsTrue(Def->Resources[MM.ResourceIndex].Kind == EAniMantisResourceKind::PoseDatabase && MM.X.InputIndex == 0));
	}

	TEST_METHOD(MotionMatchingControllerYawRateCompiles)
	{
		FV2Parts Parts;
		Parts.Resources += TEXT("\n    <pose_database id=\"Db\" path=\"/Game/MM/PSD_A.PSD_A\"/>");
		Parts.Nodes = TEXT("    <slot id=\"Out\" source=\"MM\"/>\n    <motion_matching id=\"MM\" database=\"Db\"/>");
		FAniMantisDiagnosticList Out;
		FAniMantisDefinitionPtr Def = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid() && Def->Nodes[1].ControllerYawRate == 70.f, All(Out)));
		Parts.Nodes = TEXT("    <slot id=\"Out\" source=\"MM\"/>\n    <motion_matching id=\"MM\" database=\"Db\" controller_yaw_rate=\"0\"/>");
		Def = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid() && Def->Nodes[1].ControllerYawRate == 0.f, All(Out)));
		Parts.Nodes = TEXT("    <slot id=\"Out\" source=\"MM\"/>\n    <motion_matching id=\"MM\" database=\"Db\" controller_yaw_rate=\"-5\"/>");
		FAniMantisDiagnosticList Bad;
		ASSERT_THAT(IsFalse(Compile(Parts.ToString(), Bad).IsValid()));
	}

	TEST_METHOD(MotionMatchingDatabaseSetsCompile)
	{
		FV2Parts Parts;
		Parts.Resources += TEXT("\n    <pose_database id=\"Db\" path=\"/Game/MM/PSD_A.PSD_A\"/>\n    <pose_database id=\"Db2\" path=\"/Game/MM/PSD_B.PSD_B\"/>\n    <pose_database id=\"Db3\" path=\"/Game/MM/PSD_C.PSD_C\"/>");
		Parts.Nodes = TEXT("    <slot id=\"Out\" source=\"MM\"/>\n    <motion_matching id=\"MM\" database=\"Db Db2; Db3\" database_input=\"Speed\"/>");
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& MM = Def->Nodes[1];
		ASSERT_THAT(AreEqual(2, MM.ExtraResources.Num()));
		ASSERT_THAT(AreEqual(2, MM.DatabaseSetEnds.Num()));
		ASSERT_THAT(IsTrue(MM.DatabaseSetEnds[0] == 2 && MM.DatabaseSetEnds[1] == 3));

		// Without ';' there are no sets: database_input picks one database, as before.
		Parts.Nodes = TEXT("    <slot id=\"Out\" source=\"MM\"/>\n    <motion_matching id=\"MM\" database=\"Db Db2 Db3\" database_input=\"Speed\"/>");
		const FAniMantisDefinitionPtr Flat = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Flat.IsValid(), All(Out)));
		ASSERT_THAT(AreEqual(0, Flat->Nodes[1].DatabaseSetEnds.Num()));
	}

	TEST_METHOD(MotionMatchingDatabaseMaskCompiles)
	{
		FV2Parts Parts;
		Parts.Resources += TEXT("\n    <pose_database id=\"Db\" path=\"/Game/MM/PSD_A.PSD_A\"/>\n    <pose_database id=\"Db2\" path=\"/Game/MM/PSD_B.PSD_B\"/>");
		Parts.Nodes = TEXT("    <slot id=\"Out\" source=\"MM\"/>\n    <motion_matching id=\"MM\" database=\"Db Db2\" database_mask=\"Speed Pitch\" interrupt=\"Speed\" blend=\"Pitch\" trajectory=\"host\"/>");
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& MM = Def->Nodes[1];
		ASSERT_THAT(AreEqual(2, MM.DatabaseMask.Num()));
		ASSERT_THAT(IsTrue(MM.DatabaseMask[0].InputIndex == 0 && MM.DatabaseMask[1].InputIndex != INDEX_NONE && MM.Interrupt.InputIndex == 0));
		ASSERT_THAT(IsTrue(MM.BlendInput.InputIndex == MM.DatabaseMask[1].InputIndex && MM.Trajectory == EAniMantisTrajectorySource::Host));

		// database_mask replaces database_input and sets; interrupt needs a mask.
		for (const TCHAR* Bad : {TEXT("database=\"Db Db2\" database_mask=\"Speed\" database_input=\"Speed\""), TEXT("database=\"Db; Db2\" database_mask=\"Speed\""),
			TEXT("database=\"Db Db2\" interrupt=\"Speed\"")})
		{
			Parts.Nodes = FString::Printf(TEXT("    <slot id=\"Out\" source=\"MM\"/>\n    <motion_matching id=\"MM\" %s/>"), Bad);
			FAniMantisDiagnosticList Errors;
			ASSERT_THAT(IsFalse(Compile(Parts.ToString(), Errors).IsValid(), Bad));
			ASSERT_THAT(IsTrue(Errors.Items.ContainsByPredicate([](const FAniMantisDiagnostic& D) { return D.Code == EAniMantisDiagnosticCode::InvalidEnum; }), All(Errors)));
		}
	}

	TEST_METHOD(BlendStackCompiles)
	{
		FV2Parts Parts;
		Parts.Resources += TEXT("\n    <mirror_table id=\"Mirror\" path=\"/Game/MDT.MDT\"/>");
		Parts.Nodes = TEXT("    <slot id=\"Out\" source=\"BS\"/>\n    <blend_stack id=\"BS\" mirror_table=\"Mirror\" play_rate=\"Speed\" max_blends=\"6\" blend_option=\"quadratic_in_out\" trajectory=\"host\" offset_root=\"true\" offset_root_hold=\"Pitch\"/>");
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& Stack = Def->Nodes[1];
		ASSERT_THAT(IsTrue(Stack.Kind == EAniMantisNodeKind::BlendStack && Stack.BlendStackMaxBlends == 6 && Stack.PlayRate.InputIndex == 0));
		ASSERT_THAT(IsTrue(Stack.BlendStackOption == static_cast<uint8>(EAlphaBlendOption::QuadraticInOut) && Stack.Trajectory == EAniMantisTrajectorySource::Host));
		ASSERT_THAT(IsTrue(Stack.bOffsetRoot && Stack.Alpha.InputIndex != INDEX_NONE && Def->Resources[Stack.ResourceIndex].Kind == EAniMantisResourceKind::MirrorTable));
		Parts.Nodes = TEXT("    <slot id=\"Out\" source=\"BS\"/>\n    <blend_stack id=\"BS\" blend_option=\"wobbly\"/>");
		FAniMantisDiagnosticList Bad;
		ASSERT_THAT(IsFalse(Compile(Parts.ToString(), Bad).IsValid()));
	}

	ANIMANTIS_ROW(MotionMatchingEmptyDatabaseSet, WithNodes(TEXT("    <motion_matching id=\"Out\" database=\"Idle;;Idle\"/>")).Replace(TEXT("<sequence id=\"Idle\""), TEXT("<pose_database id=\"Idle\"")), EmptyList, TEXT("<motion_matching"))
	ANIMANTIS_ROW(MotionMatchingNamesASequence, WithNodes(TEXT("    <motion_matching id=\"Out\" database=\"Idle\"/>")), ResourceKindMismatch, TEXT("<motion_matching"))
	ANIMANTIS_ROW(MotionMatchingTooFewSamples, WithNodes(TEXT("    <motion_matching id=\"Out\" database=\"Idle\" prediction_samples=\"1\"/>")).Replace(TEXT("<sequence id=\"Idle\""), TEXT("<pose_database id=\"Idle\"")), InvalidNumber, TEXT("<motion_matching"))
	// Counts that size per-instance work are bounded.
	ANIMANTIS_ROW(MotionMatchingTooManySamples, WithNodes(TEXT("    <motion_matching id=\"Out\" database=\"Idle\" prediction_samples=\"65\"/>")).Replace(TEXT("<sequence id=\"Idle\""), TEXT("<pose_database id=\"Idle\"")), InvalidNumber, TEXT("<motion_matching"))
	ANIMANTIS_ROW(MotionMatchingTooManyHistorySamples, WithNodes(TEXT("    <motion_matching id=\"Out\" database=\"Idle\" history_samples=\"999999\"/>")).Replace(TEXT("<sequence id=\"Idle\""), TEXT("<pose_database id=\"Idle\"")), InvalidNumber, TEXT("<motion_matching"))
	ANIMANTIS_ROW(BlendStackTooManyBlends, WithNodes(TEXT("    <blend_stack id=\"Out\" max_blends=\"17\"/>")), InvalidNumber, TEXT("<blend_stack"))
	TEST_METHOD(WarpingDefaultsToTheMannequin)
	{
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(WithNodes(TEXT("    <orientation_warp id=\"Out\" source=\"S\" mode=\"graph\" angle=\"Pitch\"/>\n    <stride_warp id=\"S\" source=\"IdleP\" scale=\"Speed\" lod=\"1\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& Orient = Def->Nodes[0];
		const FAniMantisNodeDesc& Stride = Def->Nodes[1];
		ASSERT_THAT(IsTrue(Orient.bGraphMode && Orient.Bones.Num() == 3 && Orient.SecondaryBones.Num() == 2 && Orient.Name == TEXT("ik_foot_root")));
		ASSERT_THAT(IsTrue(!Stride.bGraphMode && Stride.Bones[0] == TEXT("pelvis") && Stride.SecondaryBones.Num() == 6 && Stride.X.InputIndex == 0 && Stride.LodThreshold == 1));
	}

	TEST_METHOD(StrideScaleClampAndInterpCompile)
	{
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(WithNodes(TEXT("    <stride_warp id=\"Out\" source=\"IdleP\" mode=\"graph\" speed=\"Speed\" scale_min=\"0.6\" scale_max=\"1.4\" scale_interp=\"6\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& Stride = Def->Nodes[0];
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Stride.StrideScaleMin, 0.6f) && FMath::IsNearlyEqual(Stride.StrideScaleMax, 1.4f)
			&& FMath::IsNearlyEqual(Stride.StrideScaleInterp, 6.f)));
	}

	ANIMANTIS_ROW(StrideScaleMaxBelowMin, WithNodes(TEXT("    <stride_warp id=\"Out\" source=\"IdleP\" scale=\"Speed\" scale_min=\"1.2\" scale_max=\"0.8\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), InvalidNumber, TEXT("<stride_warp"))

	TEST_METHOD(VectorInputsTwoBoneIKAndLookAtTargetsCompile)
	{
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(WithInputs(
			TEXT("    <vector id=\"Hand\" source=\"owner.HandTarget\"/>\n    <vector id=\"Aim\" source=\"pawn.aim_point\"/>\n    <vector id=\"Fixed\" source=\"host\" default=\"1 2 3\"/>"),
			TEXT("    <two_bone_ik id=\"Out\" source=\"L\" bone=\"hand_r\" effector=\"Hand\" joint_target=\"0 50 0\" joint_space=\"component\" allow_stretch=\"true\"/>\n")
			TEXT("    <look_at id=\"L\" source=\"IdleP\" bone=\"neck_01 head\" target=\"Aim\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		// Three floats, then three inputs per vector.
		ASSERT_THAT(AreEqual(12, Def->Inputs.Num()));
		ASSERT_THAT(AreEqual(3, Def->FindVector(TEXT("Hand"))));
		ASSERT_THAT(AreEqual(6, Def->FindVector(TEXT("Aim"))));
		ASSERT_THAT(IsTrue(Def->Inputs[3].OwnerMember == TEXT("HandTarget.X") && Def->Inputs[5].Id == TEXT("Hand.z") && Def->Inputs[5].VectorComponent == 2));
		ASSERT_THAT(IsTrue(Def->Inputs[7].Source == EAniMantisInputSource::PawnAimPoint && FMath::IsNearlyEqual(Def->Inputs[11].Default, 3.f)));
		const FAniMantisNodeDesc& IK = Def->Nodes[0];
		ASSERT_THAT(IsTrue(IK.Kind == EAniMantisNodeKind::TwoBoneIK && IK.Name == TEXT("hand_r") && IK.Effector.FirstInput == 3 && IK.EffectorSpace == EAniMantisSpace::World));
		ASSERT_THAT(IsTrue(IK.JointTarget.FirstInput == INDEX_NONE && IK.JointTarget.Literal == FVector3f(0.f, 50.f, 0.f) && IK.JointSpace == EAniMantisSpace::Component && IK.bAllowStretch));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(IK.Alpha.Literal, 1.f) && Def->Nodes[1].Effector.FirstInput == 6));
	}

	ANIMANTIS_ROW(VectorDefaultNeedsThreeNumbers, WithInputs(TEXT("    <vector id=\"V\" source=\"host\" default=\"1 2\"/>"), TEXT("    <sequence id=\"Out\" asset=\"Idle\"/>")), InvalidNumber, TEXT("<vector"))
	ANIMANTIS_ROW(UnknownVectorSource, WithInputs(TEXT("    <vector id=\"V\" source=\"pawn.speed\"/>"), TEXT("    <sequence id=\"Out\" asset=\"Idle\"/>")), InvalidSource, TEXT("<vector"))
	ANIMANTIS_ROW(VectorIdCollidesWithAnInput, WithInputs(TEXT("    <vector id=\"Speed\" source=\"pawn.velocity\"/>"), TEXT("    <sequence id=\"Out\" asset=\"Idle\"/>")), DuplicateId, TEXT("<vector"))
	ANIMANTIS_ROW(TwoBoneIKNeedsEffector, WithNodes(TEXT("    <two_bone_ik id=\"Out\" source=\"IdleP\" bone=\"hand_r\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), MissingAttribute, TEXT("<two_bone_ik"))
	TEST_METHOD(StockInertializationHostInertializerAndWarpInterp)
	{
		FV2Parts Parts;
		Parts.Nodes = TEXT("    <inertialize id=\"Out\" source=\"W\" kind=\"inertialization\"/>\n")
			TEXT("    <orientation_warp id=\"W\" source=\"IdleP\" mode=\"graph\" angle=\"Pitch\" interp=\"Speed\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>");
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		ASSERT_THAT(IsTrue(Def->Nodes[0].InertialKind == EAniMantisInertialKind::Stock));
		ASSERT_THAT(IsTrue(Def->Nodes[1].WarpInterpInput.InputIndex == Def->FindInput(TEXT("Speed")), TEXT("interp binds an input")));
		// A layer graph whose machine inertializes compiles without an <inertialize> of its own when the host takes it.
		FV2Parts Layer;
		Layer.Nodes = Layer.Nodes.Replace(TEXT("blend=\"0.25\"/>"), TEXT("mode=\"inertialize\"/>"));
		FAniMantisDiagnosticList Missing;
		ASSERT_THAT(IsFalse(Compile(Layer.ToString(), Missing).IsValid(), TEXT("no inertializer above")));
		FAniMantisDiagnosticList Host;
		const FAniMantisDefinitionPtr HostDef = Compile(Layer.ToString().Replace(TEXT("<graph output=\"Out\">"), TEXT("<graph output=\"Out\" inertializer=\"host\">")), Host);
		ASSERT_THAT(IsTrue(HostDef.IsValid() && HostDef->bHostInertializer, All(Host)));
	}

	TEST_METHOD(TransitionCurveAndSyncRole)
	{
		FV2Parts Parts;
		Parts.Nodes = Parts.Nodes.Replace(TEXT("blend=\"0.25\"/>"), TEXT("blend=\"0.25\" curve=\"hermite_cubic\"/>"))
			.Replace(TEXT("sync=\"Feet\" start"), TEXT("sync=\"Feet\" sync_role=\"always_follower\" start"));
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		ASSERT_THAT(IsTrue(Def->Machines[0].Transitions[0].BlendCurve == static_cast<uint8>(EAlphaBlendOption::HermiteCubic), TEXT("curve")));
		ASSERT_THAT(IsTrue(Def->Machines[0].Transitions.Last().BlendCurve == static_cast<uint8>(EAlphaBlendOption::Linear), TEXT("default linear")));
		const FAniMantisNodeDesc& Idle = Def->Nodes[Def->FindNode(TEXT("IdleP"))];
		ASSERT_THAT(IsTrue(Idle.SyncRole == static_cast<uint8>(EAnimGroupRole::AlwaysFollower), TEXT("sync_role")));
		FAniMantisDiagnosticList Bad;
		ASSERT_THAT(IsFalse(Compile(Parts.ToString().Replace(TEXT("hermite_cubic"), TEXT("springy")), Bad).IsValid()));
	}

	TEST_METHOD(SyncValidIsAnOperand)
	{
		FV2Parts Parts;
		Parts.Nodes = Parts.Nodes.Replace(TEXT("when=\"Speed gt 3 and not Falling\""), TEXT("when=\"Speed gt 3 and sync_valid:Feet\""));
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		bool bFound = false;
		for (const FAniMantisMachineDesc& Machine : Def->Machines)
		{
			for (const FAniMantisTransitionDesc& Transition : Machine.Transitions)
			{
				for (const FAniMantisConditionTerm& Term : Transition.Condition)
				{
					bFound |= Term.Left.Kind == EAniMantisOperandKind::SyncValid && Term.Left.Name == FName(TEXT("Feet"));
				}
			}
		}
		ASSERT_THAT(IsTrue(bFound, TEXT("sync_valid:Feet parses to the operand")));
		Parts.Nodes = Parts.Nodes.Replace(TEXT("sync_valid:Feet"), TEXT("sync_valid:"));
		FAniMantisDiagnosticList Bad;
		ASSERT_THAT(IsFalse(Compile(Parts.ToString(), Bad).IsValid(), TEXT("no group")));
	}

	TEST_METHOD(PawnFacingYawCompiles)
	{
		FV2Parts Parts;
		Parts.Inputs += TEXT("\n    <float id=\"Facing\" source=\"pawn.facing_yaw\"/>");
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const int32 Input = Def->FindInput(TEXT("Facing"));
		ASSERT_THAT(IsTrue(Input != INDEX_NONE && Def->Inputs[Input].Source == EAniMantisInputSource::PawnFacingYaw));
	}

	TEST_METHOD(BoneSpaceEffectorIsTheBoneByDefault)
	{
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(WithNodes(TEXT("    <two_bone_ik id=\"Out\" source=\"IdleP\" bone=\"hand_l\" effector_space=\"bone\" effector_bone=\"ik_hand_l\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& Node = Def->Nodes[0];
		ASSERT_THAT(IsTrue(Node.EffectorBone == FName(TEXT("ik_hand_l")) && !Node.Effector.IsSet(), TEXT("no offset from the bone")));
	}
	ANIMANTIS_ROW(BoneSpaceNeedsABone, WithNodes(TEXT("    <two_bone_ik id=\"Out\" source=\"IdleP\" bone=\"hand_r\" effector=\"0 0 0\" effector_space=\"bone\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), MissingAttribute, TEXT("<two_bone_ik"))
	ANIMANTIS_ROW(EffectorNamesNoVector, WithNodes(TEXT("    <two_bone_ik id=\"Out\" source=\"IdleP\" bone=\"hand_r\" effector=\"Speed\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), UnresolvedReference, TEXT("<two_bone_ik"))
	TEST_METHOD(ModifyBoneCompiles)
	{
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(WithInputs(TEXT("    <vector id=\"Turn\" source=\"host\"/>"),
			TEXT("    <modify_bone id=\"Out\" source=\"M\" bone=\"hand_l\" rotation=\"Turn\"/>\n")
			TEXT("    <modify_bone id=\"M\" source=\"IdleP\" bone=\"hand_r\" translation=\"0 0 5\" mode=\"replace\" space=\"component\" alpha=\"0.5\"/>\n")
			TEXT("    <sequence id=\"IdleP\" asset=\"Idle\"/>")), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& Turn = Def->Nodes[0];
		ASSERT_THAT(IsTrue(Turn.Kind == EAniMantisNodeKind::ModifyBone && Turn.Name == TEXT("hand_l") && Turn.JointTarget.FirstInput != INDEX_NONE));
		ASSERT_THAT(IsTrue(!Turn.Effector.IsSet() && !Turn.bReplace && Turn.EffectorSpace == EAniMantisSpace::Bone && FMath::IsNearlyEqual(Turn.Alpha.Literal, 1.f)));
		const FAniMantisNodeDesc& Move = Def->Nodes[1];
		ASSERT_THAT(IsTrue(Move.Effector.Literal == FVector3f(0.f, 0.f, 5.f) && Move.bReplace && Move.EffectorSpace == EAniMantisSpace::Component));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Move.Alpha.Literal, 0.5f) && !Move.JointTarget.IsSet()));
	}

	ANIMANTIS_ROW(ModifyBoneNeedsAChannel, WithNodes(TEXT("    <modify_bone id=\"Out\" source=\"IdleP\" bone=\"hand_r\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), MissingAttribute, TEXT("<modify_bone"))
	ANIMANTIS_ROW(ModifyBoneMode, WithNodes(TEXT("    <modify_bone id=\"Out\" source=\"IdleP\" bone=\"hand_r\" rotation=\"0 0 10\" mode=\"set\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), InvalidEnum, TEXT("<modify_bone"))
	TEST_METHOD(CopyBoneCompiles)
	{
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(WithInputs(TEXT("    <float id=\"Weight\" source=\"host\"/>"),
			TEXT("    <copy_bone id=\"Out\" source=\"IdleP\" from=\"hand_r\" bone=\"ik_hand_l\" alpha=\"Weight\"/>\n")
			TEXT("    <sequence id=\"IdleP\" asset=\"Idle\"/>")), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& Copy = Def->Nodes[0];
		ASSERT_THAT(IsTrue(Copy.Kind == EAniMantisNodeKind::CopyBone && Copy.Name == TEXT("ik_hand_l") && Copy.EffectorBone == TEXT("hand_r")));
		ASSERT_THAT(IsTrue(Copy.Alpha.InputIndex != INDEX_NONE));
	}

	ANIMANTIS_ROW(CopyBoneNeedsFrom, WithNodes(TEXT("    <copy_bone id=\"Out\" source=\"IdleP\" bone=\"ik_hand_l\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), MissingAttribute, TEXT("<copy_bone"))
	TEST_METHOD(AimWeaponCompiles)
	{
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(WithInputs(TEXT("    <vector id=\"Aim\" source=\"host\"/>\n    <float id=\"Roll\" source=\"host\"/>"),
			TEXT("    <aim_weapon id=\"Out\" source=\"IdleP\" bone=\"ik_hand_r\" muzzle=\"30 0 4\" axis=\"1 0 0\" up=\"0 0 1\" pivot=\"-20 0 0\"")
			TEXT(" target=\"Aim\" chain=\"spine_04 spine_05\" chain_share=\"0.5\" limit=\"25\" roll=\"Roll\"/>\n")
			TEXT("    <sequence id=\"IdleP\" asset=\"Idle\"/>")), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& Aim = Def->Nodes[0];
		ASSERT_THAT(IsTrue(Aim.Kind == EAniMantisNodeKind::AimWeapon && Aim.Name == TEXT("ik_hand_r") && Aim.Bones.Num() == 2));
		ASSERT_THAT(IsTrue(Aim.Effector.FirstInput != INDEX_NONE && Aim.AimRoll.InputIndex != INDEX_NONE));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Aim.Limit, 25.f) && FMath::IsNearlyEqual(Aim.AimChainShare.Literal, 0.5f)));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Aim.AimPivot.Literal.X, -20.f) && FMath::IsNearlyEqual(Aim.JointTarget.Literal.X, 30.f)));
	}

	TEST_METHOD(SteadyBoneCompiles)
	{
		FAniMantisDiagnosticList Out;
		const FAniMantisDefinitionPtr Def = Compile(WithInputs(TEXT("    <float id=\"Damp\" source=\"host\"/>\n    <float id=\"Level\" source=\"host\"/>"),
			TEXT("    <steady_bone id=\"Out\" source=\"IdleP\" bone=\"pelvis\" amount=\"Damp\" side_amount=\"0.4\" height=\"60\"")
			TEXT(" height_alpha=\"Level\" half_life=\"0.3\" range=\"12\"/>\n")
			TEXT("    <sequence id=\"IdleP\" asset=\"Idle\"/>")), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& Steady = Def->Nodes[0];
		ASSERT_THAT(IsTrue(Steady.Kind == EAniMantisNodeKind::SteadyBone && Steady.Name == TEXT("pelvis")));
		ASSERT_THAT(IsTrue(Steady.SteadyAmount.InputIndex != INDEX_NONE && Steady.SteadyHeightAlpha.InputIndex != INDEX_NONE));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Steady.SteadySide.Literal, 0.4f) && FMath::IsNearlyEqual(Steady.SteadyHeight.Literal, 60.f)));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Steady.SteadyHalfLife, 0.3f) && FMath::IsNearlyEqual(Steady.SteadyRange, 12.f)));
	}

	ANIMANTIS_ROW(SteadyBoneLevelNeedsAHeight, WithNodes(TEXT("    <steady_bone id=\"Out\" source=\"IdleP\" bone=\"pelvis\" height_alpha=\"1\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), MissingAttribute, TEXT("<steady_bone"))
	ANIMANTIS_ROW(AimWeaponNeedsATarget, WithNodes(TEXT("    <aim_weapon id=\"Out\" source=\"IdleP\" bone=\"hand_r\" axis=\"1 0 0\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), MissingAttribute, TEXT("<aim_weapon"))
	ANIMANTIS_ROW(AimWeaponTargetSpace, WithNodes(TEXT("    <aim_weapon id=\"Out\" source=\"IdleP\" bone=\"hand_r\" axis=\"1 0 0\" target=\"0 0 0\" target_space=\"bone\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), InvalidEnum, TEXT("<aim_weapon"))
	ANIMANTIS_ROW(LookAtTargetOrAngles, WithNodes(TEXT("    <look_at id=\"Out\" source=\"IdleP\" bone=\"head\" yaw=\"10\" target=\"0 0 0\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), InvalidEnum, TEXT("<look_at"))

	TEST_METHOD(LayersAndInputPoseCompile)
	{
		FAniMantisDiagnosticList Out;
		FV2Parts Parts;
		Parts.Resources += TEXT("\n    <layer_graph id=\"Pistol\" path=\"Content/AniMantis/layers/pistol.xml\"/>\n    <layer_graph id=\"Rifle\" path=\"/Game/AniMantis/GA_rifle.GA_rifle\"/>");
		Parts.Nodes = TEXT("    <inertialize id=\"Out\" source=\"Arms\"/>\n")
			TEXT("    <layer id=\"Arms\" graph=\"Pistol\" source=\"Legs\" blend=\"0.2\"/>\n")
			TEXT("    <layer id=\"Legs\" source=\"In\"/>\n")
			TEXT("    <input_pose id=\"In\"/>");
		const FAniMantisDefinitionPtr Def = Compile(Parts.ToString(), Out);
		ASSERT_THAT(IsTrue(Def.IsValid(), All(Out)));
		const FAniMantisNodeDesc& Arms = Def->Nodes[1];
		ASSERT_THAT(IsTrue(Arms.Kind == EAniMantisNodeKind::Layer && Arms.ChildA == 2 && FMath::IsNearlyEqual(Arms.BlendTime, 0.2f)));
		ASSERT_THAT(IsTrue(Def->Resources[Arms.ResourceIndex].Kind == EAniMantisResourceKind::Graph && Def->Resources[Arms.ResourceIndex].GraphPath == TEXT("Content/AniMantis/layers/pistol.xml")));
		ASSERT_THAT(IsTrue(Def->Resources[Arms.ResourceIndex + 1].GraphPath == TEXT("/Game/AniMantis/GA_rifle.GA_rifle")));
		ASSERT_THAT(IsTrue(Def->Nodes[2].ResourceIndex == INDEX_NONE && Def->Nodes[2].BlendTime == 0.f && Def->FindInputPose() == 3));
	}

	ANIMANTIS_ROW(RetargetNamesASequence, WithNodes(TEXT("    <retarget id=\"Out\" retargeter=\"Idle\"/>")), ResourceKindMismatch, TEXT("<retarget"))
	ANIMANTIS_ROW(RetargetWithoutRetargeter, WithNodes(TEXT("    <retarget id=\"Out\"/>")), MissingAttribute, TEXT("<retarget"))
	ANIMANTIS_ROW(LayerNamesASequence, WithNodes(TEXT("    <layer id=\"Out\" graph=\"Idle\"/>")), ResourceKindMismatch, TEXT("<layer"))
	ANIMANTIS_ROW(LayerBlendNeedsAnInertializer, WithNodes(TEXT("    <layer id=\"Out\" blend=\"0.2\"/>")), MissingInertializer, TEXT("<layer"))
	ANIMANTIS_ROW(TwoInputPoses, WithNodes(TEXT("    <blend2 id=\"Out\" a=\"A\" b=\"B\" alpha=\"0.5\"/>\n    <input_pose id=\"A\"/>\n    <input_pose id=\"B\"/>")), FanOut, TEXT("id=\"B\""))
	ANIMANTIS_ROW(LayerGraphPathEscapes, WithNodes(TEXT("    <layer id=\"Out\"/>")).Replace(TEXT("<control_rig id=\"Rig\""), TEXT("<layer_graph id=\"G\" path=\"../x.xml\"/>\n    <control_rig id=\"Rig\"")), PathTraversal, TEXT("<layer_graph"))
	ANIMANTIS_ROW(LayerGraphNeedsXml, WithNodes(TEXT("    <layer id=\"Out\"/>")).Replace(TEXT("<control_rig id=\"Rig\""), TEXT("<layer_graph id=\"G\" path=\"Content/x.txt\"/>\n    <control_rig id=\"Rig\"")), PathExtension, TEXT("<layer_graph"))
	ANIMANTIS_ROW(InputPoseTakesNoSource, WithNodes(TEXT("    <input_pose id=\"Out\" source=\"X\"/>")), UnknownAttribute, TEXT("<input_pose"))

	ANIMANTIS_ROW(StrideWarpNeedsScaleInManualMode, WithNodes(TEXT("    <stride_warp id=\"Out\" source=\"IdleP\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), MissingAttribute, TEXT("<stride_warp"))
	ANIMANTIS_ROW(StrideFootNeedsThreeBones, WithNodes(TEXT("    <stride_warp id=\"Out\" source=\"IdleP\" scale=\"Speed\" feet=\"ik_foot_l,foot_l\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), InvalidEnum, TEXT("<stride_warp"))
	ANIMANTIS_ROW(LookAtBadForward, WithNodes(TEXT("    <look_at id=\"Out\" source=\"IdleP\" bone=\"head\" forward=\"z\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), InvalidEnum, TEXT("<look_at"))
	ANIMANTIS_ROW(LookAtWithoutBones, WithNodes(TEXT("    <look_at id=\"Out\" source=\"IdleP\" bone=\"\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), EmptyList, TEXT("<look_at"))
	ANIMANTIS_ROW(NonCacheFanOutStillFails, WithNodes(TEXT("    <blend2 id=\"Out\" a=\"IdleP\" b=\"IdleP\" alpha=\"0.5\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), FanOut, TEXT("<blend2"))

	// Version gating: v1 documents keep the v1 catalogue.
	ANIMANTIS_ROW(V2ElementInV1IsUnknown, StandardXml().Replace(TEXT("    <sequence id=\"IdleP\" asset=\"Idle\"/>"), TEXT("    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <slot id=\"S\" source=\"IdleP\"/>")), UnknownElement, TEXT("<slot"))
	ANIMANTIS_ROW(V2SourceInV1IsInvalid, StandardXml().Replace(TEXT("source=\"host\" default=\"0.5\""), TEXT("source=\"pawn.is_falling\"")), InvalidSource, TEXT("pawn.is_falling"))
	ANIMANTIS_ROW(SyncInV1IsUnknown, StandardXml().Replace(TEXT("<sequence id=\"IdleP\" asset=\"Idle\"/>"), TEXT("<sequence id=\"IdleP\" asset=\"Idle\" sync=\"A\"/>")), UnknownAttribute, TEXT("sync="))

	// Conditions.
	ANIMANTIS_ROW(EmptyCondition, WithTransitions(TEXT("      <transition from=\"A\" to=\"B\" when=\"\"/>")), InvalidCondition, TEXT("<transition"))
	ANIMANTIS_ROW(UnknownOperand, WithTransitions(TEXT("      <transition from=\"A\" to=\"B\" when=\"Nope gt 1\"/>")), InvalidCondition, TEXT("<transition"))
	ANIMANTIS_ROW(DanglingAnd, WithTransitions(TEXT("      <transition from=\"A\" to=\"B\" when=\"Falling and\"/>")), InvalidCondition, TEXT("<transition"))
	ANIMANTIS_ROW(MissingRightOperand, WithTransitions(TEXT("      <transition from=\"A\" to=\"B\" when=\"Speed gt\"/>")), InvalidCondition, TEXT("<transition"))
	ANIMANTIS_ROW(TwoOperandsWithoutJoin, WithTransitions(TEXT("      <transition from=\"A\" to=\"B\" when=\"Speed Falling\"/>")), InvalidCondition, TEXT("<transition"))
	ANIMANTIS_ROW(TimeRemainingOfABlendSpaceState, WithTransitions(TEXT("      <transition from=\"*\" to=\"A\" when=\"time_remaining lt 1\"/>")), InvalidCondition, TEXT("<transition"))
	ANIMANTIS_ROW(SelfTransition, WithTransitions(TEXT("      <transition from=\"A\" to=\"A\" when=\"Falling\"/>")), InvalidCondition, TEXT("<transition"))
	ANIMANTIS_ROW(UnknownTargetState, WithTransitions(TEXT("      <transition from=\"A\" to=\"Z\" when=\"Falling\"/>")), UnresolvedReference, TEXT("<transition"))
	ANIMANTIS_ROW(BadMode, WithTransitions(TEXT("      <transition from=\"A\" to=\"B\" when=\"Falling\" mode=\"snap\"/>")), InvalidEnum, TEXT("<transition"))
	ANIMANTIS_ROW(NegativeBlend, WithTransitions(TEXT("      <transition from=\"A\" to=\"B\" when=\"Falling\" blend=\"-1\"/>")), InvalidNumber, TEXT("<transition"))
	ANIMANTIS_ROW(InertializeWithoutInertializer, WithTransitions(TEXT("      <transition from=\"A\" to=\"B\" when=\"Falling\" mode=\"inertialize\"/>")), MissingInertializer, TEXT("<transition"))

	// Machines and nodes.
	ANIMANTIS_ROW(MachineWithoutStates, WithNodes(TEXT("    <state_machine id=\"Out\">\n    </state_machine>")), EmptyList, TEXT("<state_machine"))
	ANIMANTIS_ROW(DuplicateState, WithTransitions(TEXT("      <state id=\"a\" pose=\"IdleP\"/>")), DuplicateId, TEXT("id=\"a\""))
	// A state named as a conduit declared before it.
	ANIMANTIS_ROW(StateAfterAConduitOfItsName, WithTransitions(TEXT("      <conduit id=\"C\"/>\n      <state id=\"C\" pose=\"JogP\"/>")), DuplicateId, TEXT("<state id=\"C\""))
	ANIMANTIS_ROW(StateInGraphIsMisplaced, WithNodes(TEXT("    <slot id=\"Out\" source=\"IdleP\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <state id=\"X\" pose=\"IdleP\"/>")), MisplacedElement, TEXT("<state "))
	ANIMANTIS_ROW(SharedStatePoseIsFanOut, WithTransitions(TEXT("")).Replace(TEXT("<state id=\"B\" pose=\"JogP\"/>"), TEXT("<state id=\"B\" pose=\"IdleP\"/>")).Replace(TEXT("    <blendspace id=\"JogP\" asset=\"Jog\" x=\"0\" y=\"Speed\"/>"), TEXT("")), FanOut, TEXT("<state_machine"))
	ANIMANTIS_ROW(UnknownEntry, WithTransitions(TEXT("")).Replace(TEXT("<state_machine id=\"Out\">"), TEXT("<state_machine id=\"Out\" entry=\"Q\">")), UnresolvedReference, TEXT("<state_machine"))
	ANIMANTIS_ROW(BadInertialKind, WithNodes(TEXT("    <inertialize id=\"Out\" source=\"IdleP\" kind=\"soft\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), InvalidEnum, TEXT("kind="))
	ANIMANTIS_ROW(LayeredWithoutBones, WithNodes(TEXT("    <layered id=\"Out\" base=\"IdleP\" layer=\"Two\" bone=\" \"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <sequence id=\"Two\" asset=\"Idle\"/>")), EmptyList, TEXT("<layered"))
	ANIMANTIS_ROW(NegativeDepth, WithNodes(TEXT("    <layered id=\"Out\" base=\"IdleP\" layer=\"Two\" bone=\"spine_01\" depth=\"-1\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>\n    <sequence id=\"Two\" asset=\"Idle\"/>")), InvalidNumber, TEXT("<layered"))
	ANIMANTIS_ROW(AimOffsetNamesASequence, WithNodes(TEXT("    <aim_offset id=\"Out\" asset=\"Idle\" base=\"IdleP\" x=\"0\" y=\"0\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), ResourceKindMismatch, TEXT("<aim_offset"))
	ANIMANTIS_ROW(ControlRigNamesASequence, WithNodes(TEXT("    <control_rig id=\"Out\" asset=\"Idle\" source=\"IdleP\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), ResourceKindMismatch, TEXT("id=\"Out\""))
	ANIMANTIS_ROW(BadRigVariable, WithNodes(TEXT("    <control_rig id=\"Out\" asset=\"Rig\" source=\"IdleP\" vars=\"NoValue\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), InvalidEnum, TEXT("id=\"Out\""))
	ANIMANTIS_ROW(RigVariableNamesNode, WithNodes(TEXT("    <control_rig id=\"Out\" asset=\"Rig\" source=\"IdleP\" vars=\"X=IdleP\"/>\n    <sequence id=\"IdleP\" asset=\"Idle\"/>")), InputKindMismatch, TEXT("id=\"Out\""))
	ANIMANTIS_ROW(BoolRemapIsUnknown, WithNodes(TEXT("    <sequence id=\"Out\" asset=\"Idle\"/>")).Replace(TEXT("<bool id=\"Falling\" source=\"pawn.is_falling\"/>"), TEXT("<bool id=\"Falling\" source=\"pawn.is_falling\" range_in=\"0 1\"/>")), UnknownAttribute, TEXT("<bool"))
	ANIMANTIS_ROW(BadBoolDefault, WithNodes(TEXT("    <sequence id=\"Out\" asset=\"Idle\"/>")).Replace(TEXT("<bool id=\"Falling\" source=\"pawn.is_falling\"/>"), TEXT("<bool id=\"Falling\" source=\"host\" default=\"1\"/>")), InvalidBool, TEXT("<bool"))
	ANIMANTIS_ROW(BadOwnerMember, WithNodes(TEXT("    <sequence id=\"Out\" asset=\"Idle\"/>")).Replace(TEXT("source=\"pawn.aim_pitch\""), TEXT("source=\"owner.1bad\"")), InvalidSource, TEXT("owner.1bad"))
};
#undef ANIMANTIS_ROW
#endif
