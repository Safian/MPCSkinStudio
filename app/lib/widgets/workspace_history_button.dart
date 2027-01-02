// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../document.dart';
import '../features/skin_studio/studio_parts.dart';
import '../state/document_providers.dart';

class WorkspaceHistoryButton extends ConsumerWidget {
  const WorkspaceHistoryButton({super.key, this.compact = false});

  final bool compact;

  @override
  Widget build(BuildContext context, WidgetRef ref) {
    final doc = ref.read(documentProvider);
    final busy = ref.watch(documentBusyProvider);
    ref.watch(
      documentProvider.select(
        (d) => (
          d.historyEntries.length,
          d.historyCursor,
          d.source,
          d.historyEntries.lastOrNull?.label,
        ),
      ),
    );
    final history = doc.historyEntries;
    final colors = Theme.of(context).colorScheme;

    return MenuAnchor(
      builder: (_, controller, child) {
        final open = busy || history.isEmpty
            ? null
            : () => controller.isOpen ? controller.close() : controller.open();
        return compact
            ? StudioIconButton(
                tooltip: 'Versions',
                onPressed: open,
                icon: Icons.history,
                small: MediaQuery.sizeOf(context).width < 1000,
              )
            : OutlinedButton(onPressed: open, child: const Text('Versions'));
      },
      menuChildren: [
        for (final entry in history.reversed)
          MenuItemButton(
            leadingIcon: Icon(
              entry.current ? Icons.check : Icons.history,
              size: 18,
              color: entry.current ? colors.primary : colors.onSurfaceVariant,
            ),
            style: entry.current
                ? MenuItemButton.styleFrom(
                    backgroundColor: colors.primaryContainer.withValues(alpha: 0.45),
                  )
                : null,
            onPressed: busy ? null : () => doc.jumpToHistory(entry.index),
            child: Text(
              '${entry.index + 1}. ${entry.label}',
              style: TextStyle(
                fontWeight: entry.current ? FontWeight.w600 : FontWeight.w400,
                color: entry.current ? colors.primary : null,
              ),
            ),
          ),
      ],
    );
  }
}
