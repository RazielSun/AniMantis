# Getting started

From an empty project to characters on text graphs. Every step uses the engine's template mannequin, so start from a
project made from the **Third Person** template (C++ or Blueprint; a Blueprint project needs one C++ class first, from
**Tools > New C++ Class**, so that it can build plugins). Paths in graphs are project-relative; graph files live under
`Content/AniMantis/`.

## 1. Install

Copy `AniMantis/` from this repository to `<Project>/Plugins/AniMantis` (a copy or a clone, not a symlink), enable it in
the `.uproject` and build the editor, as in the [README](../README.md#install). On the first start the editor enables
the engine plugins AniMantis needs (Control Rig, Pose Search, Motion Warping, Animation Locomotion Library, IK Rig,
Animation Insights).

## 2. The first graph

Save `<Project>/Content/AniMantis/walk.xml` (the README's quick start):

```xml
<animantis version="2">
  <inputs>
    <float id="Speed" source="pawn.ground_speed"/>
    <float id="Direction" source="pawn.velocity_yaw"/>
    <bool id="Moving" source="pawn.should_move"/>
  </inputs>
  <resources>
    <sequence id="Idle" path="/Game/Characters/Mannequins/Anims/Unarmed/MM_Idle.MM_Idle"/>
    <blendspace id="Walk" path="/Game/Characters/Mannequins/Anims/Unarmed/BS_Idle_Walk_Run.BS_Idle_Walk_Run"/>
  </resources>
  <graph output="Out">
    <slot id="Out" source="Loco"/>
    <state_machine id="Loco" entry="Stand">
      <state id="Stand" pose="IdleP"/>
      <state id="Move" pose="WalkP"/>
      <transition from="Stand" to="Move" when="Moving" blend="0.2"/>
      <transition from="Move" to="Stand" when="not Moving" blend="0.25"/>
    </state_machine>
    <sequence id="IdleP" asset="Idle"/>
    <blendspace id="WalkP" asset="Walk" x="Direction" y="Speed"/>
  </graph>
</animantis>
```

Press Play and type in the console (`` ` ``):

```
AniMantis.Use Content/AniMantis/walk.xml
AniMantis.State
```

The character now runs the graph instead of its AnimBlueprint (the template's has a jump machine; this graph has none,
so the character no longer plays a jump). `AniMantis.State` logs `Loco` in `Stand`, and in `Move` while you walk.
Change `blend="0.2"` to `blend="1.0"` and save, then `AniMantis.Reload`: the next start blends over a second. A mistake
keeps the running graph and logs the file, line and diagnostic code, for example `Content/AniMantis/walk.xml:14: error: UnknownElement` (all codes:
[xml_v1.md](../AniMantis/docs/xml_v1.md) and [xml_v2.md](../AniMantis/docs/xml_v2.md#diagnostic-codes-added-in-v2)).
`AniMantis.Off` gives the character its AnimBlueprint back.

## 3. Every character that uses an AnimBlueprint, without code

Adoption replaces an AnimBlueprint class with a graph in every game world, for the player and every spawned character.
In `Config/DefaultGame.ini`:

```ini
[/Script/AniMantis.AniMantisSettings]
bAutoAdopt=True
+Adoptions=(AnimClass="/Game/Characters/Mannequins/Anims/Unarmed/ABP_Unarmed.ABP_Unarmed_C",Graph="Content/AniMantis/walk.xml")
```

Press Play: `AniMantis.Stats` counts the adopted meshes, and
`AniMantis.Adopt off` hands them back for a comparison. `AniMantis.Crowd 50` spawns fifty copies of the player's class
as a performance scene (`AniMantis.Crowd 50 abp` keeps their AnimBlueprint, for the baseline); `stat AniMantis` shows
the cost. More settings (`SlotAliases` for Sequencer, `LayerRules`, scan and retry times) are in the
[plugin README](../AniMantis/README.md#using-it).

## 4. One actor from C++

Add `"AniMantis"` to your module's `PublicDependencyModuleNames`, then give an actor the component:

```cpp
#include "AniMantisGraphComponent.h"

AMyCharacter::AMyCharacter()
{
	Graph = CreateDefaultSubobject<UAniMantisGraphComponent>(TEXT("AniMantisGraph"));
	Graph->GraphPath = TEXT("Content/AniMantis/walk.xml"); // activates in BeginPlay
}

void AMyCharacter::Tired(float Amount)
{
	Graph->SetFloatInput(TEXT("Exertion"), Amount); // an input the graph declares with source="host"
}
```

(`Graph` is a `TObjectPtr<UAniMantisGraphComponent>` `UPROPERTY` of the class.) `UseGraph(TEXT("Content/AniMantis/other.xml"))`
swaps the graph at the next update, carrying playback over by node id; `GetCurrentState(TEXT("Loco"))` reads a machine.
Other plugins can drive host inputs without depending on AniMantis: `UAniMantisAnimInstance::SetHostFloat` is a
`UFUNCTION` callable by name ([talk_layer.xml](../AniMantis/docs/examples/talk_layer.xml)).

## 5. Layers for weapons and stances

A `layer` node runs another graph that game code swaps at runtime, the way an AnimBlueprint uses
`LinkAnimClassLayers`; the layer reads the host's inputs by id and gets the host's pose as its `input_pose`. See
[xml_v2.md, Linked layers](../AniMantis/docs/xml_v2.md#linked-layers) and `UAniMantisGraphComponent::LinkLayer`. A game
that already calls `LinkAnimClassLayers` maps its layer classes to graphs with `LayerRules` and changes no code.

## 6. A cooked build

Graph files are compiled at runtime, so a packaged game needs them, or graph assets that carry them:

```
AniMantis.MakeGraphAsset all
```

in the editor console writes `/Game/AniMantis/Graphs/GA_<name>` for every `Content/AniMantis/*.xml`, holding hard
references to the graph's animations; use `/Game/AniMantis/Graphs/GA_walk.GA_walk` as the graph path in adoption rules
and components. Details, and the incremental-cook setting, are in the
[plugin README](../AniMantis/README.md#using-it).

## 7. Graphs in `.ng` text

Install [UnrealNodeLang](https://github.com/RazielSun/UnrealNodeLang) and `AniMantisNodeLang/` from this repository
next to AniMantis and enable `AniMantisNodeLang`. The walk graph in `.ng`, with an NLX condition:

```
#! nodelang 0.5 animantis
animantis(version: 2)
inputs {
  Speed = float(source: pawn.ground_speed)
  Moving = bool(source: pawn.should_move)
}
resources {
  Idle = sequence(path: /Game/Characters/Mannequins/Anims/Unarmed/MM_Idle)
  Walk = blendspace(path: /Game/Characters/Mannequins/Anims/Unarmed/BS_Idle_Walk_Run)
}
graph(output: Out) {
  Out = slot(Loco)
  Loco = state_machine(entry: Stand) {
    Stand = state(IdleP)
    Move = state(WalkP)
    Stand -> Move (when: Moving and Speed > 10, blend: 0.2)
    Move -> Stand (when: not Moving, blend: 0.25)
  }
  IdleP = sequence(asset: Idle)
  WalkP = blendspace(asset: Walk, x: 0, y: Speed)
}
```

Save it as `Content/AniMantis/walk.anim.ng` and use it like the XML file: `AniMantis.Use Content/AniMantis/walk.anim.ng`.
`python3 Plugins/AniMantisNodeLang/Tools/am_convert.py to-ng Content/AniMantis/walk.xml` converts an XML graph. For VS
Code (highlighting, hover, completion, the graph view): `Plugins/AniMantisNodeLang/Tools/vscode-animantis/install.sh`
(`install.ps1` on Windows), which installs the NodeLang extension from UnrealNodeLang first.

## What next

- [AniMantis/docs/examples](../AniMantis/docs/examples): motion matching with warping and IK, an aim offset layered over
  the upper body, smoothed inputs driving an additive layer, a walk-and-talk layer, a mesh that copies another.
- [xml_v2.md](../AniMantis/docs/xml_v2.md): every node, input and diagnostic.
- The plugin README's *Known limitations*, before you plan a whole game on it.
