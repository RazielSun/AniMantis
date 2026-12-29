# AniMantis 0.7.0 and AniMantisNodeLang 0.4.0 build alone and pass their tests on UE 5.9.0 and 5.8.4; the quick start runs in a Third Person template project

Date: 2026-12-29
Machine: AMD Ryzen 7 8845HS, Linux 7.0, UE 5.9.0 and 5.8.4 (each with its bundled clang toolchain), python3
Commit: the export in this repository's working tree, before it was committed; UnrealNodeLang 0.8.0 from its repository

## Commands

From the root of this repository, once per engine, one after the other (two UnrealBuildTool runs at once collide on
their shared log file), each with a work folder of its own:

```bash
python3 AniMantis/Tools/check_plugin.py --engine <engine root> --work <work>
python3 AniMantisNodeLang/Tools/check_plugin.py --engine <engine root> --with AniMantis --with <UnrealNodeLang checkout> --work <work>
```

Strict includes (no unity build, no shared PCH), 5.9.0 only:

```bash
<5.9.0 root>/Engine/Build/BatchFiles/RunUAT.sh BuildPlugin -Plugin=$PWD/AniMantis/AniMantis.uplugin \
  -Package=<dir> -StrictIncludes -TargetPlatforms=Linux
<5.9.0 root>/Engine/Build/BatchFiles/RunUAT.sh BuildPlugin -Plugin=$PWD/AniMantisNodeLang/AniMantisNodeLang.uplugin \
  -Dependencies=$PWD/AniMantis/AniMantis.uplugin -Dependencies=<UnrealNodeLang checkout>/UnrealNodeLang.uplugin \
  -Package=<dir> -StrictIncludes -TargetPlatforms=Linux
```

The quick start needs the template mannequin, which the `check_plugin.py` project lacks. So, on each engine, a project
was made the way the editor's **Third Person** (C++) template makes one: `Templates/TP_ThirdPerson` copied with its
shared content packs (`Templates/TemplateResources/High/{Characters,LevelPrototyping,Input}/Content` under
`Content/<pack>`), the three plugins put in `Plugins/`, `AniMantis` and `AniMantisNodeLang` enabled in the `.uproject`,
the editor target built. Then:

1. The README's `locomotion.xml` and AniMantisNodeLang's `locomotion.anim.ng` saved under `Content/AniMantis/`, copied
   from the READMEs by a script (the XML is byte for byte `AniMantis/docs/examples/locomotion.xml`).
2. No display was used, so instead of pressing Play: `UnrealEditor TP_ThirdPerson.uproject /Game/ThirdPerson/Lvl_ThirdPerson
   -game -nullrhi -ExecCmds="quickstart.run <graph>"`, where `quickstart.run` is a console command in the game module
   that runs, one to three seconds apart, `AniMantis.Use <graph>`, `AniMantis.State`, `AniMantis.Stats`, then walks the
   player forward for three seconds (`AddMovementInput`), and runs `AniMantis.State` while walking and after stopping.
3. Getting started section 3: the adoption lines added to `Config/DefaultGame.ini`, the same run without `AniMantis.Use`.
4. Getting started section 4: its C++ (`UAniMantisGraphComponent` with `GraphPath`, `SetFloatInput`) pasted into a
   character class with the template mesh, `AniMantis` added to the module's `Build.cs`, one spawned in the level.
5. Every `AniMantis.` and `AniMantisNodeLang.` spec in that project (`UnrealEditor-Cmd ... -ExecCmds="Automation RunTests
   AniMantis.;Quit"`), where the template mannequin is present.

## Result

The quick start was first run with a `walk.xml` graph; it was rerun on both engines with `locomotion.xml`, which
replaced it, and the lines below are from that rerun (same projects, same plugin code).


- `check_plugin.py`, both plugins, both engines: `ok build: PluginCheckEditor Linux Development, PluginCheck Linux
  Development, PluginCheck Linux Shipping`, then

  | Plugin | 5.9.0 | 5.8.4 |
  |---|---|---|
  | AniMantis | 332 of 332 passed (94 of them skipped themselves) | 332 of 332 passed (94 of them skipped themselves) |
  | AniMantisNodeLang | 19 of 19 passed (0 skipped) | 19 of 19 passed (0 skipped) |

  The 94 AniMantis skips in that empty project, as `check_plugin.py` lists them: 76 no `/Game/Characters/Mannequins`;
  10 no port of the template `ABP_Unarmed` (not shipped, see the AniMantis README, *Tests*); 2 a montage on a simulated
  proxy that needs the mannequin's `MM_Land`; 3 clips with distance curves (command-line options); 1 each no adoption
  rules, no graph assets, no `Content/AniMantis/*.xml`.
- `BuildPlugin -StrictIncludes`: `BUILD SUCCESSFUL` for both plugins (UnrealEditor, UnrealGame Development, UnrealGame
  Shipping). The first run failed in five files that relied on includes a unity build had pulled in
  (`AssetRegistry/AssetData.h`, `Misc/PackageName.h`, `Animation/AnimSequence.h`, and `Misc/AutomationTest.h` before a
  `WITH_AUTOMATION_TESTS` test); they were added. The packages hold `README.md`, `LICENSE`, `CHANGELOG.md`,
  `Resources/Icon128.png`, and AniMantis's `docs/` (with the examples and images) and `Fixtures/`, AniMantisNodeLang's
  `Tests/` and `Tools/vscode-animantis`.
- Quick start, XML, 5.9.0 (5.8.4 printed the same lines with other times):

  ```
  quickstart> AniMantis.Use Content/AniMantis/locomotion.xml
  LogAniMantis: AniMantis using Content/AniMantis/locomotion.xml, revision 1
  quickstart> AniMantis.State
  LogAniMantis: AniMantis Feet: Stand (1.61s, weight 1.00, 0 transitions)
  LogAniMantis: AniMantis: 1 active instances, 0 adopted, 0 adoption failures, crowd 0, 1 cached definitions
  quickstart> walking at 500 cm/s
  LogAniMantis: AniMantis Feet: Go (2.79s, weight 1.00, 1 transitions)
  LogAniMantis: AniMantis Feet: Stand (3.23s, weight 1.00, 2 transitions)
  ```

- The same with `locomotion.anim.ng` (5.9.0): `AniMantis using Content/AniMantis/locomotion.anim.ng`, then `Stand`,
  `Go` while walking, `Stand` again.
- A copy of `locomotion.xml` with `<blend2` misspelt `<blend3` (5.9.0): `Content/AniMantis/typo.xml:23: error:
  UnknownElement: unknown element <blend3>`, the line getting started quotes.
- Adoption (5.9.0): `AniMantis adopted BP_ThirdPersonCharacter_C_0.CharacterMesh0 -> Content/AniMantis/locomotion.xml`
  at load, `1 active instances, 1 adopted`, then `Stand`, `Go`, `Stand`.
- The component from C++ (5.9.0): compiled; the spawned character reported `graph active 1, driving mesh 1, Feet state
  Stand`.
- Specs in the Third Person project: AniMantis 332 of 332 passed with 17 skips on both engines (10 no template port,
  2 montage on a proxy, 3 distance-curve clips, 1 no adoption rules, 1 no graph assets): the 76 mannequin specs that skip
  in the empty project run and pass here. AniMantisNodeLang 19 of 19.
- `python3 Tools/check_repo.py`: 0 findings.

## Not shown

- Win64 and Mac: neither was built for this release. 5.8.4: no strict-includes build; on 5.8.4 the quick start was run
  with the XML graph only (not `.ng`, adoption or the component).
- No editor UI was looked at (`-nullrhi` throughout) and Play in the editor (PIE) was not used; that the character
  *looks* right was not checked, only the graph's machine states and the logs.
- The 10 specs that need a port of `ABP_Unarmed`, the distance-matching specs and the proxy-montage specs did not run
  outside the project AniMantis is developed in. The opt-in `AniMantisHost.` PIE smoke was not run.
- Getting started sections 5 to 7 beyond the `.ng` graph (layers, a cooked build, the VS Code install script) were not
  run in this project; the specs cover layers and graph assets. The VS Code dialect has no tests of its own; the
  in-editor suite of the project it is developed in (12 of 12, four of them on the AniMantis dialect) passed.
- A cooked or packaged game.
- After `exertion.xml` left the examples, the specs were run again in the project AniMantis is developed in
  (`AniMantis.` 398 of 398, `AniMantisNodeLang.` 19 of 19), not with `check_plugin.py` or in the Third Person project:
  the counts above are from before that change.
