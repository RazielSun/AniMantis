# AGENTS.md — AniMantis

Rules for a coding agent working inside the AniMantis plugin. Links and paths are relative to this plugin.
A host project's own `AGENTS.md` / `CLAUDE.md` rules apply on top of these.

- **Tests live in `AniMantisTests`.** Specs sit under `Source/AniMantisTests/Specs/<Folder>/` and register `AniMantis.<Folder>.*`;
  the PIE smoke on a host map is `AniMantisHost.*` (opt-in filter). Runtime, perf and host specs need the template
  mannequin and skip themselves without it.
- **No host dependencies.** The plugin never depends on a host project or on a game plugin.
- **Expat stays private.** No public header includes `expat.h` or the private XML reader header.
- **No Epic-derived graphs.** Examples, fixtures and test graphs are original; a text port of a template or sample
  AnimBlueprint (Third Person, Lyra, the Game Animation Sample) never enters the plugin. Specs that need one read it from
  the project's `[AniMantisTests] TemplatePortsDir` and skip themselves without it.
- **No `.uasset` content.** `CanContainContent` is false; graphs are project data (`Content/AniMantis/*.xml`).
- **Immutability.** Definitions are immutable after compile (and shared through the cache), and per-instance state is
  never shared between instances.
- **Contract.** [docs/xml_v1.md](docs/xml_v1.md) and [docs/xml_v2.md](docs/xml_v2.md) are the compiler contract; the
  tests are its proof. v1 documents never see v2 features.
- **Stock nodes outside an AnimBlueprint.** Before wiring a stock `FAnimNode_*`, check it does not read folded anim
  class data (`GET_ANIM_NODE_DATA`, `GetNodeIndex()`, `NodeData`): those assert in a custom graph. Private members
  (Control Rig `Alpha`) are reached through reflection at build time, never per update.
- **Engines.** 5.8 and 5.9 build from one source; version differences go behind `ENGINE_MINOR_VERSION`.
