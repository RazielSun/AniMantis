# AniMantis

<p>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="License: MIT"></a>
  <img src="https://img.shields.io/badge/Unreal_Engine-5.8_%7C_5.9-313131.svg" alt="Unreal Engine 5.8 and 5.9">
  <img src="https://img.shields.io/badge/tested_on-Linux-lightgrey.svg" alt="Tested on Linux">
  <img src="https://img.shields.io/badge/AniMantis-0.7.0_beta-orange.svg" alt="AniMantis 0.7.0 beta">
</p>

Animation graphs for Unreal Engine written as text files. A graph (state machines, blends, layers, IK, motion matching)
is compiled into an immutable definition and run on the engine's own animation nodes by a custom anim instance proxy:
no AnimBlueprint is in the active path, while montages, notifies, sync groups, Control Rig and Sequencer keep working.

**Status:** beta. AniMantis 0.7.0 and AniMantisNodeLang 0.4.0, for Unreal Engine 5.8 and 5.9 (built and tested on Linux
for this release; Win64 and Mac were not built for it, see [What was run](#what-was-run)). The graph format and the C++
API may still change between minor versions; breaking changes are marked in each plugin's changelog. License:
[MIT](LICENSE).

<p align="center"><img src="docs/images/look_around.png" alt="An AniMantis graph file on the left (inputs, resources and a graph with a state machine, a layered blend and an aim offset) and, on the right, the pose graph drawn from that file: each node with its kind and arguments, wired to the nodes it reads" width="100%"></p>

*The picture is [AniMantis/docs/examples/look_around.xml](AniMantis/docs/examples/look_around.xml) drawn by
[Tools/draw_graph.py](Tools/draw_graph.py): the file, and the structure the compiler reads from it.*

| Folder | Plugin |
|---|---|
| [AniMantis](AniMantis/README.md) | the graph format (XML), the compiler, the runtime, adoption of existing characters, the console and the editor tools |
| [AniMantisNodeLang](AniMantisNodeLang/README.md) | optional: the same graphs in shorter `.ng` text with NLX conditions, and a VS Code graph view; also needs [UnrealNodeLang](https://github.com/RazielSun/UnrealNodeLang) |

## What a graph looks like

[AniMantis/docs/examples/locomotion.xml](AniMantis/docs/examples/locomotion.xml): a state machine stands or moves, and
moving cross-fades a forward walk into a forward jog by ground speed, on the template mannequin's clips.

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

The same graph in `.ng` text is
[AniMantisNodeLang/Tests/Corpus/AniMantis__locomotion.anim.ng](AniMantisNodeLang/Tests/Corpus/AniMantis__locomotion.anim.ng).
The `AniMantis.Runtime.Examples` spec compiles every example and runs this one on the mannequin.

## Why

An AnimBlueprint is a binary asset edited in a graph editor. That is a fine place to build one character, and a hard
place to keep twenty of them in step:

- **It does not diff or merge.** Two people changing one AnimBlueprint conflict on a `.uasset`; a reviewer cannot see
  what a pull request changed in a state machine. An AniMantis graph is a text file: it diffs line by line, merges like
  code, and a tool or a coding agent can write it.
- **It reloads without a recompile.** `AniMantis.Reload` swaps the edited graph into the running character in PIE, a
  standalone game or a development build, carrying playback and machine states over by node id.
- **It puts an existing game on text graphs without code changes.** Adoption rules in `DefaultGame.ini` move every
  mesh that runs a listed AnimBlueprint onto a graph at BeginPlay, and a game that calls `LinkAnimClassLayers` keeps
  doing so: a rule maps the layer class to layer graphs.
- **It is checked before it runs.** Unknown inputs, resources, node kinds, arguments and cycles are compile errors with
  file and line, not a broken pose at runtime; the tests compile every example the repository has.
- **It runs the engine's nodes, not a copy of them.** Sequence players, blend spaces, aim offsets, inertialization,
  Control Rig, the PoseSearch motion matching node, warping and IK are the stock `FAnimNode_*` structs, updated on the
  worker threads like an AnimBlueprint's; a few nodes are AniMantis's own (dead blending, a distance-matching clip player over the stock sequence player).

It is **not for** projects that want to author and debug animation visually inside the editor (there is no AniMantis
graph editor; the VS Code graph view is read-only), logic that lives in an AnimBlueprint's event graph or thread-safe
functions (AniMantis reads pawn, owner and host inputs; it has no Blueprint code), or someone looking for animations: it
ships none, and its examples use the engine's template mannequin. What else it does not do is under each plugin's
*Known limitations*.

## Compared with Lyra and the Game Animation Sample

The two animation references most Unreal users know are **Lyra** (Lyra Starter Game: the mannequin AnimBlueprint
`ABP_Mannequin_Base` with linked anim layers per weapon, distance matching for starts, stops and pivots from the
Animation Locomotion Library, stride and orientation warping, turn in place, foot placement, thread-safe update
functions) and the **Game Animation Sample** (GASP: a character driven by motion matching on the PoseSearch plugin over
several hundred motion-captured clips, databases picked with Chooser tables, a trajectory predicted from the movement
component, motion-warped traversal such as vaults and mantles, and an experimental state machine path). Both are
projects you open and build on: content plus AnimBlueprints.

AniMantis is not a third sample of the same kind. It is a different layer: the *container* that holds a graph and runs
it, where Lyra and GASP are *graphs and content* built in the container Epic ships. The nodes Lyra and GASP use are, for
the most part, the same engine nodes an AniMantis graph runs, so the question is how you want to write and maintain the
graph, not which locomotion technique is better.

| | Lyra (AnimBlueprint) | Game Animation Sample (AnimBlueprint) | AniMantis |
|---|---|---|---|
| What it is | a sample game and its character animation | a sample project for motion-matched locomotion | a plugin: graph format, compiler and runtime |
| Animations included | yes (the Lyra mannequin set) | yes (several hundred mocap clips) | none; examples use the template mannequin |
| Where the graph lives | AnimBlueprint assets, edited in the editor | AnimBlueprint assets, edited in the editor | text files (`.xml`, or `.ng` with AniMantisNodeLang), any editor |
| Locomotion approach | state machines, distance matching, warping | motion matching, choosers, warping | either: state machines and distance matching, or the PoseSearch motion matching node, with warping and IK |
| Per-weapon / per-stance graphs | linked anim layers (`LinkAnimClassLayers`) | layers and choosers | `layer` nodes; existing `LinkAnimClassLayers` calls are mapped by rules |
| Game logic for the graph | event graph and thread-safe functions | event graph, functions, choosers | inputs read from the pawn, the owner's properties, or set by game code (`SetHostFloat`); no Blueprint code |
| Diff, merge, review | binary assets | binary assets | text |
| Change while the game runs | recompile the AnimBlueprint (PIE) | recompile the AnimBlueprint (PIE) | `AniMantis.Reload`, also in a development build |
| Editor tooling | the full AnimBlueprint editor: live preview, pose watch, anim graph debugging, Rewind Debugger tracks | the same | console commands, a Rewind Debugger track of its own, a read-only graph view in VS Code; no in-editor preview |
| Support | Epic, documentation, a large community | Epic, documentation, a large community | one author, beta |

Where they are better. **Lyra** and **GASP** come with what AniMantis does not have at all: finished, polished
animation content, and the AnimBlueprint editor, in which an animator sees the pose while editing, watches values on a
live preview and steps through the graph; for one character tuned by an animator, that loop is faster than editing
text. Their logic can be any Blueprint code, where AniMantis only reads inputs. GASP's chooser-driven database selection
and traversal setup are deeper than anything AniMantis ships (AniMantis can switch databases by input masks, and game
code does the choosing). Both are maintained by Epic, documented, and used by far more people. Pick AniMantis when the
problem is keeping many characters' graphs reviewable, mergeable, reloadable and generated by tools, or putting an
existing game on such graphs without touching its code, not when you need animation content or a visual editor. You can
also use both: the techniques these samples teach can be written as AniMantis graphs over your own content. This
comparison is by features and approach, from each project's public documentation; nothing was measured for it.

## Install

1. A C++ project on Unreal Engine 5.8 or 5.9 (a Blueprint-only project gets a C++ class from **Tools > New C++ Class**
   first). For the quick start, one made from the **Third Person** template, which has the mannequin it uses.
2. Copy or clone the plugins into `<Project>/Plugins/`:

   ```bash
   git clone https://github.com/RazielSun/AniMantis Plugins/AniMantisRepo
   ```

   then move `AniMantisRepo/AniMantis` (and, for `.ng` graphs, `AniMantisRepo/AniMantisNodeLang` plus
   [UnrealNodeLang](https://github.com/RazielSun/UnrealNodeLang)) to `<Project>/Plugins/`. Unreal finds a plugin in any
   folder under `Plugins/`, so leaving them inside `AniMantisRepo/` works too. Do not symlink them: UnrealBuildTool can
   fail on a plugin reached through a link. Plugins kept outside the project are listed in the `.uproject`'s
   `AdditionalPluginDirectories`, but graph files must sit inside the project.
3. Enable AniMantis in the `.uproject` (or **Edit > Plugins > Animation > AniMantis**). It enables the engine plugins it
   needs (Control Rig, Pose Search, Motion Warping, Animation Locomotion Library, IK Rig, Animation Insights):

   ```json
   "Plugins": [ { "Name": "AniMantis", "Enabled": true } ]
   ```

4. Only for C++ that uses AniMantis types (the component, `UAniMantisAnimInstance`), add the module to your game
   module's `Build.cs`:

   ```csharp
   PublicDependencyModuleNames.AddRange(new string[] { "AniMantis" });
   ```

5. Build the editor target. The test modules are editor-only; a game build carries neither the specs nor `CQTest`.

## Quick start

See [AniMantis/README.md](AniMantis/README.md#quick-start): one graph file, Play, one console command. The same steps,
then adoption, the component, layers and a cooked build, are in [docs/getting-started.md](docs/getting-started.md).

## Documentation

Read these in this order:

| Document | For |
|---|---|
| [docs/getting-started.md](docs/getting-started.md) | The first graph, putting existing characters on graphs, the component from C++, layers, a cooked build, `.ng` graphs |
| [AniMantis/README.md](AniMantis/README.md) | The plugin: settings, console, performance notes, limitations |
| [AniMantis/docs/xml_v2.md](AniMantis/docs/xml_v2.md), [xml_v1.md](AniMantis/docs/xml_v1.md) | Every input, resource and node of the format, and the diagnostic codes |
| [AniMantis/docs/examples](AniMantis/docs/examples) | Example graphs on the template mannequin |
| [AniMantisNodeLang/README.md](AniMantisNodeLang/README.md) | `.ng` graphs, NLX conditions, the VS Code dialect |
| [AniMantis/CHANGELOG.md](AniMantis/CHANGELOG.md), [AniMantisNodeLang/CHANGELOG.md](AniMantisNodeLang/CHANGELOG.md) | What changed per version |
| [CONTRIBUTING.md](CONTRIBUTING.md), [AniMantis/AGENTS.md](AniMantis/AGENTS.md) | Working on the plugins |

**Coding agents** in a project that uses AniMantis: add a line to the project's own `AGENTS.md` / `CLAUDE.md` such as
"Animation graphs: AniMantis plugin; graphs are `Content/AniMantis/*.xml` text, read
`Plugins/AniMantis/docs/xml_v2.md` before writing one; `AniMantis.Reload` in the console applies an edit, and the log
(`LogAniMantis`) names the file and line of a compile error". The plugin's own `AGENTS.md` is for working on the plugin.

## What was run

Unreal Engine 5.8 and 5.9 only; earlier engines are not checked.

| Engine, platform | Version, date | What ran |
|---|---|---|
| 5.9.0 and 5.8.4, Linux (bundled clang) | AniMantis 0.7.0, AniMantisNodeLang 0.4.0, 2026-12-29 | `check_plugin.py` for each plugin from this repository (AniMantisNodeLang with UnrealNodeLang 0.8.0): editor, Development and Shipping builds of a project holding only the plugins, then every spec: AniMantis 332 of 332 passed (94 skipped themselves for lack of the template mannequin and other content), AniMantisNodeLang 19 of 19, on each engine. In a project made from the Third Person template, on each engine: the quick start in a headless game, and AniMantis 332 of 332 with 17 skips. On 5.9.0 also `BuildPlugin -StrictIncludes` for both plugins, the `.ng` graph, adoption and the C++ component of the getting-started page ([proof](docs/proofs/2026-12-29-linux-check-plugin/README.md)) |
| Win64, Mac | | not built for this release |

## Test

`python3 AniMantis/Tools/check_plugin.py --engine <engine root>` builds AniMantis alone in a throwaway project (editor,
Development, Shipping) and runs every `AniMantis.` spec;
`python3 AniMantisNodeLang/Tools/check_plugin.py --engine <engine root> --with AniMantis --with <UnrealNodeLang dir>`
does the same for the bridge. Specs that need the template mannequin skip themselves in that empty project and say so;
the script prints how many and why. `python3 Tools/check_repo.py` runs the checks that need no engine.

## License

MIT, see [LICENSE](LICENSE). Issues and pull requests: [CONTRIBUTING.md](CONTRIBUTING.md).
