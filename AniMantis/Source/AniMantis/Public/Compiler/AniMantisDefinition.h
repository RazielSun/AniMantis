// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "CoreMinimal.h"
#include "Misc/SecureHash.h"
#include "UObject/SoftObjectPath.h"

/** Immutable compiled graph: plain data, no UObject pointers, never mutated after compile. */

enum class EAniMantisInputSource : uint8
{
	PawnGroundSpeed,
	PawnVelocityYaw,
	Host,
	// Version 2.
	PawnIsFalling,
	PawnVerticalSpeed,
	PawnSpeed,
	PawnHasAcceleration,
	PawnShouldMove,
	PawnIsCrouching,
	PawnAimPitch,
	PawnAimYaw,
	PawnYawRate,
	/** 1 while the anim instance plays any montage. */
	AnimMontagePlaying,
	/** A bool or numeric UPROPERTY, or a parameterless BlueprintPure UFUNCTION, of the owning actor (OwnerMember). */
	OwnerMember,
	// Vector components: a <vector> input is three inputs (x y z); VectorComponent picks one.
	/** Velocity (cm/s), world space. */
	PawnVelocityVector,
	/** Character movement current acceleration (else last input vector), world space. */
	PawnAccelerationVector,
	/** Actor location, world space. */
	PawnLocation,
	/** The view point (player camera or actor eyes) plus 100 m along the view direction, world space. */
	PawnAimPoint,
	/**
	 * Turn in place: degrees the mesh lags the actor's yaw. Standing, it takes the opposite of every actor turn
	 * (feet stay planted, rotate_root applies it); turn animations consume it through their TurnYawWeight /
	 * RemainingTurnYaw curves; moving or falling blends it to 0. Clamped to +-120.
	 */
	PawnRootYawOffset,
	/** Distance matching: cm to where ground movement will stop when braking (0 while accelerating or still). */
	PawnStopDistance,
	/** Distance matching: ground distance covered since the pawn started to move (reset when it stops). */
	PawnDistanceTraveled,
	/** The skeletal mesh component's world yaw (the capsule's turned by the mesh's relative yaw): where the body should
	 *  face for a pawn whose capsule turns at gameplay speed (motion_matching clip_steer). */
	PawnFacingYaw,
};

/** A <bool> with edge="rise"/"fall" is 1 only on the update where its source turned on/off. */
enum class EAniMantisEdge : uint8
{
	None,
	Rise,
	Fall,
};

struct FAniMantisInputDesc
{
	FName Id;
	EAniMantisInputSource Source = EAniMantisInputSource::Host;
	/** A <bool> input: values are 0 or 1 and remap is not allowed. */
	bool bBool = false;
	EAniMantisEdge Edge = EAniMantisEdge::None;
	float Default = 0.f;
	bool bRemap = false;
	FVector2f RangeIn = FVector2f::ZeroVector;
	FVector2f RangeOut = FVector2f::ZeroVector;
	/** OwnerMember only: the member name after "owner.". */
	FName OwnerMember;
	/** One of the three inputs of a <vector> (0 x, 1 y, 2 z), else INDEX_NONE. */
	int32 VectorComponent = INDEX_NONE;
	/** <float rise fall>: the value follows its source with these half-lives (seconds) while the source is above / below
	 *  it (alpha = 1 - 2^(-dt / half_life) per update, on the anim worker); 0 follows at once. Only with bSmoothed. */
	bool bSmoothed = false;
	float RiseHalfLife = 0.f;
	float FallHalfLife = 0.f;
	int32 Line = 0;
};

/** A <vector> input: inputs FirstInput .. FirstInput + 2 hold x, y, z. */
struct FAniMantisVectorDesc
{
	FName Id;
	int32 FirstInput = INDEX_NONE;
};

enum class EAniMantisResourceKind : uint8
{
	Sequence,
	BlendSpace,
	ControlRig,
	/** A UPoseSearchDatabase (motion matching). */
	PoseDatabase,
	/** A UPhysicsAsset (rigid_body override). */
	PhysicsAsset,
	/** A UMirrorDataTable (mirror). */
	MirrorTable,
	/** Another AniMantis graph (a layer's default graph): GraphPath, not Path. */
	Graph,
	/** A UIKRetargeter (retarget). */
	Retargeter,
};

struct FAniMantisResourceDesc
{
	FName Id;
	EAniMantisResourceKind Kind = EAniMantisResourceKind::Sequence;
	FSoftObjectPath Path;
	/** Graph resources: a project-relative XML file or a graph asset object path. */
	FString GraphPath;
	int32 Line = 0;
};

/** Either a declared input (InputIndex) or, when INDEX_NONE, a literal. */
struct FAniMantisFloatBinding
{
	int32 InputIndex = INDEX_NONE;
	float Literal = 0.f;

	bool operator==(const FAniMantisFloatBinding& Other) const
	{
		return InputIndex == Other.InputIndex && Literal == Other.Literal;
	}
};

/** Either a <vector> input (FirstInput: its x input) or, when INDEX_NONE, a literal. */
struct FAniMantisVectorBinding
{
	int32 FirstInput = INDEX_NONE;
	FVector3f Literal = FVector3f::ZeroVector;

	bool IsSet() const { return FirstInput != INDEX_NONE || !Literal.IsZero(); }
};

/** Where a two_bone_ik target lives: world, component, or the space of a bone named alongside. */
enum class EAniMantisSpace : uint8
{
	World,
	Component,
	Bone,
};

enum class EAniMantisNodeKind : uint8
{
	Sequence,
	BlendSpace,
	Blend2,
	// Version 2.
	StateMachine,
	Slot,
	Layered,
	Additive,
	AimOffset,
	Inertialize,
	ControlRig,
	CopyPose,
	LookAt,
	Cache,
	MotionMatching,
	StrideWarp,
	OrientationWarp,
	LegIK,
	TwoBoneIK,
	RotateRoot,
	RigidBody,
	Mirror,
	/** A linked layer: runs another graph (swappable at runtime); ChildA, if any, is that graph's input pose. */
	Layer,
	/** In a layer graph: the pose its layer node passes in (the reference pose when the graph runs on its own). */
	InputPose,
	/** Retargets the pose of another skeletal mesh (attach parent or a named component) through an IK Retargeter. */
	Retarget,
	/** The additive identity pose: the source of a slot that plays additive montages (applied by an additive node). */
	AdditiveIdentity,
	/** Stock Transform (Modify) Bone on Name: Effector = translation, JointTarget = rotation (pitch yaw roll),
	 *  EffectorSpace = their space, bReplace = replace instead of add. */
	ModifyBone,
	/** Stock Copy Bone: EffectorBone's component-space translation and rotation onto Name. */
	CopyBone,
	/** Stock Foot Placement: SecondaryBones = fk,ball,ik per leg, Bones[0] the pelvis, Name the IK
	 *  foot root; FootSpeedThreshold / FootUnplantRadius / FootUnplantAngle its plant settings, bWorldGeometry traces. */
	FootPlacement,
	/** One of several clips (ExtraResources), picked by X when the node becomes relevant (or every update with
	 *  bRepick, inertialized over RepickBlend), played at PlayRate, matched to Speed, or distance matched: Y = distance
	 *  to a target (stop, pivot), Alpha = distance this update (start; then pivot past its target). */
	ClipPlayer,
	/** Stock Hand IK Retargeting: SecondaryBones = fk right, fk left, ik right, ik left; Bones = the IK bones it moves;
	 *  X = the FK weight (0 = follow the left IK hand, 1 = the right). */
	HandIKRetarget,
	/** A blend stack the game drives: plays the clips the host hands it
	 *  (UAniMantisGraphComponent::PlayBlendStack), each blended in over the ones before. Its stock pose history, trajectory
	 *  and offset root are motion_matching's. ResourceIndex: an optional mirror table; PlayRate the current clip's. */
	BlendStack,
	/** Points a weapon's bore at a target (aim_weapon): Name is the bone the weapon hangs on, Effector the target
	 *  (EffectorSpace world or component), JointTarget the muzzle and AimAxis the bore in Name's space, AimUp the weapon's
	 *  top, AimPivot the point it turns about (stock or wrist). Bones: an optional chain that takes AimChainShare of the
	 *  turn first. Limit caps the bone's own turn (0: the bone is left to the chain). AimRoll levels the top; the kick
	 *  (AimKickLocation, AimKickRotation, component space) is added about the pivot after the aim, at full weight. */
	AimWeapon,
	/** Steadies a bone's location (steady_bone): Name is the bone (the pelvis). A running mean of its component-space
	 *  location follows it with SteadyHalfLife; SteadyAmount of the vertical swing about the mean and SteadySide of the
	 *  horizontal one are removed, saturating at SteadyRange (range * tanh(swing / range)). SteadyHeightAlpha moves the mean's height to
	 *  SteadyHeight (component space). Alpha weighs all three. Follow it with leg IK so the feet stay planted. */
	SteadyBone,
};

/** motion_matching trajectory="movement|path|host". */
enum class EAniMantisTrajectorySource : uint8
{
	Movement,
	Path,
	/** The game writes the whole trajectory (UAniMantisGraphComponent::SetHostTrajectory), e.g. a generated
	 *  trajectory corrected by world collisions; the pose history only records the pose. */
	Host,
};

/** dead: extrapolate the old pose with decaying velocity (dead blending); freeze: crossfade from the frozen old pose. */
enum class EAniMantisInertialKind : uint8
{
	Dead,
	Freeze,
	/** The stock FAnimNode_Inertialization (an AnimBlueprint's Inertialization node, given folded node data). */
	Stock,
};

/** One control rig variable set from a binding every update. */
struct FAniMantisRigVariable
{
	FName Name;
	FAniMantisFloatBinding Value;
	/** A vector variable (FVector) bound to a <vector> input: its x input; else INDEX_NONE (a float or bool variable). */
	int32 VectorInput = INDEX_NONE;
};

struct FAniMantisNodeDesc
{
	FName Id;
	EAniMantisNodeKind Kind = EAniMantisNodeKind::Sequence;
	int32 Line = 0;
	int32 ResourceIndex = INDEX_NONE;
	bool bLoop = true;
	FAniMantisFloatBinding PlayRate{INDEX_NONE, 1.f};
	FAniMantisFloatBinding X;
	FAniMantisFloatBinding Y;
	/** Blend2 alpha, and the alpha of layered, additive, aim_offset and control_rig (default 1 there). */
	FAniMantisFloatBinding Alpha;
	/** Blend2: a/b. Slot, inertialize, control_rig: ChildA is the source. Layered: base/layer. Additive: base/additive. AimOffset: base. */
	int32 ChildA = INDEX_NONE;
	int32 ChildB = INDEX_NONE;

	// Version 2 fields.
	/** Sequence: start position in seconds. */
	float StartPosition = 0.f;
	/** Sequence/blendspace: sync group name (NAME_None = no sync). */
	FName SyncGroup;
	/** sync_role: the player's EAnimGroupRole in its group (0 CanBeLeader, 1 AlwaysFollower, 2 AlwaysLeader,
	 *  3 TransitionLeader, 4 TransitionFollower). */
	uint8 SyncRole = 0;
	/** Slot name, or the copy_pose / retarget source component name (NAME_None = attached parent). */
	FName Name;
	/** Layered: branch bones and blend depth; mesh-space rotation blend; or a blend mask (a skeleton blend profile). */
	TArray<FName> Bones;
	FName BlendMask;
	/** Skeletal controls: alpha read from this animation curve (stock AlphaInputType Curve) through AlphaScaleBias
	 *  (scale, bias). None: the alpha binding. */
	FName AlphaCurve;
	FVector2f AlphaScaleBias = FVector2f(1.f, 0.f);
	/** ModifyBone: scale (replace or additive by bReplace) when bScale. */
	bool bScale = false;
	FVector3f Scale = FVector3f(1.f, 1.f, 1.f);
	/** ClipPlayer: which distance inputs it has, speed matching, re-picking, the clamps on the play rate it derives. */
	FAniMantisFloatBinding Speed;
	/** ClipPlayer: the time it starts from when it becomes relevant (number or input). */
	FAniMantisFloatBinding StartAt;
	bool bClipTarget = false;
	bool bClipAdvance = false;
	bool bClipSpeed = false;
	bool bRepick = false;
	float RepickBlend = 0.2f;
	FVector2f PlayRateClamp = FVector2f(-1.f, -1.f);
	/** OrientationWarp: MinRootMotionSpeedThreshold and DistributedBoneOrientationAlpha (negative: the stock default). */
	float WarpMinSpeed = -1.f;
	float WarpDistributedAlpha = -1.f;
	/** orientation_warp interp: RotationInterpSpeed, a number or an input (literal negative: the stock 10; 0: no
	 *  smoothing). */
	float WarpInterp = -1.f;
	FAniMantisFloatBinding WarpInterpInput;
	int32 BlendDepth = 0;
	bool bMeshSpaceRotation = true;
	/** Stock LOD threshold: the node is skipped above this LOD (INDEX_NONE = always on). */
	int32 LodThreshold = INDEX_NONE;
	/** StateMachine: index into FAniMantisDefinition::Machines. */
	int32 MachineIndex = INDEX_NONE;
	EAniMantisInertialKind InertialKind = EAniMantisInertialKind::Dead;
	TArray<FAniMantisRigVariable> RigVariables;
	/** copy_pose: copy curves too. */
	bool bCopyCurves = true;
	/** look_at: total yaw/pitch limit in degrees, and the mesh's forward axis in component space (0 +Y, 1 +X, 2 -Y, 3 -X). */
	float Limit = 90.f;
	uint8 ForwardAxis = 0;
	/** look_at only: seconds to move its effective alpha from zero to one (zero keeps the authored alpha direct). */
	float LookAtBlend = 0.f;
	/** motion_matching: further databases after ResourceIndex, blend time, generated trajectory sampling. */
	TArray<int32> ExtraResources;
	/**
	 * motion_matching: database sets (`database="A B; C D"`), as the running count of databases at the end of each set
	 * over ResourceIndex + ExtraResources. Empty: every database is a set of its own (database_input picks one).
	 */
	TArray<int32> DatabaseSetEnds;
	/** motion_matching set_blend: the blend of the reselection a database set change forces, by from / to set (empty
	 *  list: any set); the first rule that matches wins, else BlendTime. */
	struct FSetBlend
	{
		TArray<int32> From;
		TArray<int32> To;
		float Seconds = 0.2f;
	};
	TArray<FSetBlend> SetBlends;
	/**
	 * motion_matching database_mask: any combination of the
	 * databases, as bits of inputs: database N (in `database` order over ResourceIndex + ExtraResources) is searched
	 * while bit N % 24 of input N / 24 is set (24 bits: a float holds them exactly). Empty: no mask.
	 */
	TArray<FAniMantisFloatBinding> DatabaseMask;
	/** motion_matching interrupt (> 0.5: a database change interrupts the continuing pose;
	 *  else only a better pose does). Read with database_mask. */
	FAniMantisFloatBinding Interrupt{INDEX_NONE, 0.f};
	/** motion_matching blend as an input: the blend of every reselection, read each update.
	 *  Unbound: BlendTime. */
	FAniMantisFloatBinding BlendInput{INDEX_NONE, 0.2f};
	/** motion_matching / blend_stack pose history: the bones and curves it records (empty: the stock defaults) and its
	 *  sampling interval (seconds, 0 every update; negative: the stock 0.04). */
	TArray<FName> HistoryBones;
	TArray<FName> HistoryCurves;
	float HistoryInterval = -1.f;
	/** blend_stack: MaxActiveBlends. blend_stack / motion_matching: the blend curve (EAlphaBlendOption),
	 *  MaxBlendInTimeToOverrideAnimation and PlayerDepthBlendInTimeMultiplier. */
	int32 BlendStackMaxBlends = 4;
	uint8 BlendStackOption = 0;
	float BlendOverrideTime = 0.f;
	float BlendDepthMultiplier = 1.f;
	float BlendTime = 0.2f;
	int32 PredictionSamples = 8;
	float PredictionInterval = 0.4f;
	int32 HistorySamples = 10;
	/** motion_matching controller_yaw_rate: the stock FPoseSearchTrajectoryData::MaxControllerYawRate (degrees per
	 *  second the camera's turning may rotate the predicted facing and acceleration; negative = unclamped). 0 for a
	 *  pawn that turns to its movement, whose camera turning alone must not predict a turn. */
	float ControllerYawRate = 70.f;
	/** motion_matching: the stock matcher's settings (FAnimNode_MotionMatching, same defaults). PoseJumpWindow is
	 *  PoseJumpThresholdTime (min, max seconds from the continuing pose), PlayRateRange the PlayRate interval, Search
	 *  bShouldSearch (a bool binding, applied every update), MatchBlendProfile a blend profile of the mesh's skeleton.
	 *  Warp: UE 5.8 only (bEnableWarp and its ratios). */
	FVector2f PoseJumpWindow = FVector2f::ZeroVector;
	float ReselectHistory = 0.3f;
	float SearchThrottle = 0.f;
	FVector2f PlayRateRange = FVector2f(1.f, 1.f);
	bool bInertialBlend = false;
	bool bResetOnRelevant = true;
	FName MatchBlendProfile;
	FAniMantisFloatBinding Search{INDEX_NONE, 1.f};
	bool bWarp = false;
	float WarpTranslation = 1.f;
	float WarpRotation = 1.f;
	/** motion_matching offset_root: an offset root between the matcher and its pose history (yaw
	 *  only). The mesh's root keeps its world yaw when the actor turns and turns by the matched clips' root motion; the
	 *  history records that root, so the matcher's query sees the mesh still to turn and picks a turn clip. Alpha: the
	 *  hold binding (> 0.5: only the clips turn the root, consuming the offset; else the offset also decays by
	 *  OffsetRootHalfLife). OffsetRootMaxYaw clamps it (degrees). */
	bool bOffsetRoot = false;
	/** Negative: offset_root_mode accumulate (never decays). */
	float OffsetRootHalfLife = 0.12f;
	/** Held, the offset decays by this too (0: only the clips turn it). */
	float OffsetRootHoldHalfLife = 0.f;
	float OffsetRootMaxYaw = 90.f;
	/** Translation too, by this half-life (0: off) within OffsetRootMaxTranslation cm. */
	float OffsetRootTranslationHalfLife = 0.f;
	/** Y: offset_root_release (> 0.5: both offsets return quickly). Held (still), the translation's half-life instead (0: the same). */
	float OffsetRootTranslationHoldHalfLife = 0.f;
	float OffsetRootMaxTranslation = 40.f;
	/** motion_matching trajectory (M3): Movement = the stock pose history generates it from the character movement;
	 *  Path = AniMantis predicts it along the navigation path (or the host path) and feeds it to the pose history. */
	EAniMantisTrajectorySource Trajectory = EAniMantisTrajectorySource::Movement;
	/** stride_warp / orientation_warp: graph mode reads root motion; manual mode reads X (speed / angle). Bones: the
	 *  pelvis (stride) or spine (orientation); Name: the IK foot root; SecondaryBones: IK/FK/thigh triples (stride) or
	 *  IK feet (orientation). */
	bool bGraphMode = false;
	TArray<FName> SecondaryBones;
	/** stride_warp: the stock StrideScaleModifier -- the stride scale clamped to [StrideScaleMin, StrideScaleMax] when
	 *  StrideScaleMax > 0, and moved towards its target at StrideScaleInterp per second when > 0. */
	float StrideScaleMin = 0.f;
	float StrideScaleMax = 0.f;
	float StrideScaleInterp = 0.f;
	/** two_bone_ik: Name is the IK (end) bone; the effector and the joint (pole) target, with their spaces and bones.
	 *  look_at: Effector is the optional world-space point to look at (instead of yaw / pitch). */
	FAniMantisVectorBinding Effector;
	EAniMantisSpace EffectorSpace = EAniMantisSpace::World;
	FName EffectorBone;
	FAniMantisVectorBinding JointTarget;
	EAniMantisSpace JointSpace = EAniMantisSpace::Bone;
	FName JointBone;
	bool bAllowStretch = false;
	bool bTakeRotation = false;
	/** aim_weapon: the bore, the weapon's top and the pivot in Name's space; the kick in component space (rotation as
	 *  pitch yaw roll); the chain's share of the turn and the roll-to-level weight. */
	FAniMantisVectorBinding AimAxis;
	FAniMantisVectorBinding AimUp;
	FAniMantisVectorBinding AimPivot;
	FAniMantisVectorBinding AimKickLocation;
	FAniMantisVectorBinding AimKickRotation;
	FAniMantisFloatBinding AimChainShare;
	FAniMantisFloatBinding AimRoll;
	/** steady_bone: the shares of the vertical and horizontal swing removed, the level height (component space, cm) and
	 *  its weight; the mean's half-life (seconds) and the swing (cm) at which the correction saturates. */
	FAniMantisFloatBinding SteadyAmount;
	FAniMantisFloatBinding SteadySide;
	FAniMantisFloatBinding SteadyHeight;
	FAniMantisFloatBinding SteadyHeightAlpha;
	float SteadyHalfLife = 0.2f;
	float SteadyRange = 10.f;
	/** modify_bone mode="replace" (default "additive"). */
	bool bReplace = false;
	/** rigid_body: EffectorSpace is the simulation space (Bone: the space of EffectorBone), Effector the external force,
	 *  ResourceIndex an optional physics asset; collide with the world, and simulate the Default bodies too. */
	bool bWorldGeometry = false;
	/** foot_placement: a foot slower than this (cm/s) plants; it unplants past the radius (cm) or angle (deg). */
	float FootSpeedThreshold = 60.f;
	float FootUnplantRadius = 35.f;
	float FootUnplantAngle = 45.f;
	/** foot_placement, the rest of the stock plant and interpolation settings (stock defaults): replant ratios, the
	 *  unalignment speed, the unplant spring's stiffness; pelvis max offset and stiffness and max ground penetration
	 *  (negative: stock). */
	float FootReplantRadius = 0.35f;
	float FootReplantAngle = 0.5f;
	float FootUnalignSpeed = 200.f;
	float FootUnplantStiffness = 250.f;
	float FootPelvisMaxOffset = -1.f;
	float FootPelvisStiffness = -1.f;
	float FootMaxPenetration = -1.f;
	/** foot_placement stops: while FootStops > 0.5 the unplant radius, replant radius ratio and
	 *  unplant stiffness are these (negative: unchanged). */
	FAniMantisFloatBinding FootStops;
	float FootStopUnplantRadius = -1.f;
	float FootStopReplantRadius = -1.f;
	float FootStopUnplantStiffness = -1.f;
	/** foot_placement contact curves, one per foot: the foot's speed is
	 *  (1 - contact) * 100 instead of the pose's root-motion speed. Empty: graph speed. */
	TArray<FName> FootContactCurves;
	/**
	 * motion_matching / blend_stack clip graph: run on every clip the stack plays, not on the
	 * blend. Orientation warping toward ClipWarpDirection (a world vector) by the clip's ClipWarpCurve at its own time;
	 * steering of the newest clip's root motion toward ClipSteer (world yaw of the mesh) while ClipSteerOn; turn steering
	 * (no procedural correction) while ClipTurnOn or by the clip's ClipTurnCurve; the clip's play rate matched to
	 * ClipSpeed by its ClipSpeedCurve. Off unless one of them is set.
	 */
	FName ClipWarpCurve;
	FAniMantisVectorBinding ClipWarpDirection;
	TArray<FName> ClipWarpSpine;
	/** The clip warp's IK foot root and feet (default the mannequin's ik_foot_root, ik_foot_l, ik_foot_r). */
	FName ClipWarpFootRoot;
	TArray<FName> ClipWarpFeet;
	float ClipWarpInterp = 10.f;
	float ClipWarpThreshold = 90.f;
	bool bClipSteer = false;
	FAniMantisFloatBinding ClipSteer;
	FAniMantisFloatBinding ClipSteerOn{INDEX_NONE, 1.f};
	float ClipSteerTime = 0.2f;
	float ClipSteerLookAhead = 2.f;
	float ClipSteerMinSpeed = 1.f;
	float ClipSteerBlend = 0.f;
	bool bClipTurn = false;
	FAniMantisFloatBinding ClipTurnOn{INDEX_NONE, 1.f};
	FName ClipTurnCurve;
	float ClipTurnLookAhead = 2.f;
	bool bClipRate = false;
	FAniMantisFloatBinding ClipSpeed;
	FName ClipSpeedCurve;
	FName ClipSpeedAlphaCurve;
	bool HasClipGraph() const { return !ClipWarpCurve.IsNone() || bClipSteer || bClipTurn || bClipRate; }
	bool bSimulateAll = false;
	/** sequence with distance: the time is where the curve Name equals X (distance matching), not played by time. */
	bool bDistanceMatched = false;
	// layer: ResourceIndex is the default graph (INDEX_NONE: none, the input pose passes through), ChildA the input pose,
	// BlendTime the inertial blend when the linked graph changes (0: instant).
};

enum class EAniMantisOperandKind : uint8
{
	Literal,
	Input,
	/** Seconds since the transition's source state became current. */
	StateTime,
	/** Asset length minus asset time of the source state's pose, which must be a sequence or blendspace. */
	TimeRemaining,
	/** 1 while the sync group Name can use marker-based sync (its leader has sync markers), else 0: the stock
	 *  transition rule SyncGroupNameToRequireValidMarkersRule. */
	SyncValid,
};

struct FAniMantisOperand
{
	EAniMantisOperandKind Kind = EAniMantisOperandKind::Literal;
	int32 InputIndex = INDEX_NONE;
	float Literal = 0.f;
	/** SyncValid: the sync group. */
	FName Name;
};

enum class EAniMantisCompare : uint8
{
	/** The left operand alone: true when greater than 0.5. */
	Truthy,
	Greater,
	GreaterEqual,
	Less,
	LessEqual,
	Equal,
	NotEqual,
};

/** `[not] left [op right]`. A term with bOrBefore starts a new disjunct: the condition is an OR of AND groups. */
struct FAniMantisConditionTerm
{
	FAniMantisOperand Left;
	EAniMantisCompare Compare = EAniMantisCompare::Truthy;
	FAniMantisOperand Right;
	bool bNot = false;
	bool bOrBefore = false;
};

struct FAniMantisStateDesc
{
	FName Id;
	int32 PoseNode = INDEX_NONE;
	int32 Line = 0;
};

struct FAniMantisTransitionDesc
{
	/** INDEX_NONE: from any state (from="*"). */
	int32 From = INDEX_NONE;
	int32 To = INDEX_NONE;
	TArray<FAniMantisConditionTerm> Condition;
	float BlendTime = 0.2f;
	bool bInertialize = false;
	/** An inertialized transition's blend profile: a profile of the mesh's skeleton (per bone blend time factors). */
	FName BlendProfile;
	/** curve: the crossfade's EAlphaBlendOption (default Linear; an AnimBlueprint transition's default is HermiteCubic). */
	uint8 BlendCurve = 0;
	int32 Line = 0;
};

struct FAniMantisMachineDesc
{
	int32 Node = INDEX_NONE;
	int32 EntryState = 0;
	TArray<FAniMantisStateDesc> States;
	/** Authored order is priority order. */
	TArray<FAniMantisTransitionDesc> Transitions;

	int32 FindState(FName Id) const
	{
		return States.IndexOfByPredicate([Id](const FAniMantisStateDesc& Item) { return Item.Id == Id; });
	}
};

struct FAniMantisDefinition
{
	int32 FormatVersion = 1;
	int32 CatalogueVersion = 2;
	FString SourcePath;
	FSHAHash SourceHash;
	TArray<FAniMantisInputDesc> Inputs;
	TArray<FAniMantisResourceDesc> Resources;
	/** Authored order. */
	TArray<FAniMantisNodeDesc> Nodes;
	TArray<FAniMantisMachineDesc> Machines;
	/** <vector> inputs, three entries of Inputs each. */
	TArray<FAniMantisVectorDesc> Vectors;
	int32 OutputNode = INDEX_NONE;
	/** <graph inertializer="host">: a layer graph whose inertialization requests the host graph receives (as an
	 *  AnimBlueprint's linked layer); its inertializing transitions need no <inertialize> of its own. */
	bool bHostInertializer = false;
	/** Bit per EAniMantisInputSource the inputs use (the compiler sets it; all bits for a hand-made definition): the
	 *  game-thread sampling skips what no input reads. */
	uint32 SourceMask = ~0u;

	bool UsesSource(const EAniMantisInputSource Source) const { return ((SourceMask >> static_cast<uint32>(Source)) & 1u) != 0; }

	int32 FindInput(FName Id) const
	{
		return Inputs.IndexOfByPredicate([Id](const FAniMantisInputDesc& Item) { return Item.Id == Id; });
	}

	/** The x input of a <vector>, else INDEX_NONE. */
	int32 FindVector(FName Id) const
	{
		const int32 Index = Vectors.IndexOfByPredicate([Id](const FAniMantisVectorDesc& Item) { return Item.Id == Id; });
		return Index == INDEX_NONE ? INDEX_NONE : Vectors[Index].FirstInput;
	}

	int32 FindNode(FName Id) const
	{
		return Nodes.IndexOfByPredicate([Id](const FAniMantisNodeDesc& Item) { return Item.Id == Id; });
	}

	/** Pose children of a node in a fixed order (a, b, then state poses); the topology checks and the runtime walk use it. */
	void GetChildren(int32 NodeIndex, TArray<int32, TInlineAllocator<8>>& Out) const
	{
		Out.Reset();
		const FAniMantisNodeDesc& Node = Nodes[NodeIndex];
		if (Node.Kind == EAniMantisNodeKind::StateMachine)
		{
			if (Machines.IsValidIndex(Node.MachineIndex))
			{
				for (const FAniMantisStateDesc& State : Machines[Node.MachineIndex].States)
				{
					Out.Add(State.PoseNode);
				}
			}
			return;
		}
		if (Node.ChildA != INDEX_NONE)
		{
			Out.Add(Node.ChildA);
		}
		// (A cache node is the only node more than one parent may name.)
		if (Node.ChildB != INDEX_NONE)
		{
			Out.Add(Node.ChildB);
		}
	}

	/** The input_pose node, else INDEX_NONE (a graph has at most one). */
	int32 FindInputPose() const
	{
		return Nodes.IndexOfByPredicate([](const FAniMantisNodeDesc& Item) { return Item.Kind == EAniMantisNodeKind::InputPose; });
	}

	bool IsAssetPlayer(int32 NodeIndex) const
	{
		return Nodes.IsValidIndex(NodeIndex)
			&& (Nodes[NodeIndex].Kind == EAniMantisNodeKind::Sequence || Nodes[NodeIndex].Kind == EAniMantisNodeKind::BlendSpace
				|| Nodes[NodeIndex].Kind == EAniMantisNodeKind::ClipPlayer);
	}

	/** The asset players a pose draws on (its children, and the states of a machine it is), depth first: an
	 *  AnimBlueprint's automatic rule reads the most relevant of them. Not into layers (their graphs are linked). */
	void CollectAssetPlayers(const int32 NodeIndex, TArray<int32>& Out) const
	{
		// Every visited node is remembered, not only players: this runs before cycle validation, and a pose that
		// reaches one node by two pins would otherwise branch exponentially.
		TSet<int32> Visited;
		CollectAssetPlayers(NodeIndex, Out, Visited, 0);
	}

private:
	void CollectAssetPlayers(const int32 NodeIndex, TArray<int32>& Out, TSet<int32>& Visited, const int32 Depth) const
	{
		bool bSeen = false;
		if (!Nodes.IsValidIndex(NodeIndex) || Depth > 64 || (Visited.Add(NodeIndex, &bSeen), bSeen))
		{
			return;
		}
		if (IsAssetPlayer(NodeIndex))
		{
			Out.AddUnique(NodeIndex);
			return;
		}
		const FAniMantisNodeDesc& Node = Nodes[NodeIndex];
		if (Node.Kind == EAniMantisNodeKind::StateMachine && Machines.IsValidIndex(Node.MachineIndex))
		{
			for (const FAniMantisStateDesc& State : Machines[Node.MachineIndex].States)
			{
				CollectAssetPlayers(State.PoseNode, Out, Visited, Depth + 1);
			}
		}
		CollectAssetPlayers(Node.ChildA, Out, Visited, Depth + 1);
		CollectAssetPlayers(Node.ChildB, Out, Visited, Depth + 1);
	}
};

using FAniMantisDefinitionRef = TSharedRef<const FAniMantisDefinition, ESPMode::ThreadSafe>;
using FAniMantisDefinitionPtr = TSharedPtr<const FAniMantisDefinition, ESPMode::ThreadSafe>;
