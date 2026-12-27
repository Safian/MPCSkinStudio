// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_riverpod/flutter_riverpod.dart';

import '../core/midi_cc_map.dart';
import '../document.dart';
import '../runtime/resource_orchestrator.dart';
import '../tool_bridge.dart';
import 'busy_cubit.dart';
import 'mpc_session_cubit.dart';
import 'ui_effect_cubit.dart';
import 'workspace_layout_cubit.dart';

/// Root resource orchestrator provider (injectable / overridable).
final orchestratorProvider = Provider<ResourceOrchestrator>((ref) => studioOrchestrator);

/// Root BusyCubit provider wired as the orchestrator's [TaskObserver].
final busyCubitProvider = Provider<BusyCubit>((ref) {
  final cubit = BusyCubit();
  final orchestrator = ref.watch(orchestratorProvider);
  orchestrator.observer = cubit;
  ref.onDispose(() {
    if (identical(orchestrator.observer, cubit)) {
      orchestrator.observer = null;
    }
    cubit.close();
  });
  return cubit;
});

/// Root one-shot UI effect coordinator provider.
final uiEffectCubitProvider = Provider<UiEffectCubit>((ref) {
  final cubit = UiEffectCubit();
  ref.onDispose(cubit.close);
  return cubit;
});

/// Workspace chrome layout state provider.
final workspaceLayoutCubitProvider = Provider<WorkspaceLayoutCubit>((ref) {
  final cubit = WorkspaceLayoutCubit();
  ref.onDispose(cubit.close);
  return cubit;
});

/// MPC LAN reactive session cubit provider.
final mpcSessionCubitProvider = Provider<MpcSessionCubit>((ref) {
  final cubit = MpcSessionCubit();
  ref.onDispose(cubit.close);
  return cubit;
});

// ---------------------------------------------------------------------------
// Granular Riverpod selectors over StudioDocument to prevent whole-tree
// rebuild storms when only one slice of document state changes.
// ---------------------------------------------------------------------------

final documentBusyProvider = Provider<bool>(
  (ref) => ref.watch(documentProvider.select((d) => d.busy)),
);

final documentSourceProvider = Provider<String?>(
  (ref) => ref.watch(documentProvider.select((d) => d.source)),
);

final documentActiveProjectProvider = Provider<Json?>(
  (ref) => ref.watch(documentProvider.select((d) => d.activeProject)),
);

final documentScreenProvider = Provider<Json?>(
  (ref) => ref.watch(documentProvider.select((d) => d.screen)),
);

final documentProjectionProvider = Provider<Json?>(
  (ref) => ref.watch(documentProvider.select((d) => d.projection)),
);

final documentStatusProvider =
    Provider<({bool needsSave, String? error, String? notice, bool canUndo, bool canRedo})>(
      (ref) => ref.watch(
        documentProvider.select(
          (d) => (
            needsSave: d.needsSave,
            error: d.error,
            notice: d.notice,
            canUndo: d.canUndo,
            canRedo: d.canRedo,
          ),
        ),
      ),
    );

final documentScreensProvider = Provider<List<Json>>(
  (ref) => ref.watch(documentProvider.select((d) => d.screens)),
);

final documentPreviewModeProvider =
    Provider<
      ({
        bool live,
        bool liveControl,
        LiveControlTransport liveTransport,
        bool syncTabsToMpc,
        int midiCcCount,
        bool mock,
        bool showPhoto,
        double photoOpacity,
        String? mpcOverlayState,
      })
    >(
      (ref) => ref.watch(
        documentProvider.select(
          (d) => (
            live: d.livePreview,
            liveControl: d.liveControlEnabled,
            liveTransport: d.liveTransport,
            syncTabsToMpc: d.syncTabsToMpc,
            midiCcCount: d.midiCcMap.length,
            mock: d.preview.mockMode,
            showPhoto: d.showPhoto,
            photoOpacity: d.photoOpacity,
            mpcOverlayState: d.mpcOverlayState,
          ),
        ),
      ),
    );
