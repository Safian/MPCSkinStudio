// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:material_ui/material_ui.dart';

import '../core/skin_connection.dart';
import '../studio_theme.dart';
import 'studio_chrome.dart';

class SkinDiffList extends StatelessWidget {
  const SkinDiffList({
    super.key,
    required this.diff,
    this.maxHeight = 240,
    this.showUnchanged = false,
  });

  final SkinDiff diff;
  final double maxHeight;
  final bool showUnchanged;

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final entries = <({String symbol, Color color, String path})>[
      for (final path in diff.added)
        (symbol: '+', color: Colors.green.shade600, path: path),
      for (final path in diff.modified)
        (symbol: '~', color: Colors.amber.shade700, path: path),
      for (final path in diff.removed)
        (symbol: '-', color: scheme.error, path: path),
      if (showUnchanged)
        for (final path in diff.unchanged)
          (symbol: '=', color: scheme.onSurfaceVariant, path: path),
    ];

    return Column(
      mainAxisSize: MainAxisSize.min,
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Wrap(
          spacing: 8,
          runSpacing: 6,
          children: [
            _CountBadge(
              label: '+${diff.added.length} added',
              color: Colors.green.shade700,
              active: diff.added.isNotEmpty,
            ),
            _CountBadge(
              label: '~${diff.modified.length} modified',
              color: Colors.amber.shade800,
              active: diff.modified.isNotEmpty,
            ),
            _CountBadge(
              label: '-${diff.removed.length} removed',
              color: scheme.error,
              active: diff.removed.isNotEmpty,
            ),
            _CountBadge(
              label: '${diff.unchanged.length} unchanged',
              color: scheme.onSurfaceVariant,
              active: false,
            ),
          ],
        ),
        const SizedBox(height: 10),
        if (entries.isEmpty)
          Text(
            'No file differences (${diff.unchanged.length} unchanged).',
            style: Theme.of(context).textTheme.bodySmall?.copyWith(
              color: scheme.onSurfaceVariant,
            ),
          )
        else
          ConstrainedBox(
            constraints: BoxConstraints(maxHeight: maxHeight),
            child: DecoratedBox(
              decoration: BoxDecoration(
                color: scheme.surfaceContainerLow,
                borderRadius: BorderRadius.circular(8),
                border: Border.all(color: scheme.outlineVariant),
              ),
              child: SingleChildScrollView(
                padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 8),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    for (final entry in entries)
                      Padding(
                        padding: const EdgeInsets.symmetric(vertical: 2),
                        child: Row(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            SizedBox(
                              width: 18,
                              child: Text(
                                entry.symbol,
                                style: TextStyle(
                                  fontFamily: studioMonoFamily,
                                  fontFamilyFallback: studioMonoFallback,
                                  fontWeight: FontWeight.w700,
                                  color: entry.color,
                                ),
                              ),
                            ),
                            Expanded(
                              child: Tooltip(
                                message: entry.path,
                                child: Text(
                                  entry.path,
                                  maxLines: 1,
                                  overflow: TextOverflow.ellipsis,
                                  style: const TextStyle(
                                    fontFamily: studioMonoFamily,
                                    fontFamilyFallback: studioMonoFallback,
                                    fontSize: 12,
                                  ),
                                ),
                              ),
                            ),
                          ],
                        ),
                      ),
                  ],
                ),
              ),
            ),
          ),
      ],
    );
  }
}

class _CountBadge extends StatelessWidget {
  const _CountBadge({required this.label, required this.color, required this.active});

  final String label;
  final Color color;
  final bool active;

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final foreground = active ? color : scheme.onSurfaceVariant;
    final background = active
        ? color.withValues(alpha: 0.12)
        : scheme.surfaceContainerHighest.withValues(alpha: 0.6);
    return Container(
      padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 3),
      decoration: BoxDecoration(
        color: background,
        borderRadius: BorderRadius.circular(6),
        border: Border.all(
          color: active ? color.withValues(alpha: 0.35) : scheme.outlineVariant,
        ),
      ),
      child: Text(
        label,
        style: TextStyle(
          fontSize: 12,
          fontWeight: active ? FontWeight.w600 : FontWeight.w400,
          color: foreground,
        ),
      ),
    );
  }
}

Future<bool?> showSkinDiffDialog(
  BuildContext context, {
  required String title,
  required SkinDiff diff,
  String? subtitle,
  String? warning,
  String confirmLabel = 'Continue',
  String cancelLabel = 'Cancel',
  bool showConfirm = true,
  bool showUnchanged = false,
}) => showDialog<bool>(
  context: context,
  barrierDismissible: false,
  builder: (dialogContext) {
    final tokens = dialogContext.studio;
    return StudioModal(
      title: title,
      titleIcon: Icons.difference_outlined,
      width: 460,
      onClose: () => Navigator.pop(dialogContext, false),
      footer: Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          TextButton(
            autofocus: true,
            onPressed: () => Navigator.pop(dialogContext, false),
            child: Text(cancelLabel),
          ),
          if (showConfirm) ...[
            SizedBox(width: tokens.spaceSm),
            FilledButton(
              onPressed: () => Navigator.pop(dialogContext, true),
              child: Text(confirmLabel),
            ),
          ],
        ],
      ),
      child: SingleChildScrollView(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            if (subtitle != null) ...[
              SelectableText(subtitle, style: tokens.body),
              SizedBox(height: tokens.spaceMd),
            ],
            SkinDiffList(diff: diff, showUnchanged: showUnchanged),
            if (warning != null) ...[
              SizedBox(height: tokens.spaceMd),
              Text(warning, style: tokens.body.copyWith(color: tokens.danger)),
            ],
          ],
        ),
      ),
    );
  },
);
