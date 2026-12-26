# MPC Skin Studio — Architectural Review & MVVM/BLoC/Provider Redesign (2026-12)

## 1. Executive Summary

A full static audit (138 Dart files, 40,142 LOC in `app/lib/`) and an earlier Sonnet architectural review (now consolidated here) identified the core structural bottlenecks in the Flutter editor:

| Metric | Before | Structural Cause |
|---|---|---|
| Total Dart files / LOC | 138 files / 40,142 LOC | Flat `app/lib/` with `part` libraries (`main.dart` + 4 parts = 5,335 LOC) |
| `setState` calls | 368 (`ai_assistant.dart`: 98, `main.dart`: 24) | Business logic, dialogs, and async state mixed directly into widget `State` |
| BLoC / Cubit usage | 0 | No event-driven workflow state machines |
| Riverpod usage | 3 files (`documentProvider`, `bridgeProvider`) | Whole-document `ChangeNotifier` watched at root, causing rebuild storms |
| Isolate / compute offloads | 3 total | Heavy JSON, ZIP, and thumbnail work sharing the UI isolate |
| Caches | Unbounded global `Map`s (`store_image.dart`, `document._photos`) | High-res skin PNGs and device photos retained indefinitely |
| Loaders & cancellation | 18 ad-hoc spinners, no cancel tokens | Heavy open/export/import/validate/AI flows lacked unified progress & cancellation |

> Note on Local AI (`LocalAIManager`): The local gateway (`:9000`) was reachable and healthy, but rejected inference requests with `HTTP 400: Estimated model exceeds adaptive available-memory budget; free file cache (sudo purge) or allow automatic reclaim in Gateway settings`. All static inventory was run with deterministic Python scripts, architectural review was completed by Sonnet (`--cheap`) + main orchestrator, and implementation was executed directly.

## 2. Implemented Architecture Spine (MVVM + Riverpod + BLoC + Resource Orchestrator)

`app/lib/core/` remains 100% pure Dart (zero Flutter/BLoC/Riverpod imports) so the CLI (`tool/kit.dart` -> `build/mpcskin`) and cross-platform document core stay untouched.

### 2.1 Smart Resource Orchestrator & Bounded Caches (`app/lib/runtime/`)
- **`runtime/resource_orchestrator.dart`**:
  - `TaskLane` concurrency scheduler (`interactive: 2`, `io: 2`, `compute: 2`, `background: 1`) so background thumbnail parsing never starves user edits or network I/O.
  - Cooperative `CancelToken` + `TaskCancelledException` for immediate cancellation of queued or scrolled-away work.
  - `runCompute<Q, R>` isolate offloading (uses `compute` on native, inline fallback on Web).
  - `TaskObserver` hook automatically feeding active tasks and progress into `BusyCubit`.
- **`runtime/lru_cache.dart`**:
  - Generic `LruCache<K, V>` enforcing both `maxEntries` and `maxBytes` with eviction callbacks.
  - Applied to:
    - `platform/store_image.dart`: 64 MB / 256-entry byte-bounded cache + in-flight request deduplication + fixed `ThumbnailImages.updateShouldNotify => false`.
    - `project_thumbnail.dart`: 64-entry parsed first-screen projection cache + `TaskLane.background` / `TaskLane.compute` scheduling with per-tile `CancelToken` cancelled on `dispose()`.
    - `document.dart`: 32 MB / 16-entry bounded cache for device reference photos (`_photos`).

### 2.2 BLoC / Cubit + Granular Riverpod Providers (`app/lib/state/`)
- **`state/busy_cubit.dart`**: Tracks all active orchestrated tasks (`BusyTask`: label, detail, progress, blocking vs non-blocking, cancellable `CancelToken`).
- **`state/ui_effect_cubit.dart`**: Context-safe one-shot `UiEffect` stream (`ShowSnackBarEffect`) consumed by `UiEffectListener` at the app shell boundary, plus `showStudioSnackBar(...)` — eliminating raw `ScaffoldMessenger` / `BuildContext` usage across async gaps.
- **`state/appearance_cubit.dart`**: Owns light/dark theme state and serialized persistence (replaces `_StudioAppState` manual `setState` + `pendingSave`).
- **`state/workspace_layout_cubit.dart`**: Owns all workspace chrome & panel layout state (`sidebarVisible`, `inspectorVisible`, `problemsVisible`, `focused`, `pane`, `placing`, `agentDock`, `agentOpened`, `voiceLaunch`, `landscapeHud`).
- **`state/mpc_session_cubit.dart`**: Reactive BLoC facade over `mpc/lan_sessions.dart` (`lanStatus`), replacing raw `ValueListenableBuilder` usage in `Workspace`.
- **`state/lan_session_cubit.dart`**: Owns MPC LAN dialog state, single `lanConnections` listener, target discovery, and one-shot `UiEffectCubit` notifications.
- **`state/project_library_cubit.dart`**: Full MVVM/BLoC owner for `ProjectsScreen` (project loading, sorting, guarded creation/import/open, shared archive import routed through `ResourceOrchestrator` + `BusyCubit` + `UiEffectCubit`, and thumbnail LRU cache invalidation).
- **`state/ai_assistant_cubit.dart`**: Workflow & cancellation state machine for `AiAssistant` and all `features/ai/` helpers, routed through `ResourceOrchestrator` + `BusyCubit` / `StudioLoaderOverlay`.
- **`state/document_providers.dart`**: Root Riverpod providers (`orchestratorProvider`, `busyCubitProvider`, `uiEffectCubitProvider`, `workspaceLayoutCubitProvider`, `mpcSessionCubitProvider`) plus granular `.select(...)` document providers (`documentBusyProvider`, `documentSourceProvider`, `documentActiveProjectProvider`, `documentScreenProvider`, `documentProjectionProvider`, `documentStatusProvider`, `documentPreviewModeProvider`) consumed by `Workspace` and extracted `widgets/workspace_*.dart` views.

### 2.3 Unified Loader Overlay & Workspace Widgets (`app/lib/widgets/`)
- **`widgets/studio_loader_overlay.dart`**: Mounted once at the `MaterialApp.builder` boundary (`UiEffectListener` -> `StudioLoaderOverlay` -> `RepaintBoundary`):
  - **Non-blocking tasks** (layout review, validation, background refreshes): slim top `LinearProgressIndicator` + floating status pill with optional cancel icon.
  - **Heavy blocking tasks** (opening skins/projects, exporting ZIPs/folders/packages, importing archives): centered modal progress card with determinate percentage support and Cancel button when cancellable.
- **`widgets/workspace_dialogs.dart`**, **`widgets/workspace_mpc_badge.dart`**, **`widgets/workspace_play_hud.dart`**, **`widgets/workspace_status_banner.dart`**: Extracted, selector-driven workspace views (`WorkspaceMpcStatusBadge`, `WorkspacePlayHud`, `WorkspaceStatusBanner`, `WorkspaceBusyBar`, `StudioMark`, `OutputNameDialog`, `Diagnostics`) eliminating `main.dart` bloat and duplicate progress indicators.
- Wired directly into `StudioDocument._run(...)` for `open`, `exportProjectZip`, `projectZipBytes`, `exportPackage`, `exportProjectFolder`, `auditLayout`, `validate`, and `exportDocument`, as well as `ProjectLibraryCubit` and `AiAssistantCubit`.

### 2.4 Live Play, View Sync & Diagnostics (2026-12-22)
- **120 fps Play-mode repaints**: `StudioDocument.previewTick` (`ValueNotifier<int>`) + `ValueListenableBuilder` in `SkinCanvas` isolate Play-mode knob/slider drags from full `Workspace` rebuilds; `StoreImage` caches `MemoryImage` providers directly in its LRU cache.
- **`LiveSkinControl` (`app/lib/mpc/live_skin_control.dart`)**: persistent SSH `/bin/sh` touch pipe (`MpcLanDevice._sendFastTouch` with serialized command chain and monotonic ACK tokens) driving `/tmp/mtouch` (Key 61) or `/tmp/xtouch` (XL) with 65 ms sampling, 8 px mid-drag / 6 px final-flush anti-double-tap thresholds, 45 ms drag duration, and guaranteed final flush on release.
- **`MpcViewFollower` (`app/lib/mpc/readings.dart`)**: watches `/tmp/synthyboy-overlay-status.txt` (or `synthyboyeq`) every 250 ms (emitting only on state/view changes) to mirror MPC tab switches into Play mode and surface `MPC popup` warnings when `state: hidden...`.
- **`PluginFeed` echo suppression**: `PreviewState.hasLocalHold` (650 ms post-release settle window) pauses `PluginFeed` polling and drops stale echo readings during/after gestures.
- **Standalone catalogue & curve inference**: `ParameterCatalogue.fromSkin()` supports empty choice entries (e.g. `Parameter 641`) with index preservation; `inferDummyGateDefaults()` activates `min > 0` gated panels and `inferSkinGraph()` infers Play/Env/Osc/LFO/Filter GPU curves on downloaded skins.
- **`StudioLog` (`app/lib/core/studio_log.dart`)**: pure-Dart 500-entry ring buffer for import, projection, Play, and SSH/Live timings, viewable/copyable via `DiagnosticLogDialog` and attached to Issue Reports.
- **Removed legacy paths**: removed dead `StudioPreview.json` sidecar handling (`62a3d1a`) and legacy DRM `MPC screen stream` UI/entry points (`71c5f49`).

## 3. Feature Inventory Parity
All existing features are preserved intact:
- Project library (create, import ZIP / TUI / folder / GitHub / MPC LAN / MPC backups, compose from screen, duplicate, rename, delete, export, share, thumbnails)
- Native & generic skin editor (`SkinCanvas`, `Inspector`, `NavigatorPanel`, `MobilePanels`, `QLinkStrip`/`QLinkEditor`, `PlacePanel`, `CataloguePanel`, `PaletteEditor`, `ParameterEditor`, `AssetManager`, `ArtworkRepair`, `GenericDashboard`, `ComponentLibrary`, `MetalDialPanel`, `WaveStripPanel`, `PlayDisplay`, `ForeignGpu`)
- Preview modes (Edit, Live Play, Mock/Dummy values, Randomize, Device Photo overlay)
- MPC LAN SSH/SFTP sessions, backup/restore, 120 fps Live Play control (`LiveSkinControl` + `MpcViewFollower`), and XL Filter Cutoff touch verification
- AI Assistant (local LM Studio/WebUI/ComfyUI, Cloud providers, Apple Intelligence, Siri voice labels, dictation, design team, budget)
- Desktop native renderer & CLI (`tool/kit.dart` -> `build/mpcskin`)

## 4. Hygiene & Verification Status (2026-12-26)
- `dart analyze lib tool test` passes with **0 issues** (down from 156 warnings/infos).
- All Cubits (`BusyCubit`, `UiEffectCubit`, `AppearanceCubit`, `WorkspaceLayoutCubit`, `MpcSessionCubit`, `LanSessionCubit`, `ProjectLibraryCubit`, `AiAssistantCubit`) and all granular `document_providers.dart` selectors are actively wired; zero unreferenced files or dead providers remain in `app/lib/`.
- Modular layout key validation (`validateModularLayoutKeys`) and MPC touch coordinate mapping (`mpcNodeTouchPoint`) are deduplicated, and `invalidateProjectThumbnail` is wired across document/project mutations.
- The 4 largest monoliths were modularized into focused files:
  - `canvas.dart` (507 LOC) + `canvas/{host_widget_painter,canvas_face,canvas_gestures,canvas_controls}.dart`
  - `inspector_panel.dart` (753 LOC) + `inspector/{inspector_dialogs,inspector_appearance}.dart`
  - `document.dart` (537 LOC) + `document_{projects,edits,history,placement,preview}.dart`
  - `main.dart` (729 LOC) + `widgets/{workspace_dialogs,workspace_mpc_badge,workspace_play_hud,workspace_status_banner,workspace_file_actions,workspace_menu,workspace_desktop_bar,workspace_agent_dock}.dart`
