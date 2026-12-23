# SynthyBoy – architecture

## 1. Requirements that shape everything

A C++17 engine serves the standalone MPC VST2 plugin and offline tools through the same interface. The core is independent of the host and UI. Real-time calls observe the [audio-thread rules](#37-real-time-rules-and-tests). A single [parameter table](#41-paraminfo) defines the UI-independent state. Optional [installed content](#5-content-packs) cannot be required for the engine to start.

## 2. Factory content

See the [factory catalogue and license](https://github.com/Safian/SynthyBoy/blob/main/docs/usermanual/factory-content.md). The pack manifest and each preset record their license and author.

## 3. Multiwave sound engine

### 3.1 Layering and the `Engine` interface

```
core/                  synthyboy_core   static lib, C++17; OS calls and process-wide state only in the files listed below
  include/synthyboy/   Engine interface, ParamInfo, StateIO, Quality, events, ContentStore (public API)
  src/                 params (the key table, see docs/params.json), state (JSON, versioned, v6), content section, content store, engine glue
  engine/          our engine (the only engine)
  tuning/              .scl / .kbm / .tun parsers, 128-key table, the MTS-ESP seam (ITuningSource; the library is not linked)
  formula/             wavetable formula compiler (bytecode) and frame renderer (grammar: formula/GRAMMAR.md)
  shapes/              custom LFO shapes and the velocity / note curves (point lists, baked tables)
  wavetable-edit/      wavetable data model, FFT, resampling, WAV export (UI-free)
  sample-osc/          sample oscillator DSP and the WAV reader (loop modes, slices, scan, unison)
  filters-extra/       additional filter models (27 filter models in total, real DSP)
  fx-extra-a/, fx-extra-b/   Hyper / Dimension, Utility, splitters; Bode (frequency shifter), Convolve (partitioned FFT)
  tests/               unit/RT/thread/fuzz tests (own tiny runner, no framework dependency)
shell-mpc/             the MPC VST2 shell: plugin (synthyboy_mpc.cpp and its parts synthyboy_mpc_*.inc), display layer (overlay), GPU helper (see MPC.md)
bench/, tools/         synthyboy_bench; tools/paramdump (docs/params.json)
cmake/toolchains/      armv7-linux-gnueabihf, aarch64-linux-gnu
```

The plugin is one translation unit: `shell-mpc/synthyboy_mpc.cpp` holds the includes and the shell of `PluginInstance`, and includes the textual parts `shell-mpc/synthyboy_mpc_*.inc` in order, so the exported symbols are those of one file. The class body is split by role into `instance_state` (core, programs, mixer, output stage, host gate), `content` (content to the overlay, the content job, content undo), `native_state`, `native_values` (what the host reads of the native handles), `native_report` (the display thread's report loop) and `lifecycle` (overlay start and stop, construction, program load jobs). After the class come `program_state` (state chunk, applying a state), `param_info`, `param_text` and `param_properties` (what the host reads of a parameter), `dev_dump` (the developer parameter dump), `dispatch` (the VST2 dispatcher), `param_write` (`writeRealParam` and `setInternalParameter`), `choice_list` (native choice lists) and `entry` (parameter read, audio block, `VSTPluginMain`). A host write of a native UI handle goes through one table: `nativeui::kWriteRanges` in `shell-mpc/native_ui_params.h` tiles the handle bank into ranges, each names a `nativeui::Writer`, and `kNativeWriters` in `synthyboy_mpc_param_write.inc` holds the handler of every writer (`shell-mpc/tests/native_param_dispatch_host.cpp` checks that every offset belongs to exactly one range).

`Engine` is the seam between the shell and the DSP, together with the public headers of `core/include` (`synthyboy/content_decode.h` decodes a state's content and sets up the wavetable cache directory). The shell includes no header from `core/engine`.

#### Process-wide state and OS seams

One host process runs several plugin instances, and nothing in the host owns them together. What the instances must share (tables, caches, helper threads) is therefore process-wide state inside the core, and the few things C++17 does not provide (a wake-up the audio thread may call, file descriptors, a thread priority) are OS calls. Both exist only in the files below; `scripts/check-core-seams.py` (ctest `synthyboy_py_core_seams`) fails when a file outside this list gains an OS header, a thread or process-wide mutable state, and when a listed file no longer has one.

| File | What | Why |
|---|---|---|
| `core/engine/osc/wavetable_bank.cpp` | the bank of the built-in tables, its builder thread, the thread's priority (Linux) | every instance reads the same immutable tables; a table is built once per process |
| `core/engine/osc/wavetable_registry.cpp` | the registry of user and pack tables, its cache writer thread | identical tables are one object in memory for all instances |
| `core/engine/osc/cache_file.cpp` | file descriptors, atomic rename, modification time | the registry's disk cache; the only file access by descriptor |
| `core/engine/dsp/helper_thread.h` | futex (Linux), dispatch semaphore (Apple) | `WakeSignal`: a wake-up that never blocks, for the audio thread |
| `core/engine/fx/fx_module.h`, `core/engine/fx/fx_modules.cpp` | the effect worker thread and its single instance | one helper thread for the heavy effects of all instances |
| `core/engine/synth_engine.h`, `core/engine/synth_engine.cpp` | the effect worker thread of an engine | a thread, owned by the engine object (no process-wide state) |
| `core/engine/osc/lib_osc.cpp`, `core/spectral/src/kernels.cpp`, `core/spectral/src/spectral.cpp` | "built" flags of constant tables, id counters | tables computed once on first use and only read afterwards |
| `core/spectral/include/synthyboy/spectral/start_cache.h` | the start-frame cache | shared, lock free ([spectral start](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/spectral-start.md)) |
| `core/src/user_content.cpp` | the counter that names imports | unique names across instances |
| `core/include/synthyboy/helper_thread_hook.h` | the thread start hook | the shell sets its thread policy once for every helper thread |
| `core/include/synthyboy/aa_switch.h`, `core/include/synthyboy/measure_switch.h` | measurement switches | A/B switches of a measuring build |
| `core/engine/dsp/section_timing.cpp` | per-thread timing totals | measurement |

### 3.2 Oscillators

Four oscillator slots select Wavetable, Sample, Granular, Spectral, Multisample or Sub, alongside a noise source. Wavetable playback selects band-limited mip levels per note and can interpolate frames. Multiple unison voices use selectable blend and spread laws and deterministic phase randomization. The two warp stages and spectral morph are described in [oscillator controls](https://github.com/Safian/SynthyBoy/blob/main/docs/usermanual/en/oscillators.md) and [antialiasing](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/antialiasing.md).

### 3.3 Wavetable editor

`core/wavetable-edit` owns the UI-independent table model, FFT, resampling, formula input and WAV export. See [runtime import](CONTENT-PACKS.md#wavetable-files) for file formats and limits. Built-in tables are available without installed content.

### 3.4 Filters

Two voice filters can run in series, parallel or split routing. Models include classic analog, ladder, SVF, diode, comb, phaser and formant. See the [user controls](https://github.com/Safian/SynthyBoy/blob/main/docs/usermanual/en/filters.md), [DSP filter facts](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/filters.md) and [additional filter catalogue](../core/filters-extra/CATALOGUE.md).

### 3.5 Modulation and effects

- **Modulation:** route a source to a parameter through the [matrix](https://github.com/Safian/SynthyBoy/blob/main/docs/usermanual/en/mod-matrix.md). Source choices and modulatable destinations derive from the [core parameter metadata](params.json). A route that would close a dependency cycle stays unwired.
- **Effects:** the [racks and splitters](https://github.com/Safian/SynthyBoy/blob/main/docs/usermanual/en/fx.md) share an instance pool. The [FX budget](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/fx-budget.md) controls admission on tier low.
- **Voices:** note IDs track legato, portamento, same-note handling and voice stealing. The requested polyphony is subject to the tier and device caps.

The optional [external modulation client](https://github.com/Safian/SynthyBoy/blob/main/docs/usermanual/en/modulation.md#external-mpc-destinations) is a standalone shell integration, never an engine dependency. It uses the existing readout and a saved slot destination with explicit per-project runtime arming; a missing external service leaves the core and normal plugin behavior unchanged. The in-process SynthyBoy endpoint bus uses the same picker and a directed instance graph; the project chunk stores its instance identity. See the modulation contract for ownership, cycle checks and re-arming. The optional [Clip Bridge](https://github.com/Safian/SynthyBoy/blob/main/docs/usermanual/en/lfos.md) is also shell-only: a selected clip snapshot becomes a normal drawn LFO shape through the existing editor and content commit, and stored preset notes can be explicitly appended to the native clip. Neither add-in is a core or package dependency.

### 3.6 Quality tiers (platform scaling)

The per-instance `Quality` goes to `IEngine::prepare` or `setQuality`. See [engine tier defaults](QUALITY.md), [MPC device profiles](https://github.com/Safian/SynthyBoy/blob/main/docs/MPC.md#quality-profile-per-device), and [what the device caps do](https://github.com/Safian/SynthyBoy/blob/main/docs/usermanual/quality-and-devices.md).

### 3.7 Real-time rules and tests

- No `new/delete/malloc`, no `std::mutex`, no file or syslog calls in `Engine::process`. Unit test links a `malloc` hook and fails on any allocation during `process`, for each tier and for state/preset changes during playback.
- See [test gates](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/testing.md#which-check-runs-when) for CI, host and sanitizer coverage.
- Determinism test: same preset + same notes → bit-identical output on repeated runs, and within a tolerance across SIMD/scalar paths.
- Denormals: handled in the shell (`ScopedNoDenormals` / MXCSR / FPSCR flags) and by the core's own flush where recursion exists.

### 3.8 The engine

One engine sits behind `IEngine` (`createEngine ()`). The parameter table holds every key; `IEngine::supportsParam` says which keys the engine acts on (`core/engine/engine_support.cpp`), the others are stored, saved and read back but have no effect. **A key is claimed only together with a test that renders it off and on and asserts a measurable difference.** The `synthyboy_param_audit_scan` ctest (`tools/param-audit`, label `audit`) enforces it for the whole table: it renders every supported key at several values and fails when a key that has no stated exemption leaves the audio bit identical.

- **Caps of a tier** (`Quality`): voices, unison, oversampling, interpolation, `fxMask` (bits 0 .. 15, one per effect module; see `docs/QUALITY.md` for tier caps and the tier-low FX budget), and `realtime` (default false = offline, deterministic: the audio block that posts a Convolve rebuild waits for the builder thread and takes the result over in that very block; true = live, the audio thread never waits). The shells set it from the host (live playback true, an offline bounce false). See [quality tier defaults](QUALITY.md).
- **Content store** (`content_store.h`): `IContentStore::readFile (ContentFileRef, bytes)` checks the SHA-256 of a reference that carries one (a reference with an empty `sha256` is read unchecked: user content hashes the file itself); `MemoryContentStore` (tests, static builds) and `DirectoryContentStore` (`<root>/<pack>/<file>`). `IEngine::setContent (StateContent)` / `setContentStore ()` run on the message thread: the files are decoded there into a snapshot that the audio thread takes over through an atomic pointer without a lock; retired snapshots are freed by the message thread only (tested under the counting `operator new` and ThreadSanitizer).
- **Macro names** (`content.macro_names`): an array of sixteen strings in the `content` section, the last member of it, written only when a macro has a name, cleaned on load and save, at most 16 Unicode code points per name.

## 4. Parameters, state, presets (UI-independent)

### 4.1 `ParamInfo`

One constexpr table in the core:

```
struct ParamInfo {
  uint32_t id;          // == hashKey (key); stable, appended only
  const char* key;      // lowercase dotted key, e.g. "osc1.unison.detune"; used in files, never renamed
  const char* name;     // display name, unique in the table ("Osc 1 Unison Detune")
  const char* group;    // hierarchy "Osc 1 / Unison" (-> the parameter group of the shell)
  float min, max, def, skew, interval;
  Scale scale;          // linear | exp_skew | stepped(choice)
  Unit unit;            // none | dB | Hz | ms | percent | semitone | cents | beats | degrees | voices
  uint32_t flags;       // automatable | modulatable | per_note | hidden | stepped | engine_specific
  const char* const* choices; uint16_t numChoices;  // names of a stepped parameter ...
  ChoiceSet choiceSet;  // ... or: none | list | modSource | modDestination (names generated from core's tables)
  uint8_t decimals;     // digits of the display text
  uint16_t order;       // display order (table position)
};
```

The table is our own design (`core/src/param_table.cpp`; constexpr, generated per group with macros; `docs/params.json` lists it). From it the build
generates: the parameter list of the shell and the reference (`docs/params.json`, written by `synthyboy_paramdump`; CI checks that it is
current). Display-name/value text functions live in the core, so a hardware knob
and the plugin GUI show the same string.

### 4.2 State and preset format

- **Versioned.** `{"format":"synthyboy-state","version":N, ...}` (current state version 6: **sparse**, only the parameters of `docs/params.json` that differ from their table default are written, by key, deterministic text, limit 2 MiB including main and auxiliary slot curves; the defaults in the table are frozen at the release, and the loader sets every parameter without a key to its default; plus the additive bounded `content` section for what is not a parameter: references to wavetables / samples / impulses, custom LFO shapes, curves, macro names, external modulation targets, a tuning file); only the current version is read (an older document is `invalid`); unknown *future* versions load what they can and warn (never crash).
- An out-of-bounds `content` section is dropped as a whole (`LoadResult::content = rejected`), and parameters still apply. `loadState()` skips this section without allocating. `loadStateWithContent()` allocates for it.
- Preset and state JSON names accept literal UTF-8 and Unicode escapes. A UTF-16 surrogate pair decodes to one UTF-8 character, and an isolated surrogate becomes U+FFFD.
- Parameters stored by **key** (string), not index.
- Mod matrix stored as a list of `{source, destination key, amount, bipolar, stereo, power, bypass}`.
- Wavetables referenced by **content id + SHA-256** (from a ContentPack) or **embedded** (custom, user-made; compressed). A reference to a missing wavetable falls back to the built-in Saw and sets a `missing_content` flag the host can show ("Restore"); sound is produced either way.
- Two containers, one schema: `.sbpreset` (single preset, JSON + optional embedded wavetables, `license`/`author`/`tags`/`category`) and the plugin state blob (same JSON, binary-wrapped when large).

## 5. Content packs

A **ContentPack** is a directory/zip with `contentpack.json` + data files, described by its own `contentpack.json`:

```
{ "id": "com.safian.synthyboy.factory-wavetables", "version": "0.1.0",
  "schemaVersion": 1, "license": "CC0-1.0", "attribution": "...",
  "size": 12345678, "sha256": "…", "files": [{ "path": "...", "sha256": "...", "category": "optional", "title": "optional" }],
  "kind": "wavetables" | "presets" | "samples", "requires_plugin": ">=0.2.0" }
```

A wavetable pack (`kind` `wavetables`) is listed by the plugin's wavetable browser: the optional `category` and `title` of a `files` entry name the category the table is listed under and the name it is shown with (default: the first folder of `path`, else the pack's `name`; the file name without its extension; at most 63 bytes each). A manifest without them reads as before. The player's own tables need no pack: `.wav` files in `SynthyBoy/Wavetables/<Category>/` on the SD card, a USB drive or the plugin's `Content` folder are listed too.

Rules: the plugin never downloads anything; it **looks up** installed packs (location: the plugin folder `Content/`) and **tolerates absence** (built-in minimal wavetables, built-in "Init" preset, `missing_content` flag). Delete / restore is a file operation owned by the host. Packs are versioned independently from the plugin; the loader rejects unsupported `schemaVersion` values and stores `requires_plugin` as metadata. The plugin checks the hashes of loaded files. See [package layout](https://github.com/Safian/SynthyBoy/blob/main/docs/MPC.md#package-layout) for shipped content.

### 5.1 Content store and user content

Content that is not a parameter is addressed by **pack id + file + SHA-256** (`ContentFileRef`), never embedded in the state (Q8): wavetables (WAV), samples, impulse responses for Convolve, filter curves, a tuning file; short things (custom LFO shapes as point lists, curves, a scale up to 64 KiB) live inline in the `content` section of the state. A preset shared with a user is packaged together with the tables it references (a ContentPack). The factory pack `content/presets` (the factory presets, 184 `.sbpreset` files, `contentpack.json` with SHA-256 per file) is verified by `scripts/verify-content-pack.py`. Tuning: the `.scl` / `.kbm` text is stored inline; MTS-ESP is a seam only (`ITuningSource`, `master.tuning.mts_esp`): no MTS-ESP code is linked (THIRD_PARTY.md).

The MPC shell imports a MULTI instrument into the user content store with every sample named by its parsed regions. The store addresses the folder by the SFZ and sample contents, publishes it after all files have been copied, and stores the SFZ reference in the project. Preparation validates the complete state before publishing it to the engine. Re-importing the same source verifies stored files by SHA-256 and replaces missing or damaged files with verified copies. Valid files remain available throughout repair.

