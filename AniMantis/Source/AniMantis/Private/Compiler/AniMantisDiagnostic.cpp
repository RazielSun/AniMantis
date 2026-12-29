// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Compiler/AniMantisDiagnostic.h"

const TCHAR* LexToString(EAniMantisDiagnosticCode Code)
{
#define ANIMANTIS_CODE(Name) case EAniMantisDiagnosticCode::Name: return TEXT(#Name);
	switch (Code)
	{
		ANIMANTIS_CODE(XmlMalformed) ANIMANTIS_CODE(XmlForbiddenConstruct) ANIMANTIS_CODE(XmlInvalidUtf8)
		ANIMANTIS_CODE(XmlDuplicateAttribute) ANIMANTIS_CODE(XmlText)
		ANIMANTIS_CODE(UnknownElement) ANIMANTIS_CODE(UnknownAttribute) ANIMANTIS_CODE(MisplacedElement)
		ANIMANTIS_CODE(MissingAttribute) ANIMANTIS_CODE(InvalidVersion) ANIMANTIS_CODE(DuplicateSection)
		ANIMANTIS_CODE(MissingGraph) ANIMANTIS_CODE(EmptyId) ANIMANTIS_CODE(DuplicateId)
		ANIMANTIS_CODE(UnresolvedReference) ANIMANTIS_CODE(InputKindMismatch) ANIMANTIS_CODE(ResourceKindMismatch)
		ANIMANTIS_CODE(InvalidBool) ANIMANTIS_CODE(InvalidNumber) ANIMANTIS_CODE(InvalidRemap)
		ANIMANTIS_CODE(InvalidSource) ANIMANTIS_CODE(InvalidCondition) ANIMANTIS_CODE(InvalidEnum) ANIMANTIS_CODE(EmptyList)
		ANIMANTIS_CODE(UnsupportedOnEngine)
		ANIMANTIS_CODE(MissingOutput) ANIMANTIS_CODE(MultipleOutputs) ANIMANTIS_CODE(Cycle)
		ANIMANTIS_CODE(FanOut) ANIMANTIS_CODE(Unreachable) ANIMANTIS_CODE(MissingInertializer)
		ANIMANTIS_CODE(LimitBytes) ANIMANTIS_CODE(LimitElements) ANIMANTIS_CODE(LimitDepth)
		ANIMANTIS_CODE(LimitAttributes) ANIMANTIS_CODE(LimitInputs) ANIMANTIS_CODE(LimitResources)
		ANIMANTIS_CODE(LimitNodes) ANIMANTIS_CODE(LimitIdLength) ANIMANTIS_CODE(LimitDiagnostics)
		ANIMANTIS_CODE(PathEmpty) ANIMANTIS_CODE(PathAbsolute) ANIMANTIS_CODE(PathTraversal)
		ANIMANTIS_CODE(PathExtension) ANIMANTIS_CODE(PathOutsideProject) ANIMANTIS_CODE(FileReadFailed) ANIMANTIS_CODE(GraphAssetNotFound)
		ANIMANTIS_CODE(ResourceNotFound) ANIMANTIS_CODE(ResourceWrongClass) ANIMANTIS_CODE(SkeletonMismatch)
		ANIMANTIS_CODE(SlotNotInSkeleton) ANIMANTIS_CODE(BoneNotFound) ANIMANTIS_CODE(NotAdditive)
		ANIMANTIS_CODE(OwnerMemberNotFound) ANIMANTIS_CODE(ComponentNotFound) ANIMANTIS_CODE(CurveNotFound) ANIMANTIS_CODE(BlendProfileNotFound)
		ANIMANTIS_CODE(LayerInputNotInHost) ANIMANTIS_CODE(LayerDepth) ANIMANTIS_CODE(SourceNotTicking)
		ANIMANTIS_CODE(MeshNotEligible) ANIMANTIS_CODE(ComponentConflict) ANIMANTIS_CODE(ActivationRefused)
		ANIMANTIS_CODE(ReloadFailed) ANIMANTIS_CODE(ReloadRecoveryFailed) ANIMANTIS_CODE(NotActive)
		ANIMANTIS_CODE(HostInputRejected) ANIMANTIS_CODE(LayerNotFound) ANIMANTIS_CODE(InitFailed) ANIMANTIS_CODE(LayerBuildFailed)
	}
#undef ANIMANTIS_CODE
	return TEXT("Unknown");
}

FString FAniMantisDiagnostic::ToString() const
{
	const FString Where = Column > 0 ? FString::Printf(TEXT("%d:%d"), Line, Column) : FString::FromInt(Line);
	FString Result = FString::Printf(TEXT("%s:%s: %s: %s"), *SourcePath, *Where,
		Severity == EAniMantisSeverity::Error ? TEXT("error") : TEXT("warning"), LexToString(Code));
	if (!NodeId.IsNone())
	{
		Result += FString::Printf(TEXT(" [%s]"), *NodeId.ToString());
	}
	if (!Message.IsEmpty())
	{
		Result += TEXT(": ") + Message;
	}
	return Result;
}

void FAniMantisDiagnosticList::Reset(int32 InMax)
{
	Max = FMath::Max(1, InMax);
	Items.Reset();
}

bool FAniMantisDiagnosticList::Add(FAniMantisDiagnostic Diagnostic)
{
	if (Items.Num() >= Max)
	{
		return false;
	}
	if (Items.Num() == Max - 1)
	{
		Diagnostic.Severity = EAniMantisSeverity::Error;
		Diagnostic.Code = EAniMantisDiagnosticCode::LimitDiagnostics;
		Diagnostic.Message = FString::Printf(TEXT("more than %d diagnostics; the rest are dropped"), Max - 1);
		Items.Add(MoveTemp(Diagnostic));
		return false;
	}
	Items.Add(MoveTemp(Diagnostic));
	return true;
}

bool FAniMantisDiagnosticList::HasErrors() const
{
	return Items.ContainsByPredicate([](const FAniMantisDiagnostic& Item) { return Item.Severity == EAniMantisSeverity::Error; });
}

bool FAniMantisDiagnosticList::IsTruncated() const
{
	return Items.Num() > 0 && Items.Last().Code == EAniMantisDiagnosticCode::LimitDiagnostics;
}
