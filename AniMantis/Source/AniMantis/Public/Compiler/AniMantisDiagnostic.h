// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "CoreMinimal.h"

enum class EAniMantisSeverity : uint8
{
	Error,
	Warning,
};

/** Stable codes: explicit values, never renumbered. */
enum class EAniMantisDiagnosticCode : uint16
{
	XmlMalformed = 100,
	XmlForbiddenConstruct = 101,
	XmlInvalidUtf8 = 102,
	XmlDuplicateAttribute = 103,
	XmlText = 104,

	UnknownElement = 200,
	UnknownAttribute = 201,
	MisplacedElement = 202,
	MissingAttribute = 203,
	InvalidVersion = 204,
	DuplicateSection = 205,
	MissingGraph = 206,
	EmptyId = 207,
	DuplicateId = 208,
	UnresolvedReference = 209,
	InputKindMismatch = 210,
	ResourceKindMismatch = 211,
	InvalidBool = 212,
	InvalidNumber = 213,
	InvalidRemap = 214,
	InvalidSource = 215,
	// Version 2.
	InvalidCondition = 216,
	InvalidEnum = 217,
	EmptyList = 218,
	/** An attribute this engine version's stock node cannot honour (motion_matching warp before UE 5.8). */
	UnsupportedOnEngine = 219,

	MissingOutput = 300,
	MultipleOutputs = 301,
	Cycle = 302,
	FanOut = 303,
	Unreachable = 304,
	MissingInertializer = 305,

	LimitBytes = 400,
	LimitElements = 401,
	LimitDepth = 402,
	LimitAttributes = 403,
	LimitInputs = 404,
	LimitResources = 405,
	LimitNodes = 406,
	LimitIdLength = 407,
	LimitDiagnostics = 408,

	PathEmpty = 500,
	PathAbsolute = 501,
	PathTraversal = 502,
	PathExtension = 503,
	PathOutsideProject = 504,
	FileReadFailed = 505,
	GraphAssetNotFound = 506,

	ResourceNotFound = 600,
	ResourceWrongClass = 601,
	SkeletonMismatch = 602,
	SlotNotInSkeleton = 603,
	BoneNotFound = 604,
	NotAdditive = 605,
	OwnerMemberNotFound = 606,
	ComponentNotFound = 607,
	CurveNotFound = 608,
	BlendProfileNotFound = 609,
	/** A layer graph's input has no host input with the same id and kind. */
	LayerInputNotInHost = 610,
	/** Layer graphs nest too deep, or a graph links itself (directly or through other layers). */
	LayerDepth = 611,
	/** Warning: a retarget source mesh is hidden and does not tick its pose when unseen, so the copy would freeze. */
	SourceNotTicking = 612,

	MeshNotEligible = 700,
	ComponentConflict = 701,
	ActivationRefused = 702,
	ReloadFailed = 703,
	ReloadRecoveryFailed = 704,
	NotActive = 705,
	HostInputRejected = 706,
	/** LinkLayer named no layer node of the active graph. */
	LayerNotFound = 707,
	/** The anim instance re-initialized (another skeleton, a build failure) without the graph; the mesh is stalled. */
	InitFailed = 708,
	/** A linked layer graph prepared but did not build in the anim instance; the graph linked before runs on. */
	LayerBuildFailed = 709,
};

ANIMANTIS_API const TCHAR* LexToString(EAniMantisDiagnosticCode Code);

struct ANIMANTIS_API FAniMantisDiagnostic
{
	FString SourcePath;
	int32 Line = 0;
	/** 1-based column (characters) within the line; 0 = unknown. ToString prints line:column when set. */
	int32 Column = 0;
	FName NodeId;
	EAniMantisSeverity Severity = EAniMantisSeverity::Error;
	EAniMantisDiagnosticCode Code = EAniMantisDiagnosticCode::XmlMalformed;
	FString Message;

	FString ToString() const;
};

/** Bounded: at most Max entries, the last of a truncated list being a single LimitDiagnostics. */
struct ANIMANTIS_API FAniMantisDiagnosticList
{
	int32 Max = 32;
	TArray<FAniMantisDiagnostic> Items;

	/** Clears Items and clamps InMax to at least 1. */
	void Reset(int32 InMax);
	/** False when the entry was dropped or replaced by the LimitDiagnostics marker. */
	bool Add(FAniMantisDiagnostic Diagnostic);
	bool HasErrors() const;
	bool IsTruncated() const;
};
