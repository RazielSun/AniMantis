# AniMantis

Text-authored native animation graphs for Unreal Engine 5.8 and 5.9: a strict XML pose graph is compiled to an immutable
definition and run on stock animation nodes (plus a few AniMantis nodes) by a custom anim instance proxy. No
AnimBlueprint is in the active path; montages, notifies, sync groups and Control Rig keep working.

**Status:** beta, version 0.7.0, Unreal Engine 5.8 and 5.9 (built and tested on Linux; Win64 and Mac not built for this
release). Part of the [AniMantis repository](https://github.com/RazielSun/AniMantis), which also holds the optional `.ng` dialect
(AniMantisNodeLang). License: [MIT](LICENSE). Changes: [CHANGELOG.md](CHANGELOG.md).

<p align="center"><img src="docs/images/motion_matching.png" alt="The motion_matching.xml example on the left and its pose graph on the right: a motion matching search over a pose database, then stride warping, orientation warping, leg IK, the default montage slot and a foot IK control rig" width="100%"></p>

*[docs/examples/motion_matching.xml](docs/examples/motion_matching.xml), drawn by the repository's `Tools/draw_graph.py`.*

**Why.** AnimBlueprints are binary assets: they do not diff or merge, a change needs a recompile, and keeping many
characters in step is manual. An AniMantis graph is a text file that reviews and merges like code, reloads into a
running game (`AniMantis.Reload`), is checked with file and line before it runs, and can take over an existing game's
characters from `DefaultGame.ini` without code changes. How it relates to Lyra and the Game Animation Sample is in the
[repository README](https://github.com/RazielSun/AniMantis#compared-with-lyra-and-the-game-animation-sample).

**Not for** visual authoring and in-editor pose preview (there is no AniMantis graph editor), Blueprint logic inside the
graph (inputs come from the pawn, the owner or game code), or animation content (it ships none).

- Grammar: [docs/xml_v1.md](docs/xml_v1.md) (sequence, blendspace, blend2) and [docs/xml_v2.md](docs/xml_v2.md)
  (state machines, slots, layered and additive blends, aim offsets, dead-blending inertialization, Control Rig, copy
  pose, look-at chains, cached poses, pawn / owner / montage inputs, edge triggers) and, since 0.3, **motion matching**
  (`pose_database` + `motion_matching` on the engine's PoseSearch, databases built by `AniMantis.MakePoseDatabase`) with
  stride / orientation warping and leg IK as procedural fixup; since 0.4 vector inputs, two-bone IK, look-at points,
  turn in place, distance matching, anim-graph physics, mirroring and blend profiles, and graph assets for cooked builds;
  since 0.5 **linked layers** (`layer` + `input_pose`: graphs swapped at runtime, the `LinkAnimClassLayers` of AniMantis).
- Install: [repository README](https://github.com/RazielSun/AniMantis#install). A step-by-step guide: [getting started](https://github.com/RazielSun/AniMantis/blob/main/docs/getting-started.md).

## Quick start

1. Copy `AniMantis` to `<Project>/Plugins/` and rebuild. It enables the engine plugins it needs: Control Rig, Pose Search,
   Motion Warping, Animation Locomotion Library, IK Rig and Animation Insights. Graphs in `.ng` also need
   `AniMantisNodeLang` (in this repository) and [UnrealNodeLang](https://github.com/RazielSun/UnrealNodeLang).
2. In a project with the template mannequin, save `<Project>/Content/AniMantis/locomotion.xml` (a copy of
   [docs/examples/locomotion.xml](docs/examples/locomotion.xml)):

   ```xml
   <animantis version="2">
     <!-- Idle, walk and jog on the template mannequin. A state machine stands or moves; moving cross-fades a forward walk
          into a forward jog as the ground speed goes from 150 to 450 cm/s, the two clips kept in step by one sync group.
          Montages play in the default slot. Forward clips only: it suits a pawn that turns to face its movement. -->
     <inputs>
       <float id="JogAmount" source="pawn.ground_speed" range_in="150 450" range_out="0 1"/>
       <bool id="Moving" source="pawn.should_move"/>
     </inputs>
     <resources>
       <sequence id="Idle" path="/Game/Characters/Mannequins/Anims/Unarmed/MM_Idle.MM_Idle"/>
       <sequence id="WalkFwd" path="/Game/Characters/Mannequins/Anims/Unarmed/Walk/MF_Unarmed_Walk_Fwd.MF_Unarmed_Walk_Fwd"/>
       <sequence id="JogFwd" path="/Game/Characters/Mannequins/Anims/Unarmed/Jog/MF_Unarmed_Jog_Fwd.MF_Unarmed_Jog_Fwd"/>
     </resources>
     <graph output="Out">
       <slot id="Out" source="Feet"/>
       <state_machine id="Feet" entry="Stand">
         <state id="Stand" pose="StandP"/>
         <state id="Go" pose="GoP"/>
         <transition from="Stand" to="Go" when="Moving" blend="0.15"/>
         <transition from="Go" to="Stand" when="not Moving" blend="0.3"/>
       </state_machine>
       <sequence id="StandP" asset="Idle"/>
       <blend2 id="GoP" a="WalkP" b="JogP" alpha="JogAmount"/>
       <sequence id="WalkP" asset="WalkFwd" sync="stride"/>
       <sequence id="JogP" asset="JogFwd" sync="stride"/>
     </graph>
   </animantis>
   ```
3. Play in the editor and enter `AniMantis.Use Content/AniMantis/locomotion.xml` in the console. Edit the file and enter
   `AniMantis.Reload` to see the change; `AniMantis.Off` brings the AnimBlueprint back.

More graphs: [docs/examples](docs/examples) (all on the template mannequin; `motion_matching.xml` needs a pose database
you build first, see its comment).

## Using it

**Zero code (adoption).** In `Config/DefaultGame.ini`:

```ini
[/Script/AniMantis.AniMantisSettings]
bAutoAdopt=True
+Adoptions=(AnimClass="/Game/Characters/Mannequins/Anims/Unarmed/ABP_Unarmed.ABP_Unarmed_C",Graph="Content/AniMantis/unarmed.xml")

[/Script/UnrealEd.ProjectPackagingSettings]
+DirectoriesToAlwaysStageAsUFS=(Path="AniMantis")
```

Sequencer animation sections play in `DefaultSlot`. A graph without that slot
maps it with `SlotAliases=(("DefaultSlot", "FullBody"))` in the same settings section (several slots may map to one,
e.g. `DefaultSlot` and `Sequencer` both to `FullBody`); otherwise AniMantis warns once
that the montage does not show. Put an `inertialize` node above the slot to hide the pop when a section starts or ends
(only Sequencer sections: a gameplay montage with a zero blend-in snaps as authored).

All of this is Sequencer's montage route. When the engine's `MovieSceneAnimMixer` plugin is loaded (on 5.9 other
plugins enable it, e.g. `AllToolsets` and `AnimGenOffline`), `Sequencer.AnimMixer.OverrideAnimationTrack` (default
true) sends every animation section through the Anim Mixer instead: a `SequencerMixedAnimInstance` wraps the graph's
instance, no montage plays, and slots, `SlotAliases` and the slot's section blend do not apply. Set the variable to 0
in the project's `[ConsoleVariables]` to keep the montage route.

Every game world then moves each skeletal mesh running a listed AnimBlueprint (or a child class) onto the graph, at
BeginPlay and for every spawned actor; when gameplay later gives a mesh another anim class (a weapon equip), the old
graph lets go and the new class is adopted if a rule names it (adopted meshes at once; other meshes by a pawn scan every
`AdoptionScanSeconds`, 2 s, spread over ticks). The previous class comes back on release. Actors a Level Sequence
spawned (spawnables) keep their AnimBlueprints unless `bAdoptSequencerSpawnables=True`. A failed adoption is retried
after `AdoptionRetrySeconds` (5 s), when the graph file or the compile environment changes, and on `AniMantis.Adopt`.

Graphs in `.ng` (NodeLang) need the AniMantisNodeLang plugin, at runtime too (a packaged game adopting onto a `.ng`
graph). Its NLX `when` conditions apply to `.ng` graphs and to XML graphs with `<animantis conditions="nlx">`.

**Component.** Add `UAniMantisGraphComponent`, set `GraphPath` (and `MeshComponentName` for an actor with several
meshes); it activates in BeginPlay. A mesh without an AnimBlueprint works too. Blueprint API: `UseGraph`, `ReloadGraph`,
`DeactivateGraph`, `SetFloatInput`, `SetBoolInput`, `SetVectorInput`, `FindHostInput` + `SetInputByHandle` (no name
lookup), `GetCurrentState`, `GetMatchedAsset`, `IsDrivingMesh`, and for linked layers `LinkLayer`, `ResetLayer`,
`GetLinkedLayer`. `UseGraph` and `ReloadGraph` on an active graph swap it inside the running anim instance at its
next update (playback carries over by node id; montages, GAS abilities' montage tasks and Sequencer sections keep
playing); only an instance without a graph of its own is initialized again. Other plugins (dialogue performers) set host inputs on the anim instance:
`UAniMantisAnimInstance::SetHostFloat` / `SetHostBool` / `SetHostVector` (also callable by name through reflection, so no
module dependency on AniMantis is needed); see `docs/examples/talk_layer.xml`.

**Linked layers (weapons, stances).** A `layer` node runs another graph and a game links a different one at runtime,
as an AnimBlueprint does with `LinkAnimClassLayers`:

```cpp
Graph->LinkLayer(TEXT("Locomotion"), TEXT("Content/AniMantis/layers/pistol_locomotion.xml"));
Graph->LinkLayer(TEXT("Aim"), TEXT("Content/AniMantis/layers/pistol_aim.xml"));
```

The layer graph reads the host graph's inputs by id; its `input_pose` is the pose the layer passes in; the swap is
blended by the enclosing `inertialize`. See [docs/xml_v2.md](docs/xml_v2.md#linked-layers).

**Zero code.** A game that calls `LinkAnimClassLayers` needs no change: a layer rule maps the
AnimBlueprint layer class, or a parent of it, to layer graphs, and fills their resources from the linked class's
defaults, so one rule on a base layer class serves every weapon (each child only overrides clips):

```ini
+LayerRules=(LayerClass="/Game/Weapons/ABP_WeaponLayersBase.ABP_WeaponLayersBase_C",Layers=(("Locomotion","Content/AniMantis/layers/weapon_locomotion.xml")),Resources=(("JogFwd","JogClips.Forward"),("Idle0","IdleClips[0]")))
```

`UnlinkAnimClassLayers` resets those layers; classes linked into an AnimBlueprint before adoption are re-linked once the
graph runs.

**Cooked builds.** Run `AniMantis.MakeGraphAsset all` once: every `Content/AniMantis/*.xml` gets a
`/Game/AniMantis/Graphs/GA_<name>` graph asset (the source file path + hard references to its animations, rigs, databases; the cook adds the text). Use its
object path as the graph path (`/Game/AniMantis/Graphs/GA_unarmed.GA_unarmed`); the editor keeps compiling the XML, and
the cook adds every graph asset, refreshed from its XML. Motion matching runs in cooked builds: the graph assets carry
the layout of the engine that cooked them. A packaged game that has **only** XML files and no graph asset falls back to
tables recorded for engine patches 5.8.4 and 5.9.0 exactly; on another patch its `motion_matching` nodes do not run.

An incremental cook on 5.9 skips only engine classes unless the project says otherwise, so it cooks every graph asset again.
To skip the unchanged ones, add this to `Config/DefaultEditor.ini`; a changed graph file is still noticed:

```ini
[CookSettings]
+IncrementalClassAllowList=/Script/AniMantis.AniMantisGraphAsset
```

**Paired animations.** `UAniMantisPairedAnimation::PlayPaired(Leader, LeaderMontage, Follower, FollowerMontage, Offset,
WarpTarget)` starts both montages together, puts the follower at `Offset` from the leader (its motion warping window, or
a snap) and keeps its montage on the leader's time.

## Console (development builds)

| Command | Effect |
|---|---|
| `AniMantis.Use <path.xml>` | run the player character's mesh on a graph |
| `AniMantis.Reload [all]` | recompile and swap; a bad file keeps the running graph; player times and machine states carry over by node id |
| `AniMantis.Off` | restore the player's previous anim class |
| `AniMantis.Dump` | turn on and log the full snapshot (inputs, machine states, node weights) |
| `AniMantis.State` | log the player's state machine states, matchers and linked layers |
| `AniMantis.Layer <layer> <graph|none|default>` | link a graph into a layer of the player's graph |
| `AniMantis.Adopt [off]` | apply / undo the adoption rules in this world |
| `AniMantis.Crowd <n> [abp]` | spawn n wandering copies of the player's class as a perf scene (`abp`: keep their AnimBlueprint); 0 removes |
| `AniMantis.Stats` | instance, adoption, crowd and cache counts |
| `AniMantis.MakePoseDatabase <folder> <name> <skeleton> [base_bias=n] [continuing_bias=n] [looping_bias=n] <clips...>` | editor: schema + pose search database from clips / `folder/wildcard`, indexed and saved; options set its cost biases |
| `AniMantis.MakeGraphAsset <xml|all> [folder]` | editor: `GA_<name>` graph assets for cooked builds |
| `AniMantis.MakeMirrorTable <folder> <name> <skeleton>` | editor: `MDT_<name>` from the skeleton's left / right names |
| `AniMantis.ExportAnimBlueprint <path|/Game/folder/ ...> [out=<dir>]` | editor: AnimBlueprints as text for a port (summary + one `.t3d` per graph, `Saved/AniMantis/AnimBlueprints`) |
| `a.AnimNode.PoseHistory.DebugDrawTrajectory 1` (engine cvar) | draws the motion matching trajectory; `AniMantis.State` prints the matched clip, database, search cost |
| `-AniMantisGraph=<path> -AniMantisCrowd=<n> [-AniMantisCrowdAbp] -AniMantisWatch=<s> -AniMantisLayer=<layer>=<graph>` (command line) | development builds: every adopted mesh on one graph, a crowd after a second (`-AniMantisCrowdAbp`: on its AnimBlueprints, the perf baseline), a periodic log of frame time, matched clips, machine states and layers, a layer linked 3 s in (packaged runs; `Tools/animantis_package_check.ps1` asserts on it) |
| `AniMantis.Snapshot 1` (cvar) | every instance publishes the full snapshot |
| `AniMantis.RewindTrace 0/1` (cvar, default 1) | while a Rewind Debugger recording runs, every AniMantis component records `RewindTrace` (machines, matchers, inputs, node weights) for its Properties track; the stock Pose Search track shows the matcher ([docs/xml_v2.md](docs/xml_v2.md#rewind-debugger)) |
| Rewind Debugger "AniMantis" track (editor) | under the graph component: per state machine its states, per matcher its clips and fresh searches (database, cost), per moving node weight a curve, read from the recorded `RewindTrace` ([docs/xml_v2.md](docs/xml_v2.md#rewind-debugger)) |

`stat AniMantis` shows game-thread input gathering, worker update and evaluation, and the instance count.

## Performance notes

- A graph file compiles once per process (cache keyed by path, size and timestamp); instances share the definition.
- The full debug snapshot is off by default; machine states are always published (a few names per update).
- `owner.<Function>` inputs call through `ProcessEvent` every update: prefer properties, or `host` inputs set by handle.
- Control Rig foot IK dominates the cost of the template port (about 2/3): give it `lod="1"` so far LODs skip it.
- Update rate optimizations (URO) and parallel animation evaluation apply unchanged.
- Keep motion matching on the parallel path: forced onto the game thread its pose search costs about 10 ms per frame
  for 129 pawns (PIE, 5.8).
- Measured in 0.5 (quiet machine, 5.8) with a port of the template `ABP_Unarmed` that is not part of this repository
  (it follows Epic's sample content): 145–157 µs per character against 172–178 µs for the AnimBlueprint; a PIE crowd of
  128 ran at 14.8 ms per frame against 16.6 ms; in a packaged game the frame was dominated by rendering and gameplay
  (parity to a few percent better); layers cost nothing measurable. `AniMantis.Perf.*` repeats the measurement in a
  project that has such a port (see Tests).

## Tests

`python3 Tools/check_plugin.py --engine <engine root>` builds the plugin in a project of its own (editor, Development and
Shipping), runs its tests and prints how many of them skipped themselves, with the reason.

`AniMantis.` (compiler, v2 grammar, runtime on the template mannequin, perf, project graphs, console) and the opt-in
PIE smoke `AniMantisHost.` (`-AniMantisHostMap=<map> -AniMantisHostCrowd=<n> -AniMantisHostTimeout=<s>`; more checks
`-AniMantisHostTurn=`, `-AniMantisHostWarp=`, `-AniMantisHostPair=`, `-AniMantisHostLayers=<locomotion>,<aim>`). Packaged
game: `Tools/animantis_package_check.ps1` (BuildCookRun, a run with a crowd, assertions on the watch log).

A spec that needs something the project lacks passes with a "skipped: ..." message instead of running:

| Reason | Specs | Present in |
|---|---|---|
| no `/Game/Characters/Mannequins` | runtime, perf, editor and host specs that animate the template mannequin | a project made from the Third Person, First Person or Top Down template |
| no port of the template `ABP_Unarmed` | the specs that compare a graph with that AnimBlueprint, or run its port | a project that keeps its own port and names its folder: `[AniMantisTests] TemplatePortsDir=<dir>` in `Config/DefaultEngine.ini`, the file at `<dir>/AniMantis/Tests/unarmed_port.xml`. Ports of Epic template AnimBlueprints are not shipped under MIT |
| no clips with distance curves | distance matching | `-AniMantisDistanceStop= / Start= / Loop= / Mesh=` on the command line |
| no adoption rules, no graph assets, no `Content/AniMantis/*.xml` | the specs that check a project's own settings and graphs | a project that uses AniMantis |

The empty project `check_plugin.py` makes has none of these, so most runtime specs skip there; the compiler, grammar,
diagnostics, limits and console specs run everywhere.

## Provenance

The XML reader (`Source/AniMantis/Private/Xml/AniMantisXmlReader.*`) is a trimmed copy of AdamskAI's
`ADSKXmlReader`, used under the MIT license. The dead blending node follows D. Holden, "Dead Blending" (2023). The example graphs are
original; they reference the engine template mannequin's assets by path and include none of them.

## Known limitations

- A graph loads, compiles and resolves its assets on the game thread when a mesh activates it: the first spawn on a graph
  can hitch. Preload its graph asset (it references every animation) to avoid most of the cost.
- Graph files must sit inside the project directory.

Not ported from AnimBlueprints: Blueprint-computed variables (use pawn / owner / host inputs), blend profiles on crossfades (inertialized transitions take them), PoseSearch
interaction (multi-character) databases, Rewind Debugger anim graph node / state machine tracks (AniMantis records its
own `RewindTrace` property instead). Turn in place needs turn clips with the curves `TurnYawWeight` and `RemainingTurnYaw`.

## Licence

MIT, see [LICENSE](LICENSE).
