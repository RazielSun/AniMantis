# AniMantis XML v2

Version 2 extends [v1](xml_v1.md); everything v1 says still holds. A document opts in with `<animantis version="2">`.
A v1 document keeps the v1 catalogue exactly: any v2 element is `UnknownElement`, a v2 attribute `UnknownAttribute`,
a v2 source `InvalidSource`. Version `3` and up are `InvalidVersion`.

## Inputs

`<float>` as in v1, plus `<bool>`: same `id` / `source` / `default` rules, values are 0 or 1 (`> 0.5` from the source),
`default` is exactly `true` or `false` (`InvalidBool`), no remap. `edge="rise"` / `edge="fall"` (`InvalidEnum`) makes
the input 1 only on the update where the source turned on / off (for one-shot events such as a wall jump).

| Source | Value |
|---|---|
| `pawn.ground_speed`, `pawn.velocity_yaw`, `host` | as in v1 |
| `pawn.is_falling`, `pawn.is_crouching` | movement component state, 0/1 |
| `pawn.vertical_speed`, `pawn.speed` | velocity Z, velocity length (cm/s) |
| `pawn.has_acceleration` | character movement current acceleration (else last input vector) is not zero |
| `pawn.should_move` | the template rule: ground speed > 3 and has acceleration |
| `pawn.aim_pitch`, `pawn.aim_yaw` | base aim rotation minus actor rotation, normalized degrees |
| `pawn.yaw_rate` | actor yaw change per second (lean inputs) |
| `anim.montage_playing` | the anim instance plays any montage |
| `pawn.root_yaw_offset` | turn in place: degrees the mesh lags the actor; standing it takes the opposite of every actor turn, a playing turn clip consumes it through its `TurnYawWeight` / `RemainingTurnYaw` curves, moving or falling blends it to 0; clamped to +-120 |
| `pawn.stop_distance` | cm to where braking stops ground movement (stock `PredictGroundMovementStopLocation` with the movement component's braking); 0 while accelerating or still |
| `pawn.distance_traveled` | ground distance since the pawn started to move (reset when it stops) |
| `pawn.facing_yaw` | the skeletal mesh component's world yaw (degrees): the facing a `clip_steer` steers to when the capsule turns at gameplay speed |
| `owner.<Member>` | a bool / numeric / enum `UPROPERTY` of the owning actor, or a parameterless `BlueprintPure` or `const` `UFUNCTION` returning one (another function is `OwnerMemberNotFound`: it runs inside the anim update; called through `ProcessEvent` on every update of every instance: about a microsecond each, a Blueprint function runs the Blueprint VM; prefer a property for crowds), or a dotted property path through object and struct properties (`owner.CharacterMovement.Velocity.Z`, read as memory); bound at activation (`OwnerMemberNotFound`); segments are identifiers (`InvalidSource`) |

**Smoothed floats.** A v2 `<float>` may take `rise` and `fall` (seconds ≥ 0, `InvalidNumber`; on `<bool>` and `<vector>`
`UnknownAttribute`): half-lives with which the input follows its source (after `range_in` / `range_out`) while the source
is above / below the current value. Every anim update moves it by `alpha = 1 - 2^(-dt / half_life)` toward the source
(one half-life covers half of a step, at any update rate); a missing or zero half-life follows at once in that
direction. The smoothing runs in the anim update (on the worker with parallel animation); the game-thread readers
(control rig `vars`) see the value of the previous update. The first update after an initialization or
re-initialization starts at the source value; `AniMantis.Reload` (`Reload`, `ReloadGraph`) carries the smoothed values
over by input id. A layer graph reads its host's smoothed values; its own `rise` / `fall` apply only when it runs on its
own as a top-level graph.

**Host inputs from other plugins.** `UAniMantisAnimInstance::SetHostFloat`, `SetHostBool` and `SetHostVector(Id, Value)`
set a `host` input of the running graph (a vector: its `Id.x`, `Id.y`, `Id.z`, all or none); `HasHostInput(Id)` tells
whether the graph has it, `GetGraphComponent()` returns the component. They return false for an id the graph lacks and
log nothing, so a plugin may drive any graph that declares its inputs; being `UFUNCTION`s they can be called by name
(`FindFunction` + `ProcessEvent`) without a module dependency on AniMantis. Example: `docs/examples/talk_layer.xml`.

`<vector id source default>`: three inputs (`id.x`, `id.y`, `id.z`, host handles by those names or
`SetVectorInput`) that nodes name by `id`. Sources: `pawn.velocity`, `pawn.acceleration`, `pawn.location`,
`pawn.aim_point` (the view point plus 100 m along the view), `owner.<path>` (an `FVector` property or a path ending in
one: its `X` / `Y` / `Z` are read), `host` (`default="x y z"`). Wherever a node takes a vector, `"x y z"` is a literal.

## Resources

`<sequence>`, `<blendspace>` as in v1, plus `<control_rig id path>`: the rig's generated class (`..._C`) or, in the
editor, the rig asset; resolved to a `UControlRig` subclass (`ResourceWrongClass`). `<pose_database id path>`: a
`UPoseSearchDatabase` whose schema skeleton is compatible with the mesh (`ResourceWrongClass`, `SkeletonMismatch`);
build one with the editor console command `AniMantis.MakePoseDatabase <folder> <name> <skeleton> [base_bias=n]
[continuing_bias=n] [looping_bias=n] <clip|folder/wildcard>...`; the options set the database's search cost biases
(`BaseCostBias`, `ContinuingPoseCostBias`, `LoopingCostBias`; engine defaults 0, -0.01, -0.005; negative favours the
database, the continuing pose, looping clips).
`<physics_asset id path>`: a `UPhysicsAsset` (`rigid_body`). `<mirror_table id path>`: a `UMirrorDataTable` (`mirror`);
`AniMantis.MakeMirrorTable <folder> <name> <skeleton>` builds one from the skeleton's left / right names.
`<retargeter id path>`: a `UIKRetargeter` (`retarget`; `ResourceWrongClass`); its target skeleton is the mesh the
graph runs on, so it is not checked against it.
`<layer_graph id path>`: another AniMantis graph, the default graph of a `layer` node; `path` is a project-relative
`.xml` (checked like a graph path: `PathTraversal`, `PathExtension`, ...) or a graph asset object path (`/Game/...`).
It is compiled and resolved when the component links it, not by the resolver.

## Nodes

Pose children are named by id; every node is reached from the output exactly once (`FanOut`), except `cache`.

| Node | Attributes | Stock node / note |
|---|---|---|
| `sequence` | v1 + `sync` (group name), `start` (seconds ≥ 0), `distance` (input) + `curve` (default `Distance`) | `FAnimNode_SequencePlayer_Standalone`; `sync` = marker sync group; with `distance` the time is where the clip's curve first equals the input (distance matching; `CurveNotFound`) |
| `blendspace` | v1 + `sync` | `FAnimNode_BlendSpacePlayer_Standalone` |
| `clip_player` | `id`, `clips` (sequence resources, at least one: `EmptyList`, `ResourceKindMismatch`), `pick` (number or input: index into `clips`, rounded and clamped; default 0), `repick` (bool, default false), `repick_blend` (seconds ≥ 0, 0.2), `loop` (default **false**), `play_rate` (number or input, 1), `speed` (input: cm/s to match), `target` (input: cm to a target), `advance` (input: cm moved this update), `play_rate_clamp` (`min max`, 0 ≤ min < max), `curve` (`Distance`), `sync`, `start` (number or input: the time it starts from when it becomes relevant) | AniMantis node over `FAnimNode_SequencePlayer_Standalone`: sequence evaluators / players with distance matching. The clip is picked when the node becomes relevant and kept (`repick`: every update, a change inertialized over `repick_blend` through the `inertialize` above). Each update: `target` > 0 sets the time where the distance curve reads `-target` (DistanceMatchToTarget: stops, pivots); else `advance` moves the time on by that many cm of the curve, the effective rate clamped by `play_rate_clamp` (AdvanceTimeByDistanceMatching: starts, pivots past the turn); else it plays at `play_rate`, or with `speed` at speed / the clip's root-motion speed, clamped (SetPlayrateToMatchSpeed: cycles). `speed` with `target` / `advance` is `InvalidEnum`; distance inputs need the curve on every clip (`CurveNotFound`). Clips with turn curves (`TurnYawWeight`) feed turn in place |
| `state_machine` | `id`, `entry` (state id; default the first); children `state`, `transition` | AniMantis node |
| `slot` | `id`, `source`, `name` (default `DefaultSlot`; must be a skeleton slot: `SlotNotInSkeleton`) | `FAnimNode_Slot` (montages); a weight jump of a Sequencer section asks the `inertialize` above for 0.2 s (gameplay montages blend as authored) |
| `layered` | `id`, `base`, `layer`, `bone` (whitespace list, `EmptyList`, `BoneNotFound`) with `depth` (≥ 0), **or** `mask` (a blend-mask profile of the skeleton; not a blend-mask profile or absent: `BlendProfileNotFound`; with `bone`: `InvalidEnum`), `alpha`, `mesh_space_rotation` (default true), `lod` | `FAnimNode_LayeredBoneBlend` (branch filters, or blend-mask mode) |
| `additive` | `id`, `base`, `additive`, `alpha`, `lod` | `FAnimNode_ApplyAdditive` |
| `aim_offset` | `id`, `asset` (blendspace resource, must be additive: `NotAdditive`), `base`, `x`, `y`, `alpha`, `lod` | AniMantis node over the stand-alone blend space player |
| `inertialize` | `id`, `source`, `kind` = `dead` (default), `freeze` or `inertialization` (the stock Inertialization node, an AnimBlueprint's: quintic decay of the pose difference; given folded node data) | AniMantis dead blending; receives the stock inertialization request. Blends from the last evaluated pose: after more than 0.25 s of updates without evaluation (URO, an unrendered mesh that ticks only its pose, a server) that pose is dropped and a request switches at once |
| `control_rig` | `id`, `asset` (control_rig resource), `source`, `alpha`, `vars` (`Name=binding ...`), `lod` | `FAnimNode_ControlRig`; variables are set before every update |
| `copy_pose` | `id`, `component` (skeletal mesh name; default: attach parent), `curves` (default true) | `FAnimNode_CopyPoseFromMesh` (`ComponentNotFound`) |
| `retarget` | `id`, `retargeter` (retargeter resource), `component` (skeletal mesh name; default: the first skeletal mesh up the attach chain), `lod` | `FAnimNode_RetargetPoseFromMesh` — another skeleton's pose through an IK Retargeter (a visible character on a hidden leader that runs the locomotion graph). Leaf node. `ComponentNotFound` without a source; warning `SourceNotTicking` (612) when the source is hidden and does not tick its pose when unseen (set its `VisibilityBasedAnimTickOption` to `AlwaysTickPoseAndRefreshBones`) |
| `additive_identity` | `id` | AniMantis node: the additive identity pose — the source of a `slot` that plays additive montages, applied by an `additive` above it (`additive(base, slot(additive_identity))`). Leaf node |
| `look_at` | `id`, `source`, `bone` (list, parents first), `yaw`, `pitch` or `target` (vector: a world point; not both), `alpha`, `blend` (seconds >= 0, default 0), `limit` (degrees, default 90), `forward` (`y` default, `x`, `-y`, `-x`), `lod` | AniMantis node: the angles split over the bones in component space; positive `blend` moves effective alpha at a constant rate, so a full change takes exactly that duration |
| `aim_weapon` | `id`, `source`, `bone`, `axis` (vector: the bore in `bone`'s space), `target` (vector), `target_space` (`world` default, `component`), `muzzle` (vector: the bore's end in `bone`'s space), `pivot` (vector in `bone`'s space; default 0, the bone itself), `up` (vector: the weapon's top), `roll` (0..1: level `up` about the bore), `chain` (bone list, parents first) with `chain_share` (0..1), `limit` (degrees, default 30; 0 leaves the turn to the chain), `kick_location` / `kick_rotation` (vectors, component space; rotation as pitch yaw roll), `alpha`, `lod` | AniMantis node: turns the chain by its share (split evenly, each about its own joint), then `bone` about the pivot so the bore points at the target (three passes, the muzzle moves with the turn), capped at `limit`, then levels and adds the kick about the pivot. `alpha` weighs the aim and the roll, not the kick. A pivot off the bone moves it: give an IK target bone and solve the arm after (`two_bone_ik ... effector_bone`) |
| `steady_bone` | `id`, `source`, `bone`, `amount` (0..1: share of the vertical swing removed), `side_amount` (0..1: of the horizontal swing), `height` (cm, component space) with `height_alpha` (0..1), `half_life` (seconds, default 0.2), `range` (cm, default 10), `alpha`, `lod` | AniMantis node: a running mean of the bone's component-space location follows it (half-life); `amount` / `side_amount` of the swing about the mean are removed, saturating at `range` (`range * tanh(swing / range)`, so a stance change or a start is followed at the bone's own speed) and `height_alpha` moves the mean's height to `height`. Only the bone moves; follow it with `leg_ik` so the feet stay planted (a pelvis that bobs in a walk) |
| `cache` | `id`, `source` | AniMantis node: may be named by several parents; updated once per update after the graph, with the highest-weighted parent's context (as the stock cached pose: sync group leadership and notify thresholds follow that weight), and evaluated once per frame |
| `motion_matching` | `id`, `database` (pose_database list), `database_input` (input: index of the one database to search, or of the **set** when `database` has sets: `"A B; C D"`, sets separated by `;`, such as stand and crouch groups; else all; an empty set is `EmptyList`), `blend` (0.2), `prediction_samples` (8, 2..64), `prediction_interval` (0.4 s), `history_samples` (10, 2..64), `controller_yaw_rate` (70 °/s, the stock `MaxControllerYawRate`: how fast the camera's turning rotates the predicted facing and acceleration; negative = unclamped; 0 for a pawn that turns to its movement, so turning the camera alone predicts no turn), `trajectory` (`movement` default, `path`, `host`; see below), `database_mask` (inputs, see below), `interrupt` (input), and the stock matcher settings below | stock pose history (trajectory generated from the pawn's movement, or predicted along its path) over the stock matcher; leaf node; its folded settings come from `UAniMantisFoldedData`, so it runs in cooked builds |
| `stride_warp` | `id`, `source`, `mode` (`manual`: `scale` = stride scale; `graph`: `speed` = locomotion speed against the root motion), `forward` (`y`), `pelvis`, `foot_root`, `feet` (`ik,fk,thigh` per foot), `scale_min` / `scale_max` (clamp the stride scale when `scale_max` > 0), `scale_interp` (1/s, smooth it), `alpha` (number or input, default 1; ramp it in from a start), `lod` | stock AnimationWarping stride warping in a local→component→local wrap; follow it with `leg_ik` |
| `orientation_warp` | `id`, `source`, `mode`, `angle` (manual: orientation angle; graph: locomotion angle), `spine`, `foot_root`, `feet` (IK feet), `alpha` (number or input, 1), `min_speed` (cm/s: MinRootMotionSpeedThreshold), `distributed_alpha` (DistributedBoneOrientationAlpha; both absent: the stock defaults), `interp` (number or input: RotationInterpSpeed, stock 10; 0 snaps), `lod` | stock orientation warping in the same wrap |
| `blend_stack` | `id`, `mirror_table` (mirror_table resource), `play_rate` (number or input: the newest clip's), `max_blends` (4, at most 16), `blend_option` (`linear` default, `quadratic_in_out`, `cubic_in_out`, `hermite_cubic`, `sinusoidal`), and motion_matching's `prediction_samples`, `prediction_interval`, `history_samples`, `controller_yaw_rate`, `trajectory`, `offset_root*` | the stock stand-alone blend stack under a stock pose history (and the offset root), fed by the game: `UAniMantisGraphComponent::PlayBlendStack(NodeId, Asset, StartTime, bLoop, BlendTime, BlendProfile, bMirror, bForce)` blends the clip in from the next update on, unless it is the one playing and `bForce` is off (the stock node's rule); `GetBlendStackState` reads the newest clip, its time, length and looping after each update. For a game that picks its clips itself. Leaf node |
| `leg_ik` | `id`, `source`, `feet` (`ik,fk` per foot), `lod` | stock leg IK: solves the legs to the IK foot bones |
| `foot_placement` | `id`, `source`, `feet` (`fk,ball,ik` per foot; mannequin default), `pelvis`, `foot_root`, `speed_threshold` (cm/s, 60), `unplant_radius` (cm, 35), `unplant_angle` (deg, 45), `replant_radius` / `replant_angle` (ratios, 0.35 / 0.5), `unalign_speed` (cm/s, 200), `unplant_stiffness` (250), `pelvis_max_offset` / `pelvis_stiffness` / `max_penetration` (stock when absent), `stops` (bool input or literal) with `stop_unplant_radius`, `stop_replant_radius`, `stop_unplant_stiffness` (the values while `stops` is on), `contact_curves` (one curve per foot, in `feet` order), `traces` (bool, false), `alpha` (number or input, 1), `lod` | stock AnimationWarping Foot Placement in the wrap: a planted foot stays where it is while the body moves on (an offset root), the pelvis follows; it moves the IK foot bones, so follow it with `leg_ik`. Plant speed: the pose's root motion (graph), or with `contact_curves` each foot's curve as a contact weight (1 on the ground), speed `(1 - contact) * 100`. `stops` switches to the `stop_*` settings, for a character coming to a stop. `contact_curves` with a count other than the feet is `InvalidEnum` |
| `modify_bone` | `id`, `source`, `bone`, `translation` (vector), `rotation` (vector: pitch yaw roll, degrees), `scale` (`x y z` literal, `InvalidNumber`), at least one of the three (`MissingAttribute`), `mode` (`additive` default, `replace`; `InvalidEnum`), `space` (`bone` default: the bone's own space; `component`, `world`), `alpha`, `lod` | stock Transform (Modify) Bone in the local→component→local wrap; an absent or literal-zero channel is left alone (`BMM_Ignore`) |
| `copy_bone` | `id`, `source`, `from` (source bone), `bone` (target bone), both required (`MissingAttribute`), `alpha`, `lod` | stock Copy Bone (translation and rotation, component space) in the same wrap |
| `hand_ik_retarget` | `id`, `source`, `fk` (two bones: right left, `hand_r hand_l`), `ik` (two bones, `ik_hand_r ik_hand_l`), `move` (the IK bones it moves, `ik_hand_gun`; `EmptyList`, `BoneNotFound`), `fk_weight` (number or input, 0..1, default 0.5: 0 follows the left hand, 1 the right), `alpha`, `lod` | stock Hand IK Retargeting in the same wrap: moves the IK bones by the FK hands' offset from the IK hands |
| `two_bone_ik` | `id`, `source`, `bone` (end bone), `effector` (vector; optional with `effector_space="bone"`: the bone itself), `effector_space` (`world` default, `component`, `bone` + `effector_bone`), `joint_target` (vector), `joint_space` (`bone` default with `joint_bone`, else the end bone's parent: the limb bends as animated), `allow_stretch`, `take_rotation`, `alpha`, `lod` | stock TwoBoneIK in the local→component→local wrap (hands on weapons, ledges) |
| `rotate_root` | `id`, `source`, `yaw`, `pitch` | stock RotateRootBone (with `pawn.root_yaw_offset`: turn in place) |
| `rigid_body` | `id`, `source`, `asset` (physics_asset; default the mesh's), `space` (`component` default, `world`, `bone` + `base_bone`), `world_geometry`, `simulate_all` (Default bodies simulate too), `force` (vector), `alpha`, `lod` | stock RigidBody anim-graph physics in the wrap: secondary motion; with `force` and a gameplay alpha, hit reactions |
| `mirror` | `id`, `source`, `table` (mirror_table), `mirror` (bool binding, default true), `blend` (seconds on a change) | stock Mirror_Standalone |
| `layer` | `id`, `graph` (layer_graph; optional), `source` (optional: the linked graph's input pose), `blend` (seconds, default 0; > 0 needs an `inertialize` above: `MissingInertializer`) | AniMantis linked layer, see below |
| `input_pose` | `id` | in a layer graph: its layer's `source`; the reference pose when the graph runs on its own; at most one per graph (`FanOut`) |

**Curve alphas.** `leg_ik`, `two_bone_ik`, `modify_bone`, `copy_bone` and `hand_ik_retarget` may take `alpha_curve` (an
animation curve name) and `alpha_scale_bias` (`scale bias`, default `1 0`; without `alpha_curve` `MissingAttribute`,
malformed `InvalidNumber`): the stock node's curve alpha, `curve * scale + bias` clamped to 0..1, read from the anim instance's curves
(the last evaluated pose). A curve that means "disable" turns a control off with `-1 1`; a clip without the curve reads 0.

Bone attributes default to the UE5 mannequin (`pelvis`, `ik_foot_root`, `ik_foot_l/r`, `foot_l/r`, `thigh_l/r`,
`spine_01..03`).

### Motion matching settings

`motion_matching` passes these to the stock `FAnimNode_MotionMatching` (defaults are the stock node's). None of them is
folded AnimBlueprint data, so they reach cooked builds as they are (the folded table of `UAniMantisFoldedData` is
unchanged on 5.6, 5.7, 5.8 and 5.9). A game build uses that table only for the matcher struct it was checked on: a
loaded AnimBlueprint with a matcher must agree with it, else both the engine patch must be the one the table was checked
on and the struct's non-editor fields must match the fingerprint recorded with the table (5.9.0 and 5.8.4 `0x55c764ad`,
5.7.4 `0xca0349fd`, 5.6.1 `0xe5bb993a`; `AniMantis.Runtime.FoldedLayoutMatchesTheEditor` prints it). Otherwise the
`motion_matching` node is refused with an error and the graph does not activate (no guessed index: the engine caches it for every AnimBlueprint).

| Attribute | Stock member | Value |
|---|---|---|
| `pose_jump` | `PoseJumpThresholdTime` | `"a..b"` seconds from the continuing pose (a ≤ b), or `x` = `0..x`; default `0..0` (off): no jump to poses of the same segment inside the window |
| `reselect_history` | `PoseReselectHistory` | seconds ≥ 0 (0.3): poses selected this recently are not selected again |
| `throttle` | `SearchThrottleTime` | seconds ≥ 0 (0): minimum time between searches (far NPCs) |
| `play_rate` | `PlayRate` | `"a..b"` within 0.2..3 (a ≤ b), or `x` = `x..x`; default `1..1`; a range lets the matcher scale the clip to the trajectory's speed |
| `inertial` | `bUseInertialBlend` | `true` / `false` (default): blend pose jumps through the `inertialize` node above, which must exist (`MissingInertializer`) |
| `blend_profile` | `BlendProfile` | a blend profile of the mesh's skeleton (`BlendProfileNotFound` at resolve) |
| `search` | `bShouldSearch` | `true` (default), `false` or an input (bool, or float > 0.5), applied every update: off keeps the continuing pose while it can advance |
| `reset_on_relevant` | `bResetOnBecomingRelevant` | `true` (default) / `false`: reset the selection when the node becomes relevant again |
| `warp`, `warp_translation`, `warp_rotation` | `bEnableWarp`, `WarpingTranslationRatio`, `WarpingRotationRatio` | UE 5.8 only (interaction warping; ratios 0..1, default 1); on 5.6 and 5.7 any of them is `UnsupportedOnEngine` (219) |
| `database_mask` | `SetDatabasesToSearch` | input names (whitespace list): database N of `database` is searched while bit N % 24 of input N / 24 is set (24 bits per input, exact in a float); set again whenever the mask changes. Replaces `database_input` and sets (`;`): together they are `InvalidEnum`; too few inputs for the databases `InvalidNumber`. For a chooser in game code: the host computes which databases pass |
| `interrupt` | the `SetDatabasesToSearch` interrupt mode | a bool input, with `database_mask` only (else `InvalidEnum`): while > 0.5 the databases are set every update with `InterruptOnDatabaseChange` (a continuing pose outside the new set is dropped), else with `DoNotInterrupt` on a change |
| `blend` as an input | `BlendTime` | `blend` names an input instead of a number: every reselection blends that long, read each update; a matching `set_blend` rule still wins for a set change |
| `set_blend` | the blend of a database set change | `from>to=seconds` rules separated by `;` (sets: numbers separated by `,`, or `*` any): the reselection a set change forces blends that long instead of `blend`; the first matching rule wins (`InvalidNumber` when malformed) |
| `clip_warp`, `clip_warp_direction`, `clip_warp_spine`, `clip_warp_foot_root`, `clip_warp_feet`, `clip_warp_interp`, `clip_warp_threshold` | the blend stack graph's `OrientationWarping` + `ResetRoot` (motion_matching and blend_stack) | A graph per clip, run on every clip the stack plays (not on their blend; one graph per sample, the stock count: max blends + 1). `clip_warp` names the clip curve read at the clip's own time as the alpha; `clip_warp_direction` a world vector (`<vector>` or `x y z`); spine (default `spine_01`..`spine_05`), IK foot root (`ik_foot_root`) and feet (`ik_foot_l ik_foot_r`), all checked on the skeleton (`BoneNotFound`), `RotationInterpSpeed` (10), `LocomotionAngleDeltaThreshold` (90). Graph mode in the root's space (the offset root's, when the node has one). The other `clip_warp_*` without `clip_warp` are `MissingAttribute` |
| `clip_steer`, `clip_steer_on`, `clip_steer_time`, `clip_steer_lookahead`, `clip_steer_min_speed`, `clip_steer_blend` | the blend stack graph's `Steering` | `clip_steer` (number or input): the world yaw of the mesh to steer the clip's root motion toward; on while `clip_steer_on` (bool input or literal, default on) and only for the newest clip; `ProceduralTargetTime` (0.2), `AnimatedTargetTime` (2), `DisableSteeringBelowSpeed` (1 cm/s), bool alpha blend (seconds, 0). Steering changes the root motion attribute: an offset root consumes it, so use one with `offset_root_mode="accumulate"`. `clip_steer_on` without `clip_steer` is `MissingAttribute` |
| `clip_turn_on`, `clip_turn_curve`, `clip_turn_lookahead` | the blend stack graph's second `Steering` (turn in place) | no procedural correction, at any speed, toward `clip_steer`: while `clip_turn_on` (bool input) or by the clip's `clip_turn_curve` as the alpha; `AnimatedTargetTime` `clip_turn_lookahead` (2). Needs `clip_steer` (`MissingAttribute`) |
| `clip_speed`, `clip_speed_curve`, `clip_speed_alpha` | the blend stack input's play rate | each clip plays at `lerp(1, clamp(clip_speed / clamp(speed curve, 1, 999), MinDynamicPlayRate, MaxDynamicPlayRate), alpha curve)` from its own curves at its own time (speed curve default `MoveData_Speed`, alpha curve `Enable_Warping`, the min / max curves 0.75 / 1.25 when absent); 1 when the clip lacks the speed or alpha curve. Overrides blend_stack `play_rate` |
| `offset_root_release` | AniMantis | an input or number; > 0.5 returns both offsets to the component quickly (0.05 s half-life) |
| `offset_root_translation_half_life`, `offset_root_translation_hold_half_life`, `offset_root_max_translation` | AniMantis | translation too: the root runs on by the clips' root motion while the component moves on, pulled back by the half-life (seconds, 0: off), by the hold half-life while the component stands still, within the max (cm, 40) |
| `offset_root`, `offset_root_hold`, `offset_root_half_life`, `offset_root_hold_half_life`, `offset_root_max` | AniMantis's own node (not the stock `FAnimNode_OffsetRootBone`, whose settings are folded data) | `offset_root: true` puts an offset root between the matcher and its pose history: the root bone keeps its world yaw when the component turns and turns by the matched clips' root motion, so the feet stay planted, and the history records that root, so the query sees the mesh still to turn. `offset_root_hold` (an input or a number, > 0.5; default 0): the clips may only consume the offset, and it decays only by `offset_root_hold_half_life` (seconds, default 0: not at all); else the clips' turn applies whole and the offset decays by `offset_root_half_life` (seconds, default 0.12, the stock damper). `offset_root_mode`: `interpolate` (default, as above) or `accumulate`. `offset_root_max` clamps it (degrees, default 90, at most 180). The other `offset_root_*` without `offset_root: true` are `InvalidNumber` |

UE 5.7: the stock matcher decides to search before it has evaluated its continuing pose, so it searches every update
and ignores `bShouldSearch` and `SearchThrottleTime` (5.6 and 5.8 honour them). On 5.7 a `search` other than `true`, or
a `throttle` above 0, compiles with a warning `UnsupportedOnEngine` and has no effect.

Malformed numbers and ranges are `InvalidNumber`, booleans `InvalidBool`, an empty `blend_profile` `InvalidEnum`, an
unknown `search` input `UnresolvedReference`.

### Motion matching trajectory

`trajectory` says where the trajectory the matcher searches with comes from (the stock pose history's `Trajectory`):

| Value | Trajectory |
|---|---|
| `movement` (default) | the stock pose history generates it (`bGenerateTrajectory`): the history of the mesh's movement and a prediction that simulates the character movement from its current velocity and acceleration. It cannot see a corner of the path ahead, and it predicts past the point where an NPC will stop. |
| `path` | AniMantis writes it into the pose history (`bGenerateTrajectory` off, the `Trajectory` input) every update: the same history, and a prediction along the path ahead. |
| `host` | the game writes it (`UAniMantisGraphComponent::SetHostTrajectory`), see below. |

`path` on the game thread (in the proxy's `PreUpdate`, with the input snapshot) copies the character movement as the
stock generation reads it (`FPoseSearchTrajectoryData::UpdateData`), the movement component's max speed, max
acceleration and braking deceleration, and up to 16 points of the path ahead: the controller's `UPathFollowingComponent`
path (AI controllers; a player controller moved by `SimpleMoveToLocation`) from the end of the current segment to the
goal while it is moving, or the points the game gave `UAniMantisGraphComponent::SetTrajectoryPath` (until
`ClearTrajectoryPath`; for movers without path following). Path points are ground points (as navigation gives them);
they are lifted to the mesh's height. On the anim worker, before the graph updates, it builds a speed profile along the
polyline from the mesh through the points (accelerate from the current speed at max acceleration, cruise at max speed,
brake at the braking deceleration to stop on the last point) and samples it at the stock prediction times (now, then
every `prediction_interval`, `prediction_samples` of them). Facing follows the path's tangent, turning at the stock
rate (`RotateTowardsMovementSpeed`, 10 rad/s); when an AI controller has a focus at gameplay priority or above and the
character does not orient to its movement, it faces the focus (strafing). Without a path (standing, between moves) the
prediction is the stock one, as `movement`.

`host`: the game writes the whole trajectory (`UAniMantisGraphComponent::SetHostTrajectory`, world space, the stock
`FTransformTrajectory`: history, the sample at the update's delta time, the prediction) on the game thread before the mesh
updates; every update copies the last one given into the pose history (`bGenerateTrajectory` off), in linked layers too.
For example `PoseSearchGenerateTransformTrajectory` followed by `HandleTransformTrajectoryWorldCollisions`.
Any other value is `InvalidEnum`. The full debug snapshot (`bPublishSnapshot`) carries each matcher's
trajectory (`FAniMantisRuntimeMatch::Trajectory`).

Measured (`AniMantis.Runtime.PathTrajectory`, template mannequin, 400 cm/s along 2000 cm, a 90° corner, 800 cm to the
goal; the spawner world has no navigation mesh, so the path comes through `SetTrajectoryPath`, the same game-thread copy
and worker prediction as the path following's): with `path` the prediction bends toward the next leg 1267 cm before the
corner (the horizon, 8 × 0.4 s at 400 cm/s) and, 300 cm before the goal, ends 0.0 cm from it; with `movement` it bends
only once the character has turned at the corner and predicts 987 cm past the goal.

Opt-in PIE check with a real `AAIController` / `UPathFollowingComponent`: `AniMantisHost.PathTrajectory` with
`-AniMantisHostMap=<map with a nav mesh>` (and `-AniMantisHostPathDatabase=` / `-AniMantisHostPathMesh=` off the template
mannequin): the predicted samples must lie within 30 cm of the navigation path, bend before its first corner and stop
within 10 cm of the goal. It reports skipped without a nav mesh; in the headless (`-nullrhi`) runs of 2026-11-17
the maps it was tried on had no RecastNavMesh in PIE, so it has not run
end to end yet.

`alpha` of `layered`, `additive`, `aim_offset`, `control_rig` and `look_at` defaults to 1. `lod` is the stock LOD
threshold: the node runs at mesh LOD ≤ `lod`.

### State machines

`<state id pose/>`: ids are unique within their machine (`DuplicateId`), `pose` names a node. A machine needs a state
(`EmptyList`). `<transition from to when blend mode/>`: `from` is a state or `*` (any other state), `to` a state
(`UnresolvedReference`; `from` = `to` is `InvalidCondition`), `blend` seconds ≥ 0 (default 0.2), `mode` `crossfade`
(default) or `inertialize`, which needs an `inertialize` node above the machine (`MissingInertializer`).
A transition may name `profile`, a blend profile of the mesh's skeleton (`BlendProfileNotFound`). Inertialized: time
factors scale each bone's blend time. Crossfade: time factors give each bone its own blend time (the
slowest bone sets the crossfade's length), weight factors scale each bone's weight; a blend-mask profile is ignored.
Authored order is priority; at most one transition fires per update. A state entered from zero weight restarts. A machine back after an update without it starts from its entry state, under a `cache` too (as the stock machine's `bReinitializeOnBecomingRelevant`); sequences and matchers under a `cache` go on where they were, as under an AnimBlueprint's cached pose.

`from` may list several states (`from="Start Cycle"`): one transition per source, in order.
`<conduit id/>` is a decision point without a pose: every transition into it is
replaced by one per transition out of it (authored order), from the same source to the conduit's target, with both
conditions joined by `and` and the outgoing transition's blend, mode and profile. Conduits may chain (at most 8; deeper
is `InvalidCondition`); a folded condition over 64 terms is `InvalidCondition`; a fold that ends at its own source is
dropped. A conduit is never a current state.

`when` is `term (and|or term)*`, `and` binding tighter; a term is `[not] operand [op operand]` with op `gt ge lt le eq
ne`; a lone operand is true above 0.5. Operands: numbers, `true`, `false`, input ids, `state_time` (seconds in the
current state) and `time_remaining` (asset length minus time of the source state's pose, which must be a `sequence`,
`blendspace` or `clip_player`, or a `layer`: then its linked graph's asset player with the highest weight, as an
AnimBlueprint's automatic rule reads through a linked anim layer; never with `from="*"`) and `sync_valid:<group>` (1 while the sync group can sync by markers, its leader having them: the stock transition setting `SyncGroupNameToRequireValidMarkersRule`, read from the last update's sync groups). Anything else is `InvalidCondition`. `<` cannot appear raw in XML attributes,
hence the word operators.

External compilers (interface v2, `Compiler/AniMantisConditionCompiler.h`): plugins may register
`IAniMantisConditionCompiler` modular features that compile `when` text into the same `FAniMantisConditionTerm` array.
They see the declared inputs (name, bool or number) in definition order, whether the source state has
`time_remaining`, the graph's source path and its `conditions` dialect. Which compilers a graph uses:

- `<animantis version="2" conditions="nlx">`: the compilers whose `GetDialect()` is that name (case-insensitive); a name
  no registered compiler has is an `InvalidCondition` error on the root element. `conditions="builtin"`: only the
  built-in parser, whatever is registered.
- No attribute: the compilers whose `AppliesByDefault(SourcePath)` is true. The AniMantisNodeLang bridge applies by
  default only to `.ng` graphs, so a plain XML graph compiles the same in every host, bridge or not.

Several compilers may apply: highest `GetPriority()` first, registration order on ties. `Compiled` and `Error`
are final (an error reports its message and span as `InvalidCondition`, never falling back); `NotHandled` passes the text
to the next compiler and finally to the parser above. Warnings a compiler returns (`FAniMantisConditionError::Warnings`,
e.g. an input name its language cannot write) are listed once per graph as `InvalidCondition` warnings. The hooks run only while a definition compiles; registering or
unregistering one (or `AniMantis.NodeLang.Conditions`) clears the compile cache.

### Linked layers

A `layer` node runs another graph, the AniMantis form of `LinkAnimClassLayers`:

- **Linking.** At activation each layer links its `graph` (or nothing: it passes `source` through, else the reference
  pose). `UAniMantisGraphComponent::LinkLayer(LayerId, GraphPath)` links another graph at runtime (empty path: none),
  `ResetLayer` the default again, `GetLinkedLayer` tells which; console `AniMantis.Layer <layer> <graph|none|default>`.
  The choice survives reloads. A layer of a linked graph is `Outer.Inner`.
- **Inputs.** A layer graph reads its host's inputs by id: each of its inputs must be a host input of the same kind
  (float, bool, vector component), else `LayerInputNotInHost` (610). Its own `source` attributes apply only when the
  graph runs on its own.
- **Swap.** The new graph is built and initialized on the game thread between updates (no parallel work in flight) and
  the old one freed; with `blend` the enclosing `inertialize` hides the change. A failed link keeps the current graph.
- **Limits.** Layer graphs nest at most 8 deep and never link themselves (`LayerDepth`, 611); an unknown layer id is
  `LayerNotFound` (707). Keep `slot` nodes in the host graph: a slot in a layer graph registers again on
  every swap, which the engine reports as a duplicate slot. A `LinkLayer` choice that no longer fits after a reload
  (its inputs left the host) is dropped with a warning and the layer's default graph is used; `UseGraph` with another
  graph, or linking a new graph into an outer layer, forgets the choices made inside it.
- **Swap safety.** A swapped-out graph is freed two updates later (the engine's sync records of the last update still
  point into its players) and stays visible to GC until then. A graph that ignored its input pose leaves that pose
  stopped; switching back restarts it from its beginning.
- **Debugging.** Machines and matchers of a layer graph appear as `Layer.Node` in `AniMantis.State`, `GetCurrentState`
  and `GetMatchedAsset`; the snapshot lists every layer and its graph.

**Resources at link time.** `LinkLayerWithResources(LayerId, Graph, {ResourceId: Asset})` links like `LinkLayer` with
some of the layer graph's resources replaced: an animation sequence for a `<sequence>`, a blend space for a
`<blendspace>`, on a skeleton compatible with the mesh. An id the graph lacks is `ResourceNotFound`, a wrong kind
`ResourceWrongClass`, another skeleton `SkeletonMismatch`; the replaced asset also meets its nodes' checks, as the
graph's own does (an `aim_offset`'s blend space additive, `NotAdditive`; a distance-matched clip's curve,
`CurveNotFound`). On any of these the link fails and the layer keeps what it had. The choice
survives `Reload` and re-initialization; `LinkLayer` and `ResetLayer` drop it. Use: one graph per kind of item, each
item's clips from the game's data.

### Changing the whole graph (UseGraph, Reload)

`UseGraph` / `Reload` on a running graph swap it in the running anim instance at the next update (montages play on;
machine states, player times and smoothed inputs carry over by id). Since 0.6:

- **Blend.** The new graph crossfades from the old graph's last output pose over
  `UAniMantisGraphComponent::GraphSwapBlendTime` seconds (default 0.2, smoothstep, per bone in local space; 0 switches
  at once), and each `inertialize` node takes the pose history of the old graph's node with the same id, so a transition
  requested right after the swap still blends.
- **Edge inputs.** An `edge` input keeps its previous value across the swap by input id: a flag held through
  the swap does not fire again; an input new to the graph fires no edge on its first update.
- **Host pulses** set between updates move to the same input id of the new graph.
- **Someone else's AnimBlueprint.** When gameplay gave the mesh another anim class, `Reload` (and
  `AniMantis.Reload all`) lets the mesh go without re-initializing that instance; `UseGraph` takes the mesh again as a
  first activation (release gives it back to that class).
- **Re-entrancy.** `UseGraph`, `Reload` and `DeactivateGraph` called from inside an `owner.*` function (while
  the update reads inputs) are refused (`ActivationRefused`).

## Rewind Debugger

The stock tracks work on an AniMantis instance as they are keyed by the mesh and the anim instance, not by an
AnimBlueprint: the skeletal mesh pose, montages, notifies, curves and **Pose Search** (the motion matching state of the
stock matcher: database, selected pose and clip, cost and candidates, the trajectory). The stock anim graph node and
state machine tracks need an AnimBlueprint's node indices and stay empty.

AniMantis adds its own record as a property of the graph component, `RewindTrace` (`FAniMantisTrace`): the update
serial, each state machine (`Machine`, `State`, `StateTime`, `StateWeight`, `Transitions`; layer graphs as
`Layer.Node`), each matcher (`Node`, `Database`, `Clip`, `Time`, `Cost`, `bContinuing`, `PlayRate`), the inputs by id
and the node weights by id (top-level graph). It is written after each update only while the `ObjectProperties` trace
channel is on (a Rewind Debugger recording turns it on) and the component is a traced object: `AniMantis.RewindTrace 1`
(default) registers every AniMantis component, `0` leaves it to "Trace Object Properties" (Rewind Debugger, the
component's object track) or "Trace Component Properties" (Details panel). The engine traces it every frame; it shows in
the component's Properties track (scrub to read the state at any frame) and live in the Details panel. Nothing runs
while not recording; object property tracing is compiled out of shipping builds (and of test builds on 5.8).

Manual check: PIE with a character on a graph, Rewind Debugger, record about 10 s, stop; under the pawn the mesh's
Pose Search track shows the matched clip and cost while scrubbing, and the AniMantis component's Properties track shows
`RewindTrace` (states, matchers, inputs, weights) at the scrubbed frame. Automated (`AniMantis.Runtime.RewindTrace`):
with the recording channels on the component is registered and `RewindTrace` follows the graph (state, clip, database,
cost, inputs, weights), with them off nothing is written, and the stock Animation / PoseSearch trace paths run for the
instance without errors; the Rewind Debugger UI itself is not driven by a test.

**AniMantis tracks (editor module `AniMantisEditor`).** Under the AniMantis component an "AniMantis"
track reads `RewindTrace` back from the recording (the object properties timeline, `IGameplayProvider`) and shows one
child track per state machine (`machine <id>`: a window per state, named), per matcher (`matcher <id>`: a window per
clip, a point at each fresh search with its database and cost), and per top-level node whose weight changes in the
view (`weight <id>`: a curve; nodes that stay at 0 or 1 are left out). No extra trace channel: the tracks read what the
Properties track already records. Automated (`AniMantis.Editor.RewindTracks`): a filled `FAniMantisTrace` encoded the
way the engine's object property trace stores it reads back to the same machines, matchers and weights; drawing the
tracks in a real recording is the manual check above.

## Diagnostic codes added in v2

| Code | Name | Test |
|---|---|---|
| 216 | InvalidCondition | Compiler.V2: EmptyCondition, UnknownOperand, DanglingAnd, MissingRightOperand, TwoOperandsWithoutJoin, TimeRemainingOfABlendSpaceState, SelfTransition |
| 217 | InvalidEnum | Compiler.V2: BadMode, BadInertialKind, BadRigVariable, LookAtBadForward |
| 218 | EmptyList | Compiler.V2: MachineWithoutStates, LayeredWithoutBones, LookAtWithoutBones |
| 219 | UnsupportedOnEngine | Compiler.Matcher: WarpCompilesOnlyWhereTheEngineHasIt (error on 5.6 / 5.7), SearchAndThrottleWarnWhereTheMatcherIgnoresThem (warning on 5.7) |
| 305 | MissingInertializer | Compiler.V2: InertializeWithoutInertializer |
| 603 | SlotNotInSkeleton | Runtime: ResolverRejectsBadSlotsBonesAndAimOffsets |
| 604 | BoneNotFound | Runtime: ResolverRejectsBadSlotsBonesAndAimOffsets |
| 605 | NotAdditive | Runtime: ResolverRejectsBadSlotsBonesAndAimOffsets |
| 606 | OwnerMemberNotFound | Runtime: OwnerMembersBindPropertiesAndFunctions |
| 607 | ComponentNotFound | Runtime: ResolverRejectsBadSlotsBonesAndAimOffsets |
| 506 | GraphAssetNotFound | Runtime: GraphAssetRunsFromItsTextAsInACookedBuild |
| 608 | CurveNotFound | resolver (distance-matched sequence without its curve) |
| 609 | BlendProfileNotFound | resolver (transition profile not on the skeleton) |
| 610 | LayerInputNotInHost | Runtime: LinkedLayersRunSwapAndKeepTheirChoice |
| 611 | LayerDepth | Runtime: LinkedLayersRunSwapAndKeepTheirChoice |
| 612 | SourceNotTicking (warning) | component check of `retarget` (host spec with a real retargeter) |
| 707 | LayerNotFound | Runtime: LinkedLayersRunSwapAndKeepTheirChoice |
| 708 | InitFailed | Runtime: MeshOnAnIncompatibleSkeletonDropsTheGraph (`HasStalledGraph`; adoption releases it with the prior class and adopts the mesh again) |
| 709 | LayerBuildFailed | anim instance: a prepared layer graph that does not build (the graph linked before runs on; not reachable from a valid graph today) |

## Graph assets (cooked builds)

A graph path may also be the object path of a `UAniMantisGraphAsset` (`/Game/AniMantis/Graphs/GA_unarmed.GA_unarmed`):
the graph text plus hard references to its resources, so the cooker packages them. In the editor the asset compiles
its `SourceFile` XML (hot reload as before); the cook adds every graph asset and refreshes its text and references
from the XML. The editor saves an asset with a `SourceFile` without its text (the file path plus the references), so
editing the graph does not change the asset; only the cooked asset carries the text. `AniMantis.MakeGraphAsset <xml|anim.ng|all> [folder]` creates or updates them (`all`: every `.xml` and `.ng` under `Content/AniMantis`, subfolders included; `x.anim.ng` becomes `GA_x`). Headless:
`UnrealEditor-Cmd <project> -run=AniMantisGraphAssets [-check] [-create] [-folder=/Game/...]` refreshes every graph
asset from its source (an asset already current is not saved again), `-create` adds the missing ones, `-check` changes
nothing and exits 1 when an asset lags its file (the file names other resources, or an older save still carries text). A text-only asset (no `SourceFile`) is read as NodeLang when its text
starts with a `#! nodelang` header, else as XML.

## Example

```xml
<animantis version="2">
  <inputs>
    <float id="Speed" source="pawn.ground_speed"/>
    <float id="Direction" source="pawn.velocity_yaw"/>
    <bool id="ShouldMove" source="pawn.should_move"/>
    <bool id="Falling" source="pawn.is_falling"/>
    <float id="Grounded" source="pawn.is_falling" range_in="0 1" range_out="1 0"/>
  </inputs>
  <resources>
    <sequence id="Idle" path="/Game/Characters/Mannequins/Anims/Unarmed/MM_Idle.MM_Idle"/>
    <blendspace id="WalkRun" path="/Game/Characters/Mannequins/Anims/Unarmed/BS_Idle_Walk_Run.BS_Idle_Walk_Run"/>
    <sequence id="Fall" path="/Game/Characters/Mannequins/Anims/Unarmed/Jump/MM_Fall_Loop.MM_Fall_Loop"/>
    <control_rig id="FootIK" path="/Game/Characters/Mannequins/Rigs/CR_Mannequin_FootIK.CR_Mannequin_FootIK_C"/>
  </resources>
  <graph output="IK">
    <control_rig id="IK" asset="FootIK" source="Slot" vars="ShouldDoIKTrace=Grounded" lod="1"/>
    <slot id="Slot" source="Main"/>
    <state_machine id="Main">
      <state id="Idle" pose="IdleP"/>
      <state id="Move" pose="MoveP"/>
      <state id="Fall" pose="FallP"/>
      <transition from="*" to="Fall" when="Falling"/>
      <transition from="Idle" to="Move" when="ShouldMove" blend="0.2"/>
      <transition from="Move" to="Idle" when="not ShouldMove" blend="0.25"/>
      <transition from="Fall" to="Idle" when="not Falling" blend="0.1"/>
    </state_machine>
    <sequence id="IdleP" asset="Idle"/>
    <blendspace id="MoveP" asset="WalkRun" x="Direction" y="Speed"/>
    <sequence id="FallP" asset="Fall"/>
  </graph>
</animantis>
```
