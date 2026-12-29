# AniMantis NodeLang

The NodeLang dialect of AniMantis: animation graphs in `.ng` text instead of XML, with NLX conditions.

**Status:** beta, version 0.4.0, Unreal Engine 5.8 and 5.9 (built and tested on Linux; Win64 and Mac not built for this
release). Needs AniMantis 0.7.0 (in [the same repository](https://github.com/RazielSun/AniMantis)) and
[UnrealNodeLang](https://github.com/RazielSun/UnrealNodeLang) 0.8.0 or later. License: [MIT](LICENSE). Changes:
[CHANGELOG.md](CHANGELOG.md).

**Why.** The XML format is strict and verbose: a state machine with ten transitions is ten lines of attributes. The same
graph in `.ng` has no closing tags or attribute quoting (about 20% fewer bytes over the test corpus), conditions read as expressions (`Speed > 10 and not Falling`) instead of
AniMantis's word operators (`Speed gt 10`), and VS Code shows the graph next to the text. Both forms compile to the same
definition (the corpus specs prove it file by file), so a project can mix them.

**Not for** a project that has no `.ng` graphs (XML needs nothing from this plugin, so leave it out), or one that does not
want the UnrealNodeLang dependency in its packaged game: `.ng` graphs are compiled at runtime, so both plugins ship.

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

![A patrol graph in VS Code, beside its nodes](docs/images/graph.png)

**Install:** copy `AniMantis`, `AniMantisNodeLang` (this repository) and [UnrealNodeLang](https://github.com/RazielSun/UnrealNodeLang) to
`<Project>/Plugins/` (copies, not symlinks), enable `AniMantisNodeLang` in the `.uproject` (it enables the other two) and
rebuild (Unreal Engine 5.8 or 5.9). No `Build.cs` change is needed: nothing in your code calls this plugin.

**First graph:** in a project made from the Third Person template, save the graph above as
`Content/AniMantis/locomotion.anim.ng`, press Play and enter `AniMantis.Use Content/AniMantis/locomotion.anim.ng` in the console; it
works wherever AniMantis takes a graph path. VS Code highlighting, completion and the graph view: `Tools/vscode-animantis/install.sh`
(`install.ps1` on Windows).

Neither AniMantis nor NodeLang knows about it. It plugs into two AniMantis extension points:

| Extension point (AniMantis) | What this plugin registers |
|---|---|
| `IAniMantisSourceReader` | a reader for `.ng` graph sources (`Content/AniMantis/x.anim.ng`): the NodeLang tree maps 1:1 onto the element tree of the XML |
| `IAniMantisConditionCompiler` | `when:` text in NLX (`Speed > 3 and not Falling`, `x in 1..3`, `x in [1, 2]`, plus the built-in aliases `gt ge lt le eq ne`), lowered to ordinary AniMantis terms |

The runtime keeps evaluating AniMantis terms on worker threads, so no NodeLang code runs in the animation update.
AniMantis compiles graph sources at runtime, so a packaged game that ships `.ng` graphs needs this plugin and UnrealNodeLang
in the build. A game without `.ng` graphs can drop the plugin; XML keeps working.

## Rules

- First line `#! nodelang 0.5 animantis` is optional; another dialect is an error (the one NodeLang header check,
  `FNodeLang::CheckHeader` with `FNodeLangHeaderRule("animantis", false)`). The header statement takes
  named arguments only (`animantis(version: 2)`; `animantis(2)` is an error). `@pos` and `"""` bodies are errors.
- Conditions: NLX text with a symbol only NLX understands (`< > = ! ( ) [ ] + * / % ' ..`) must be valid NLX.
  Text without such symbols that NLX rejects falls back to the built-in parser (e.g. `Falling eq 1`).
- `sync_valid:<group>` works in both spellings, also next to NLX symbols (`"sync_valid:Feet and Speed > 1"`, quoted: `:` ends
  an unquoted argument).
- Equality follows the AniMantis runtime (`FMath::IsNearlyEqual`), not NLX's exact `==`.
- Arithmetic on inputs, calls, strings, enums and `none` have no AniMantis term: compile error with the NLX span.
- NLX conditions apply to `.ng` graphs and to XML graphs with `<animantis conditions="nlx">` (dialect `nlx`); every
  other XML graph compiles with the built-in parser, the same as in a host without this plugin. Other condition
  compilers may be registered next to it (AniMantis condition compiler interface v2, by dialect and priority).
  `AniMantis.NodeLang.Conditions 0` hands every condition back to the built-in parser; changing it clears the AniMantis
  compile cache.
- A lowered condition has at most 64 terms (`or` chains and `in [...]` lists included).
- Versions: `static_assert` on the AniMantis interfaces (condition compiler v2, source reader v1) and
  `NODELANG_REQUIRE_API(2, 4)`: a mismatched copy does not compile.

## Tests (`AniMantisNodeLang.*`)

- `CorpusReaderParity`: every `Tests/Corpus/*.anim.ng` compiles to the same definition as its `.xml` (and every pair in
  `<TemplatePortsDir>/AniMantisNodeLang/Tests/Corpus` when the project names such a folder, see the AniMantis README).
- `CorpusConditionParity`: every corpus XML compiles to the same definition with NLX conditions as with the built-in parser.
- `NlxFormsLowerToBuiltInTerms`, `ConditionErrors`, `ReaderDiagnostics`.

Add a corpus graph with `python3 Tools/am_convert.py to-ng <graph.xml>`.

`python3 Tools/check_plugin.py --engine <engine root> --with <AniMantis dir> --with <UnrealNodeLang dir>` builds the plugin in a
project of its own and runs the tests.

## Licence

MIT, see [LICENSE](LICENSE).
