// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../core/midi_cc_map.dart';
import '../diagnostic_log_dialog.dart';
import '../document.dart';
import '../project_export_dialog.dart';
import '../state/document_providers.dart';
import '../state/mpc_session_cubit.dart';
import '../studio_theme.dart';
import 'midi_cc_dialog.dart';

class WorkspaceMpcStatusBadge extends ConsumerWidget {
  const WorkspaceMpcStatusBadge({
    super.key,
    this.badgeOnly = false,
    this.compact = false,
    this.phone = false,
  });

  final bool badgeOnly;
  final bool compact;
  final bool phone;

  @override
  Widget build(BuildContext context, WidgetRef ref) {
    final doc = ref.read(documentProvider);
    final busy = ref.watch(documentBusyProvider);
    final source = ref.watch(documentSourceProvider);
    final modeState = ref.watch(documentPreviewModeProvider);

    return BlocBuilder<MpcSessionCubit, MpcSessionState>(
      builder: (context, session) {
        final colors = Theme.of(context).colorScheme;
        final liveReadings = session.linked && !modeState.mock && doc.preview.live.isNotEmpty;
        final liveCtrl =
            modeState.live && modeState.liveControl && session.linked && !modeState.mock;
        final overlayHidden = modeState.mpcOverlayState?.startsWith('hidden') == true;
        final mode = !modeState.liveControl && modeState.live
            ? 'LOCAL'
            : liveCtrl && modeState.liveTransport == LiveControlTransport.midi
            ? 'LIVE MIDI'
            : liveCtrl &&
                  overlayHidden &&
                  modeState.midiCcCount > 0 &&
                  modeState.liveTransport == LiveControlTransport.auto
            ? 'MIDI ONLY'
            : liveReadings
            ? 'LIVE'
            : liveCtrl
            ? (modeState.liveTransport == LiveControlTransport.touch ? 'LIVE TOUCH' : 'LIVE CTRL')
            : modeState.live
            ? 'LOCAL'
            : 'DUMMY';
        final device = session.model ?? session.endpoint;
        final status = device == null ? 'Connect to MPC · $mode' : 'Connected to $device · $mode';
        final tokens = context.studio;
        final tint = (liveReadings || liveCtrl) ? tokens.success : tokens.warning;
        // What the values on screen are, in words.
        final label = switch (mode) {
          'DUMMY' => 'Sample values',
          'LOCAL' => 'Local preview',
          'LIVE' => 'Live values',
          'LIVE MIDI' => 'Live over MIDI',
          'LIVE TOUCH' => 'Live by touch',
          'LIVE CTRL' => 'Live control',
          _ => 'MIDI only',
        };
        final badge = Text(
          label,
          maxLines: 1,
          style: TextStyle(color: tint, fontSize: 11, fontWeight: FontWeight.w600),
        );
        if (badgeOnly || !session.available) {
          if (modeState.live) {
            return Material(
              color: colors.surface.withValues(alpha: 0.88),
              borderRadius: BorderRadius.circular(10),
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  if (session.linked)
                    InkWell(
                      borderRadius: BorderRadius.circular(10),
                      onTap: () => doc.setLiveControlEnabled(!modeState.liveControl),
                      child: Padding(
                        padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
                        child: Row(
                          mainAxisSize: MainAxisSize.min,
                          children: [
                            Icon(
                              modeState.liveControl ? Icons.sensors : Icons.sensors_off,
                              size: 14,
                              color: tint,
                            ),
                            const SizedBox(width: 4),
                            badge,
                          ],
                        ),
                      ),
                    )
                  else
                    Padding(
                      padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
                      child: badge,
                    ),
                  IconButton(
                    tooltip: 'Live Play & MIDI CC options',
                    visualDensity: VisualDensity.compact,
                    constraints: const BoxConstraints(minWidth: 32, minHeight: 32),
                    padding: const EdgeInsets.all(4),
                    onPressed: () => showLivePlayOptionsDialog(context, doc),
                    icon: const Icon(Icons.tune, size: 16),
                  ),
                  IconButton(
                    tooltip: 'Diagnostic log',
                    visualDensity: VisualDensity.compact,
                    constraints: const BoxConstraints(minWidth: 32, minHeight: 32),
                    padding: const EdgeInsets.all(4),
                    onPressed: () => showDiagnosticLog(context),
                    icon: const Icon(Icons.receipt_long_outlined, size: 16),
                  ),
                ],
              ),
            );
          }
          return Material(
            color: colors.surface,
            borderRadius: BorderRadius.circular(8),
            child: Padding(
              padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
              child: badge,
            ),
          );
        }
        final name = session.model ?? 'MPC';
        return Tooltip(
          message: status,
          child: OutlinedButton(
            onPressed: busy || source == null ? null : () => showMpcSession(context, doc),
            style: OutlinedButton.styleFrom(
              foregroundColor: !session.linked ? colors.onSurfaceVariant : colors.onSurface,
              padding: const EdgeInsets.symmetric(horizontal: 8),
              minimumSize: const Size(44, 36),
              maximumSize: const Size(160, 36),
              tapTargetSize: MaterialTapTargetSize.shrinkWrap,
              visualDensity: VisualDensity.standard,
            ),
            child: ConstrainedBox(
              constraints: BoxConstraints(
                maxWidth: compact
                    ? 56
                    : phone
                    ? 72
                    : 130,
              ),
              child: FittedBox(
                fit: BoxFit.scaleDown,
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    Row(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        Icon(!session.linked ? Icons.link_off : Icons.link, size: 14),
                        const SizedBox(width: 3),
                        Text(
                          compact ? name.replaceFirst('MPC ', '') : name,
                          style: const TextStyle(fontSize: 11.5, height: 1.25),
                          maxLines: 1,
                        ),
                      ],
                    ),
                    badge,
                  ],
                ),
              ),
            ),
          ),
        );
      },
    );
  }
}
