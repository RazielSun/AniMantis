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

Save `<Project>/Content/AniMantis/locomotion.xml` (the README's quick start, a copy of
[examples/locomotion.xml](../AniMantis/docs/examples/locomotion.xml)):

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

Press Play and type in the console (`` ` ``):

```
AniMantis.Use Content/AniMantis/locomotion.xml
AniMantis.State
```

The character now runs the graph instead of its AnimBlueprint (the template's has a jump machine; this graph has none,
so the character no longer plays a jump). `AniMantis.State` logs `Feet` in `Stand`, and in `Go` while you walk; the
faster you go, the more of the jog clip the pose holds.
Change `blend="0.15"` to `blend="1.0"` and save, then `AniMantis.Reload`: the next start blends over a second. A mistake
keeps the running graph and logs the file, line and diagnostic code, for example `Content/AniMantis/locomotion.xml:23: error: UnknownElement` (all codes:
[xml_v1.md](../AniMantis/docs/xml_v1.md) and [xml_v2.md](../AniMantis/docs/xml_v2.md#diagnostic-codes-added-in-v2)).
`AniMantis.Off` gives the character its AnimBlueprint back.

## 3. Every character that uses an AnimBlueprint, without code

Adoption replaces an AnimBlueprint class with a graph in every game world, for the player and every spawned character.
In `Config/DefaultGame.ini`:

```ini
[/Script/AniMantis.AniMantisSettings]
bAutoAdopt=True
+Adoptions=(AnimClass="/Game/Characters/Mannequins/Anims/Unarmed/ABP_Unarmed.ABP_Unarmed_C",Graph="Content/AniMantis/locomotion.xml")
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
	Graph->GraphPath = TEXT("Content/AniMantis/locomotion.xml"); // activates in BeginPlay
}

void AMyCharacter::SetStamina(float Amount)
{
	Graph->SetFloatInput(TEXT("Stamina"), Amount); // an input the graph declares with source="host"
}
```

(`Graph` is a `TObjectPtr<UAniMantisGraphComponent>` `UPROPERTY` of the class.) `UseGraph(TEXT("Content/AniMantis/other.xml"))`
swaps the graph at the next update, carrying playback over by node id; `GetCurrentState(TEXT("Feet"))` reads a machine.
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
references to the graph's animations; use `/Game/AniMantis/Graphs/GA_locomotion.GA_locomotion` as the graph path in adoption rules
and components. Details, and the incremental-cook setting, are in the
[plugin README](../AniMantis/README.md#using-it).

## 7. Graphs in `.ng` text

Install [UnrealNodeLang](https://github.com/RazielSun/UnrealNodeLang) and `AniMantisNodeLang/` from this repository
next to AniMantis and enable `AniMantisNodeLang`. The locomotion graph in `.ng`, with an NLX condition:

```
#! nodelang 0.5 animantis
animantis(version: 2)
inputs {
  Speed = float(source: pawn.ground_speed)
  JogAmount = float(source: pawn.ground_speed, range_in: "150 450", range_out: "0 1")
  Moving = bool(source: pawn.should_move)
}
resources {
  Idle = sequence(path: /Game/Characters/Mannequins/Anims/Unarmed/MM_Idle)
  WalkFwd = sequence(path: /Game/Characters/Mannequins/Anims/Unarmed/Walk/MF_Unarmed_Walk_Fwd)
  JogFwd = sequence(path: /Game/Characters/Mannequins/Anims/Unarmed/Jog/MF_Unarmed_Jog_Fwd)
}
graph(output: Out) {
  Out = slot(Feet)
  Feet = state_machine(entry: Stand) {
    Stand = state(StandP)
    Go = state(GoP)
    Stand -> Go (when: Moving and Speed > 10, blend: 0.15)
    Go -> Stand (when: not Moving, blend: 0.3)
  }
  StandP = sequence(asset: Idle)
  GoP = blend2(WalkP, JogP, alpha: JogAmount)
  WalkP = sequence(asset: WalkFwd, sync: stride)
  JogP = sequence(asset: JogFwd, sync: stride)
}
```

Save it as `Content/AniMantis/locomotion.anim.ng` and use it like the XML file: `AniMantis.Use Content/AniMantis/locomotion.anim.ng`.
`python3 Plugins/AniMantisNodeLang/Tools/am_convert.py to-ng Content/AniMantis/locomotion.xml` converts an XML graph. For VS
Code (highlighting, hover, completion, the graph view): `Plugins/AniMantisNodeLang/Tools/vscode-animantis/install.sh`
(`install.ps1` on Windows), which installs the NodeLang extension from UnrealNodeLang first.

## What next

- [AniMantis/docs/examples](../AniMantis/docs/examples): motion matching with warping and IK, an aim offset layered over
  the upper body, a walk-and-talk layer with smoothed host inputs, a mesh that copies another.
- [xml_v2.md](../AniMantis/docs/xml_v2.md): every node, input and diagnostic.
- The plugin README's *Known limitations*, before you plan a whole game on it.
