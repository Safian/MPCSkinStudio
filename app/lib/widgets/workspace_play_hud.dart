// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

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
    final screen = ref.watch(documentScreenProvider);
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
                  Material(
                    color: Theme.of(context).colorScheme.surface.withValues(alpha: 0.88),
                    borderRadius: BorderRadius.circular(10),
                    child: Padding(
                      padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
                      child: Row(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          Text(
                            screen!['name'] as String,
                            style: const TextStyle(fontSize: 12, fontWeight: FontWeight.w700),
                          ),
                          if (previewMode.mpcOverlayState?.startsWith('hidden') == true) ...[
                            const SizedBox(width: 6),
                            Container(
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
                          ],
                        ],
                      ),
                    ),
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
