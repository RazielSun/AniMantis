# Changelog

## 0.4.0 — 2026-12-29

- The VS Code extension id is `razielsun.animantis-vscode` (it was `local.animantis-vscode`). `install.sh` and
  `install.ps1` remove the old install.
- The README's graph is the `.ng` form of AniMantis's `locomotion.xml`; the corpus pair of `exertion.xml` left with it.
- **Breaking: depends on UnrealNodeLang 0.8.0**, the NodeLang plugin under its new name: the descriptor names
  `UnrealNodeLang`, the modules depend on `UnrealNodeLang` and `UnrealNodeLangCompiler`. Assets keep loading (the plugin
  redirects `/Script/NodeLang*`).
- Open source under MIT, released with AniMantis 0.7.0.
- `sync_valid:<group>` compiles in NLX conditions; before, `sync_valid:Feet and Speed > 1` was an error. A group name may hold any character
  the built-in syntax takes (`sync_valid:Feet-L`).
- `foot_placement(Pose, ...)`: its source may be positional, as in every other node.
- The schema is generated from the plugins' own graphs only; `install.ps1` copies it (Windows had no completion); the install
  scripts find UnrealNodeLang next to this plugin or in `NODELANG_DIR`.
- `Tools/vscode-animantis`, a data-only extension for the NodeLang graph view, hover and completion.
- The test corpus holds only original graphs (16 pairs); ports of the engine template AnimBlueprints left it. The corpus
  specs also check the pairs under a project's `[AniMantisTests] TemplatePortsDir`, if it names one.
- `Resources/Icon128.png`.

The first public release; earlier versions were not published.
