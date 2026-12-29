# Contributing

- **Questions and bugs:** open an issue on GitHub. For a bug give the plugin versions (`VersionName` in
  `AniMantis.uplugin`, and in `AniMantisNodeLang.uplugin` and `UnrealNodeLang.uplugin` for `.ng` graphs), the engine
  version, the platform, the smallest graph that shows it, and the `LogAniMantis` lines (`AniMantis.Dump` logs the full
  snapshot of the player's graph: inputs, machine states, node weights).
- **The `.ng` parser, NLX expressions and the NodeLang VS Code extension** belong to
  [UnrealNodeLang](https://github.com/RazielSun/UnrealNodeLang) and the [nodelang](https://github.com/RazielSun/nodelang)
  library; AniMantisNodeLang only maps them onto AniMantis.
- **Graphs you contribute** (examples, test corpus) must be your own work. Text ports of AnimBlueprints from Epic's
  templates or samples (Lyra, the Game Animation Sample, the Third Person template) follow Epic content and cannot be
  accepted under MIT; reference the template's assets by path instead, as the examples do.

## Making a change

1. Read [AniMantis/AGENTS.md](AniMantis/AGENTS.md): the rules hold for people too.
2. Add a test in `AniMantis/Source/AniMantisTests/Specs/<Folder>/` (it registers `AniMantis.<Folder>.*`) or
   `AniMantisNodeLang/Source/AniMantisNodeLangTests/Specs/`. A new example graph goes into `AniMantis/docs/examples/` and,
   converted with `python3 AniMantisNodeLang/Tools/am_convert.py to-ng <graph.xml>`, into the NodeLang test corpus.
3. Run the checks on Unreal Engine 5.8 and 5.9, or say which one you have:

   ```
   python3 AniMantis/Tools/check_plugin.py --engine <engine root>
   python3 AniMantisNodeLang/Tools/check_plugin.py --engine <engine root> --with AniMantis --with <UnrealNodeLang plugin dir>
   python3 Tools/check_repo.py
   ```

   Each builds the plugin alone in a throwaway project (editor, Development, Shipping) and runs its tests. Specs that
   need the template mannequin skip themselves there, and the script prints how many; for a change to the runtime, also
   run `AniMantis.` in a project made from the Third Person template.
4. Describe a visible change in the plugin's `CHANGELOG.md`, and in `AniMantis/docs/xml_v2.md` when it changes the
   format. A change to the node kinds or their arguments changes
   `AniMantisNodeLang/Tools/vscode-animantis/animantis.schema.json`: the `AniMantisNodeLang.Schema` spec says how to take
   the regenerated file.
5. In the pull request, say what you ran and what you could not check.

**Where a pull request goes.** This repository is exported from a private one, where AniMantis is developed. Pull requests
are welcome: a merged one is applied there and comes back with the next export, so its commit here may be replaced by
the export's.

Contributions are licensed under [MIT](LICENSE). There is no CLA.
