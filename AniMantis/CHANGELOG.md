# Changelog

## 0.7.0 — 2026-12-29

- The quick start and getting started use `docs/examples/locomotion.xml` (a walk and a jog by ground speed, an original
  graph) instead of a graph on the template's `BS_Idle_Walk_Run`. `docs/examples/exertion.xml`, which followed the
  template `ABP_Unarmed`, is not shipped. Its smoothed inputs (`rise` / `fall`) remain in `talk_layer.xml`; no example shows an
  `additive` node now ([xml_v2.md](docs/xml_v2.md) documents it).
- Open source under MIT. Supported engines: 5.8 and 5.9.
- **A reflected engine member is type-checked before it is written** (Control Rig, motion matching, blend stack, mirror):
  an engine that retyped one gets an error in the log, not a reinterpreted value.
- **A multi-process cook keeps the graph text.** A cook worker saved graph assets with an empty text (the refresh ran only
  in the director process), so the packaged graph could not compile. The asset now refreshes itself in `PreSave`.
- **An incremental cook follows the graph files.** An asset is cooked again when its source file or a layer graph file it
  names changes. An editor save after a cook in the same session no longer writes the cook's folded layouts.
- `AniMantisTests` is an Editor module, finds its fixtures wherever the plugin is, and the plugin no longer enables the
  `CQTest` plugin. New `Tools/check_plugin.py`; it prints how many tests skipped themselves and why.
- **The examples are original graphs.** The text ports of the engine template AnimBlueprints (`unarmed`, `mm_unarmed`,
  `combat`, `platforming`, `tp_rifle`, `fp_copy`, `fp_weapon`) are no longer shipped, since they follow Epic sample
  content; new examples `motion_matching.xml`, `look_around.xml` and `attached_copy.xml` cover the same node kinds. The
  specs that compare a graph with the template `ABP_Unarmed` read a project's own port from
  `[AniMantisTests] TemplatePortsDir` and skip themselves without one.
- The four `AniMantis.Compiler.SourcePath` rows that compile the plugin's fixtures ran nowhere (a plugin inside the
  project was taken for one outside it); they run now.
- `Resources/Icon128.png`.

The first public release; earlier versions were not published.
