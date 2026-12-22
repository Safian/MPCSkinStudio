# MPC Skin Studio repository layout

Skin Studio is a standalone Flutter product. Its repository root should make
the app, documentation, build tools and imported SynthyBoy reference easy to find.

```text
app/                    Flutter project, platform adapters, assets and Dart tests
native/preview/         C++ preview executable and its build settings
docs/                   User guide, format specification and developer documentation
tools/release/          Build, package and verify the desktop distributions
tools/reference/        Prepare and compare the pinned reference and its artwork
tools/reference/tests/  Reference fixtures and compatibility checks
docs/studio/            Editor contracts and user manual
```

Keep the root README, AGENTS, license, third-party notices and release guide at
the top level. Use the same roles across Akai projects. A plugin owns its
`plugin/` and `skin/` directories, while Studio owns `app/`. Each product keeps
its documentation in `docs/` and maintainer commands in `tools/`.

The pinned SynthyBoy reference still uses its original root paths. See
[the reference inventory](../AGENTS.md) and [source revision](../REFERENCE_SOURCE).
Move those files into `reference/synthyboy/` with the next dedicated reference
import, updating CMake, packaging and runtime resource discovery together.

Use a clean checkout to verify the reorganized repository. Build the three
desktop packages, launch each on its target platform, and check plain ZIP
round-trips plus the native preview. Keep signing and notarization acceptance in
the [release guide](../RELEASING.md).
