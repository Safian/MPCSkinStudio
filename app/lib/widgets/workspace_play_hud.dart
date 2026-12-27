// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../core/bridge_types.dart';
import '../document.dart';
import '../state/document_providers.dart';
import '../state/workspace_layout_cubit.dart';
import 'workspace_mpc_badge.dart';

class WorkspacePlayHud extends ConsumerWidget {
  const WorkspacePlayHud({
    super.key,
    required this.canvas,
    required this.phone,
    required this.onBack,
    required this.onToggleLandscapeHud,
  });

  final Widget canvas;
  final bool phone;
  final VoidCallback onBack;
  final void Function([bool? show]) onToggleLandscapeHud;

  @override
  Widget build(BuildContext context, WidgetRef ref) {
    final doc = ref.read(documentProvider);
    final screen = ref.watch(documentScreenProvider);
    final screens = ref.watch(documentScreensProvider);
    final previewMode = ref.watch(documentPreviewModeProvider);
    final landscapeHud = context.select<WorkspaceLayoutCubit, bool>((c) => c.state.landscapeHud);
    final isLandscape = MediaQuery.orientationOf(context) == Orientation.landscape;
    final landscapePlay = previewMode.live && isLandscape;
    final showHud = !landscapePlay || landscapeHud;
    final showRotateHint = previewMode.live && !isLandscape && phone;

    return Stack(
      fit: StackFit.expand,
      children: [
        canvas,
        if (showRotateHint)
          Positioned(
            top: 64,
            left: 16,
            right: 16,
            child: IgnorePointer(
              child: Center(
                child: Container(
                  padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 7),
                  decoration: BoxDecoration(
                    color: Colors.white.withValues(alpha: 0.08),
                    borderRadius: BorderRadius.circular(20),
                    border: Border.all(color: Colors.white.withValues(alpha: 0.12)),
                  ),
                  child: Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      Icon(
                        Icons.screen_rotation_rounded,
                        size: 15,
                        color: Colors.white.withValues(alpha: 0.72),
                      ),
                      const SizedBox(width: 8),
                      Text(
                        'Rotate phone to landscape for full-screen Play',
                        style: TextStyle(
                          color: Colors.white.withValues(alpha: 0.78),
                          fontSize: 12,
                          fontWeight: FontWeight.w500,
                        ),
                      ),
                    ],
                  ),
                ),
              ),
            ),
          ),
        if (showHud) ...[
          Positioned(
            left: 6,
            top: 6,
            child: Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                FilledButton.icon(
                  onPressed: onBack,
                  icon: Icon(previewMode.live ? Icons.stop : Icons.fullscreen_exit, size: 18),
                  label: Text(previewMode.live ? 'Stop' : 'Exit focus'),
                ),
                if (previewMode.live && screen?['name'] is String) ...[
                  const SizedBox(width: 8),
                  _PlayScreenSwitcherPill(
                    doc: doc,
                    current: screen!,
                    screens: screens,
                    mpcOverlayState: previewMode.mpcOverlayState,
                  ),
                ],
              ],
            ),
          ),
          PositionedDirectional(
            top: 12,
            end: 12,
            child: Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                const WorkspaceMpcStatusBadge(badgeOnly: true),
                if (landscapePlay) ...[
                  const SizedBox(width: 6),
                  Material(
                    color: Theme.of(context).colorScheme.surface.withValues(alpha: 0.88),
                    borderRadius: BorderRadius.circular(10),
                    child: InkWell(
                      borderRadius: BorderRadius.circular(10),
                      onTap: () => onToggleLandscapeHud(false),
                      child: const Padding(
                        padding: EdgeInsets.all(6),
                        child: Icon(Icons.close, size: 16),
                      ),
                    ),
                  ),
                ],
              ],
            ),
          ),
        ] else
          PositionedDirectional(
            top: 8,
            end: 8,
            child: Material(
              color: Colors.black.withValues(alpha: 0.35),
              borderRadius: BorderRadius.circular(14),
              child: InkWell(
                borderRadius: BorderRadius.circular(14),
                onTap: () => onToggleLandscapeHud(true),
                child: Padding(
                  padding: const EdgeInsets.all(6),
                  child: Icon(
                    Icons.more_horiz,
                    size: 16,
                    color: Colors.white.withValues(alpha: 0.65),
                  ),
                ),
              ),
            ),
          ),
      ],
    );
  }
}

class _PlayScreenSwitcherPill extends StatelessWidget {
  const _PlayScreenSwitcherPill({
    required this.doc,
    required this.current,
    required this.screens,
    required this.mpcOverlayState,
  });

  final StudioDocument doc;
  final Json current;
  final List<Json> screens;
  final String? mpcOverlayState;

  int get _currentIndex => screens.indexWhere(
    (s) => s['tab'] == current['tab'] && s['screen'] == current['screen'],
  );

  void _step(int delta) {
    if (screens.length <= 1) return;
    final idx = _currentIndex;
    final base = idx < 0 ? 0 : idx;
    final next = screens[(base + delta + screens.length) % screens.length];
    doc.selectScreen(next, fromUser: true);
  }

  Future<void> _openPicker(BuildContext context) async {
    final chosen = await showModalBottomSheet<Json>(
      context: context,
      showDragHandle: true,
      builder: (sheetContext) {
        final grouped = <int, List<Json>>{};
        for (final item in screens) {
          final tab = (item['tab'] as num?)?.toInt() ?? 0;
          grouped.putIfAbsent(tab, () => <Json>[]).add(item);
        }
        final tabs = grouped.keys.toList()..sort();
        return SafeArea(
          child: SizedBox(
            height: 380,
            child: ListView(
              padding: const EdgeInsets.fromLTRB(16, 0, 16, 16),
              children: [
                Text(
                  'Switch Play screen',
                  style: Theme.of(sheetContext).textTheme.titleMedium,
                ),
                const SizedBox(height: 10),
                for (final tab in tabs) ...[
                  Padding(
                    padding: const EdgeInsets.only(top: 8, bottom: 4),
                    child: Text(
                      'Tab ${tab + 1}',
                      style: Theme.of(sheetContext).textTheme.labelSmall?.copyWith(
                        color: Theme.of(sheetContext).colorScheme.onSurfaceVariant,
                      ),
                    ),
                  ),
                  Wrap(
                    spacing: 6,
                    runSpacing: 6,
                    children: [
                      for (final item in grouped[tab]!)
                        ChoiceChip(
                          label: Text(item['name']?.toString() ?? 'Screen'),
                          selected:
                              item['tab'] == current['tab'] &&
                              item['screen'] == current['screen'],
                          onSelected: (_) => Navigator.pop(sheetContext, item),
                        ),
                    ],
                  ),
                ],
              ],
            ),
          ),
        );
      },
    );
    if (chosen != null) {
      await doc.selectScreen(chosen, fromUser: true);
    }
  }

  @override
  Widget build(BuildContext context) {
    final hasMultiple = screens.length > 1;
    final hidden = mpcOverlayState?.startsWith('hidden') == true;
    return Material(
      color: Theme.of(context).colorScheme.surface.withValues(alpha: 0.88),
      borderRadius: BorderRadius.circular(10),
      child: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          if (hasMultiple)
            IconButton(
              tooltip: 'Previous screen',
              visualDensity: VisualDensity.compact,
              constraints: const BoxConstraints(minWidth: 28, minHeight: 28),
              padding: EdgeInsets.zero,
              onPressed: () => _step(-1),
              icon: const Icon(Icons.chevron_left, size: 18),
            ),
          InkWell(
            borderRadius: BorderRadius.circular(10),
            onTap: hasMultiple ? () => _openPicker(context) : null,
            child: Padding(
              padding: EdgeInsets.symmetric(horizontal: hasMultiple ? 6 : 10, vertical: 6),
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  Text(
                    current['name'] as String,
                    style: const TextStyle(fontSize: 12, fontWeight: FontWeight.w700),
                  ),
                  if (hasMultiple) ...[
                    const SizedBox(width: 2),
                    const Icon(Icons.expand_more, size: 15),
                  ],
                  if (hidden) ...[
                    const SizedBox(width: 6),
                    Tooltip(
                      message: 'MPC popup open: Touch paused, mapped MIDI CC still active',
                      child: Container(
                        padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 2),
                        decoration: BoxDecoration(
                          color: Theme.of(context).brightness == Brightness.dark
                              ? const Color(0xff593b00)
                              : const Color(0xffffe2a8),
                          borderRadius: BorderRadius.circular(6),
                        ),
                        child: Text(
                          'MPC popup',
                          style: TextStyle(
                            fontSize: 10,
                            fontWeight: FontWeight.w700,
                            color: Theme.of(context).brightness == Brightness.dark
                                ? const Color(0xffffcf83)
                                : const Color(0xff704000),
                          ),
                        ),
                      ),
                    ),
                  ],
                ],
              ),
            ),
          ),
          if (hasMultiple)
            IconButton(
              tooltip: 'Next screen',
              visualDensity: VisualDensity.compact,
              constraints: const BoxConstraints(minWidth: 28, minHeight: 28),
              padding: EdgeInsets.zero,
              onPressed: () => _step(1),
              icon: const Icon(Icons.chevron_right, size: 18),
            ),
        ],
      ),
    );
  }
}
