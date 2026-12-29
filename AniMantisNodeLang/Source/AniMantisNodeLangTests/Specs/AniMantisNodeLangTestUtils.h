// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "CoreMinimal.h"
#include "Compiler/AniMantisCompiler.h"
#include "Compiler/AniMantisDefinition.h"
#include "HAL/FileManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include <type_traits>

namespace AniMantisNodeLangTest
{
	/** Text of one field, by type. */
	inline FString Text(const FAniMantisFloatBinding& B) { return FString::Printf(TEXT("%d:%g"), B.InputIndex, B.Literal); }
	inline FString Text(const FAniMantisVectorBinding& B) { return FString::Printf(TEXT("%d:%g,%g,%g"), B.FirstInput, B.Literal.X, B.Literal.Y, B.Literal.Z); }
	inline FString Text(const FVector2f& V) { return FString::Printf(TEXT("%g,%g"), V.X, V.Y); }
	inline FString Text(const FVector3f& V) { return FString::Printf(TEXT("%g,%g,%g"), V.X, V.Y, V.Z); }
	inline FString Text(const FName& N) { return N.ToString(); }
	inline FString Text(const float V) { return FString::Printf(TEXT("%g"), V); }
	inline FString Text(const FAniMantisRigVariable& V) { return FString::Printf(TEXT("%s:%s:%d"), *V.Name.ToString(), *Text(V.Value), V.VectorInput); }
	inline FString Text(const FAniMantisNodeDesc::FSetBlend& B);
	/** int32, uint8, bool and the enums. */
	template <typename T UE_REQUIRES(std::is_integral_v<T> || std::is_enum_v<T>)>
	FString Text(const T V) { return FString::FromInt(static_cast<int32>(V)); }
	template <typename T>
	FString Text(const TArray<T>& A)
	{
		FString R;
		for (const T& Item : A) R += Text(Item) + TEXT(",");
		return R;
	}
	inline FString Text(const FAniMantisNodeDesc::FSetBlend& B) { return FString::Printf(TEXT("%s>%s:%g"), *Text(B.From), *Text(B.To), B.Seconds); }

	/** Every semantic field of a definition; Line, SourcePath and SourceHash are excluded on purpose. */
	inline FString Fingerprint(const FAniMantisDefinition& D)
	{
		FString S = FString::Printf(TEXT("v%d/%d out=%d mask=%u host=%d\n"), D.FormatVersion, D.CatalogueVersion, D.OutputNode, D.SourceMask, D.bHostInertializer);
		auto P = [&S](const TCHAR* Name, const auto& Value) { S += FString(Name) + TEXT("=") + Text(Value) + TEXT(" "); };
		for (const FAniMantisInputDesc& I : D.Inputs)
		{
			S += TEXT("in ");
			P(TEXT("Id"), I.Id); P(TEXT("Source"), I.Source); P(TEXT("bBool"), I.bBool); P(TEXT("Edge"), I.Edge); P(TEXT("Default"), I.Default); P(TEXT("bRemap"), I.bRemap);
			P(TEXT("RangeIn"), I.RangeIn); P(TEXT("RangeOut"), I.RangeOut); P(TEXT("OwnerMember"), I.OwnerMember); P(TEXT("VectorComponent"), I.VectorComponent); P(TEXT("bSmoothed"), I.bSmoothed); P(TEXT("RiseHalfLife"), I.RiseHalfLife);
			P(TEXT("FallHalfLife"), I.FallHalfLife);
			S += TEXT("\n");
		}
		for (const FAniMantisResourceDesc& R : D.Resources)
		{
			S += FString::Printf(TEXT("res %s kind=%d %s %s\n"), *R.Id.ToString(), int32(R.Kind), *R.Path.ToString(), *R.GraphPath);
		}
		for (const FAniMantisNodeDesc& N : D.Nodes)
		{
			S += TEXT("node ");
			P(TEXT("Id"), N.Id); P(TEXT("Kind"), N.Kind); P(TEXT("ResourceIndex"), N.ResourceIndex); P(TEXT("bLoop"), N.bLoop); P(TEXT("PlayRate"), N.PlayRate); P(TEXT("X"), N.X);
			P(TEXT("Y"), N.Y); P(TEXT("Alpha"), N.Alpha); P(TEXT("ChildA"), N.ChildA); P(TEXT("ChildB"), N.ChildB); P(TEXT("StartPosition"), N.StartPosition); P(TEXT("SyncGroup"), N.SyncGroup);
			P(TEXT("SyncRole"), N.SyncRole); P(TEXT("Name"), N.Name); P(TEXT("Bones"), N.Bones); P(TEXT("BlendMask"), N.BlendMask); P(TEXT("AlphaCurve"), N.AlphaCurve); P(TEXT("AlphaScaleBias"), N.AlphaScaleBias);
			P(TEXT("bScale"), N.bScale); P(TEXT("Scale"), N.Scale); P(TEXT("Speed"), N.Speed); P(TEXT("StartAt"), N.StartAt); P(TEXT("bClipTarget"), N.bClipTarget); P(TEXT("bClipAdvance"), N.bClipAdvance);
			P(TEXT("bClipSpeed"), N.bClipSpeed); P(TEXT("bRepick"), N.bRepick); P(TEXT("RepickBlend"), N.RepickBlend); P(TEXT("PlayRateClamp"), N.PlayRateClamp); P(TEXT("WarpMinSpeed"), N.WarpMinSpeed); P(TEXT("WarpDistributedAlpha"), N.WarpDistributedAlpha);
			P(TEXT("WarpInterp"), N.WarpInterp); P(TEXT("WarpInterpInput"), N.WarpInterpInput); P(TEXT("BlendDepth"), N.BlendDepth); P(TEXT("bMeshSpaceRotation"), N.bMeshSpaceRotation); P(TEXT("LodThreshold"), N.LodThreshold); P(TEXT("MachineIndex"), N.MachineIndex);
			P(TEXT("InertialKind"), N.InertialKind); P(TEXT("RigVariables"), N.RigVariables); P(TEXT("bCopyCurves"), N.bCopyCurves); P(TEXT("Limit"), N.Limit); P(TEXT("ForwardAxis"), N.ForwardAxis); P(TEXT("LookAtBlend"), N.LookAtBlend);
			P(TEXT("ExtraResources"), N.ExtraResources); P(TEXT("DatabaseSetEnds"), N.DatabaseSetEnds); P(TEXT("SetBlends"), N.SetBlends); P(TEXT("DatabaseMask"), N.DatabaseMask); P(TEXT("Interrupt"), N.Interrupt); P(TEXT("BlendInput"), N.BlendInput);
			P(TEXT("HistoryBones"), N.HistoryBones); P(TEXT("HistoryCurves"), N.HistoryCurves); P(TEXT("HistoryInterval"), N.HistoryInterval); P(TEXT("BlendStackMaxBlends"), N.BlendStackMaxBlends); P(TEXT("BlendStackOption"), N.BlendStackOption); P(TEXT("BlendOverrideTime"), N.BlendOverrideTime);
			P(TEXT("BlendDepthMultiplier"), N.BlendDepthMultiplier); P(TEXT("BlendTime"), N.BlendTime); P(TEXT("PredictionSamples"), N.PredictionSamples); P(TEXT("PredictionInterval"), N.PredictionInterval); P(TEXT("HistorySamples"), N.HistorySamples); P(TEXT("ControllerYawRate"), N.ControllerYawRate);
			P(TEXT("PoseJumpWindow"), N.PoseJumpWindow); P(TEXT("ReselectHistory"), N.ReselectHistory); P(TEXT("SearchThrottle"), N.SearchThrottle); P(TEXT("PlayRateRange"), N.PlayRateRange); P(TEXT("bInertialBlend"), N.bInertialBlend); P(TEXT("bResetOnRelevant"), N.bResetOnRelevant);
			P(TEXT("MatchBlendProfile"), N.MatchBlendProfile); P(TEXT("Search"), N.Search); P(TEXT("bWarp"), N.bWarp); P(TEXT("WarpTranslation"), N.WarpTranslation); P(TEXT("WarpRotation"), N.WarpRotation); P(TEXT("bOffsetRoot"), N.bOffsetRoot);
			P(TEXT("OffsetRootHalfLife"), N.OffsetRootHalfLife); P(TEXT("OffsetRootHoldHalfLife"), N.OffsetRootHoldHalfLife); P(TEXT("OffsetRootMaxYaw"), N.OffsetRootMaxYaw); P(TEXT("OffsetRootTranslationHalfLife"), N.OffsetRootTranslationHalfLife); P(TEXT("OffsetRootTranslationHoldHalfLife"), N.OffsetRootTranslationHoldHalfLife); P(TEXT("OffsetRootMaxTranslation"), N.OffsetRootMaxTranslation);
			P(TEXT("Trajectory"), N.Trajectory); P(TEXT("bGraphMode"), N.bGraphMode); P(TEXT("SecondaryBones"), N.SecondaryBones); P(TEXT("StrideScaleMin"), N.StrideScaleMin); P(TEXT("StrideScaleMax"), N.StrideScaleMax); P(TEXT("StrideScaleInterp"), N.StrideScaleInterp);
			P(TEXT("Effector"), N.Effector); P(TEXT("EffectorSpace"), N.EffectorSpace); P(TEXT("EffectorBone"), N.EffectorBone); P(TEXT("JointTarget"), N.JointTarget); P(TEXT("JointSpace"), N.JointSpace); P(TEXT("JointBone"), N.JointBone);
			P(TEXT("bAllowStretch"), N.bAllowStretch); P(TEXT("bTakeRotation"), N.bTakeRotation); P(TEXT("AimAxis"), N.AimAxis); P(TEXT("AimUp"), N.AimUp); P(TEXT("AimPivot"), N.AimPivot); P(TEXT("AimKickLocation"), N.AimKickLocation);
			P(TEXT("AimKickRotation"), N.AimKickRotation); P(TEXT("AimChainShare"), N.AimChainShare); P(TEXT("AimRoll"), N.AimRoll); P(TEXT("SteadyAmount"), N.SteadyAmount); P(TEXT("SteadySide"), N.SteadySide); P(TEXT("SteadyHeight"), N.SteadyHeight);
			P(TEXT("SteadyHeightAlpha"), N.SteadyHeightAlpha); P(TEXT("SteadyHalfLife"), N.SteadyHalfLife); P(TEXT("SteadyRange"), N.SteadyRange); P(TEXT("bReplace"), N.bReplace); P(TEXT("bWorldGeometry"), N.bWorldGeometry); P(TEXT("FootSpeedThreshold"), N.FootSpeedThreshold);
			P(TEXT("FootUnplantRadius"), N.FootUnplantRadius); P(TEXT("FootUnplantAngle"), N.FootUnplantAngle); P(TEXT("FootReplantRadius"), N.FootReplantRadius); P(TEXT("FootReplantAngle"), N.FootReplantAngle); P(TEXT("FootUnalignSpeed"), N.FootUnalignSpeed); P(TEXT("FootUnplantStiffness"), N.FootUnplantStiffness);
			P(TEXT("FootPelvisMaxOffset"), N.FootPelvisMaxOffset); P(TEXT("FootPelvisStiffness"), N.FootPelvisStiffness); P(TEXT("FootMaxPenetration"), N.FootMaxPenetration); P(TEXT("FootStops"), N.FootStops); P(TEXT("FootStopUnplantRadius"), N.FootStopUnplantRadius); P(TEXT("FootStopReplantRadius"), N.FootStopReplantRadius);
			P(TEXT("FootStopUnplantStiffness"), N.FootStopUnplantStiffness); P(TEXT("FootContactCurves"), N.FootContactCurves); P(TEXT("ClipWarpCurve"), N.ClipWarpCurve); P(TEXT("ClipWarpDirection"), N.ClipWarpDirection); P(TEXT("ClipWarpSpine"), N.ClipWarpSpine); P(TEXT("ClipWarpFootRoot"), N.ClipWarpFootRoot);
			P(TEXT("ClipWarpFeet"), N.ClipWarpFeet); P(TEXT("ClipWarpInterp"), N.ClipWarpInterp); P(TEXT("ClipWarpThreshold"), N.ClipWarpThreshold); P(TEXT("bClipSteer"), N.bClipSteer); P(TEXT("ClipSteer"), N.ClipSteer); P(TEXT("ClipSteerOn"), N.ClipSteerOn);
			P(TEXT("ClipSteerTime"), N.ClipSteerTime); P(TEXT("ClipSteerLookAhead"), N.ClipSteerLookAhead); P(TEXT("ClipSteerMinSpeed"), N.ClipSteerMinSpeed); P(TEXT("ClipSteerBlend"), N.ClipSteerBlend); P(TEXT("bClipTurn"), N.bClipTurn); P(TEXT("ClipTurnOn"), N.ClipTurnOn);
			P(TEXT("ClipTurnCurve"), N.ClipTurnCurve); P(TEXT("ClipTurnLookAhead"), N.ClipTurnLookAhead); P(TEXT("bClipRate"), N.bClipRate); P(TEXT("ClipSpeed"), N.ClipSpeed); P(TEXT("ClipSpeedCurve"), N.ClipSpeedCurve); P(TEXT("ClipSpeedAlphaCurve"), N.ClipSpeedAlphaCurve);
			P(TEXT("bSimulateAll"), N.bSimulateAll); P(TEXT("bDistanceMatched"), N.bDistanceMatched);
			S += TEXT("\n");
		}
		for (const FAniMantisMachineDesc& M : D.Machines)
		{
			S += FString::Printf(TEXT("sm node=%d entry=%d\n"), M.Node, M.EntryState);
			for (const FAniMantisStateDesc& St : M.States) S += FString::Printf(TEXT("  state %s pose=%d\n"), *St.Id.ToString(), St.PoseNode);
			for (const FAniMantisTransitionDesc& T : M.Transitions)
			{
				S += FString::Printf(TEXT("  tr %d->%d blend=%g curve=%d inert=%d prof=%s:"), T.From, T.To, T.BlendTime, int32(T.BlendCurve), T.bInertialize, *T.BlendProfile.ToString());
				for (const FAniMantisConditionTerm& C : T.Condition)
				{
					S += FString::Printf(TEXT(" [%s%s%d:%d:%g:%s %d %d:%d:%g:%s]"), C.bOrBefore ? TEXT("|") : TEXT(""), C.bNot ? TEXT("!") : TEXT(""), int32(C.Left.Kind), C.Left.InputIndex, C.Left.Literal, *C.Left.Name.ToString(),
						int32(C.Compare), int32(C.Right.Kind), C.Right.InputIndex, C.Right.Literal, *C.Right.Name.ToString());
				}
				S += TEXT("\n");
			}
		}
		for (const FAniMantisVectorDesc& Vd : D.Vectors) S += FString::Printf(TEXT("vec %s %d\n"), *Vd.Id.ToString(), Vd.FirstInput);
		return S;
	}

	inline FString Join(const FAniMantisDiagnosticList& L)
	{
		FString S;
		for (const FAniMantisDiagnostic& D : L.Items) S += D.ToString() + TEXT("; ");
		return S;
	}

	/** Tests/Corpus of this plugin: <name>.xml and <name>.anim.ng pairs generated by Tools/am_convert.py. */
	inline FString CorpusDir()
	{
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("AniMantisNodeLang"));
		return Plugin ? Plugin->GetBaseDir() / TEXT("Tests/Corpus") : FString();
	}

	/**
	 * A corpus the project keeps outside the plugin, or empty: <dir>/AniMantisNodeLang/Tests/Corpus, where <dir> is
	 * `TemplatePortsDir` (project-relative) in the `[AniMantisTests]` section of the project's DefaultEngine.ini. Ports of
	 * the engine's template AnimBlueprints are derived from Epic content and are not part of the plugin; a project that
	 * has such ports names their folder there and the corpus specs check them too.
	 */
	inline FString ProjectCorpusDir()
	{
		FString Dir;
		if (!GConfig || !GConfig->GetString(TEXT("AniMantisTests"), TEXT("TemplatePortsDir"), Dir, GEngineIni) || Dir.IsEmpty())
		{
			return FString();
		}
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir(), Dir / TEXT("AniMantisNodeLang/Tests/Corpus"));
	}

	/** Every corpus pair as its path without extension: this plugin's corpus, then the project's (ProjectCorpusDir). */
	inline TArray<FString> CorpusNames()
	{
		TArray<FString> Paths;
		for (const FString& Dir : {CorpusDir(), ProjectCorpusDir()})
		{
			if (Dir.IsEmpty()) continue;
			TArray<FString> Files;
			IFileManager::Get().FindFiles(Files, *(Dir / TEXT("*.xml")), true, false);
			Files.Sort();
			for (const FString& F : Files) Paths.Add(Dir / FPaths::GetBaseFilename(F));
		}
		return Paths;
	}
}
