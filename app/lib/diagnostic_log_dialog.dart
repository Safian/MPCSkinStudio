// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import 'core/studio_log.dart';

Future<void> showDiagnosticLog(BuildContext context) => showDialog<void>(
  context: context,
  builder: (_) => const _DiagnosticLogDialog(),
);

enum _LogFilter {
  all('All'),
  issues('Warn/Err'),
  importFlow('Import'),
  play('Play'),
  liveSsh('SSH/Live');

  const _LogFilter(this.label);
  final String label;

  bool get errorsOnly => this == _LogFilter.issues;

  Set<String>? get tags => switch (this) {
    _LogFilter.all || _LogFilter.issues => null,
    _LogFilter.importFlow => const {'import', 'catalogue', 'projection'},
    _LogFilter.play => const {'play'},
    _LogFilter.liveSsh => const {'ssh', 'live', 'feed'},
  };
}

class _DiagnosticLogDialog extends StatefulWidget {
  const _DiagnosticLogDialog();

  @override
  State<_DiagnosticLogDialog> createState() => _DiagnosticLogDialogState();
}

class _DiagnosticLogDialogState extends State<_DiagnosticLogDialog> {
  _LogFilter _filter = _LogFilter.all;
  bool _copied = false;

  @override
  void initState() {
    super.initState();
    StudioLog.addListener(_onLogChanged);
  }

  void _onLogChanged() {
    if (mounted) setState(() => _copied = false);
  }

  @override
  void dispose() {
    StudioLog.removeListener(_onLogChanged);
    super.dispose();
  }

  Future<void> _copy(List<StudioLogEntry> entries) async {
    final text = entries.isEmpty ? '(empty)' : entries.map((e) => e.format()).join('\n');
    await Clipboard.setData(ClipboardData(text: text));
    if (!mounted) return;
    setState(() => _copied = true);
    ScaffoldMessenger.of(context).showSnackBar(
      SnackBar(
        content: Text('Copied ${entries.length} log entries.'),
        duration: const Duration(seconds: 2),
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final entries = StudioLog.filtered(errorsOnly: _filter.errorsOnly, tags: _filter.tags);
    final colors = Theme.of(context).colorScheme;
    final dark = Theme.of(context).brightness == Brightness.dark;
    return AlertDialog(
      title: Row(
        children: [
          const Icon(Icons.receipt_long_outlined, size: 20),
          const SizedBox(width: 8),
          const Expanded(child: Text('Diagnostic log')),
          Text(
            '${StudioLog.length}/${StudioLog.maxEntries}',
            style: Theme.of(context).textTheme.bodySmall,
          ),
        ],
      ),
      content: SizedBox(
        width: 560,
        height: 400,
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            SingleChildScrollView(
              scrollDirection: Axis.horizontal,
              child: Row(
                children: [
                  for (final filter in _LogFilter.values)
                    Padding(
                      padding: const EdgeInsets.only(right: 6),
                      child: ChoiceChip(
                        label: Text(filter.label),
                        selected: _filter == filter,
                        visualDensity: VisualDensity.compact,
                        onSelected: (_) => setState(() {
                          _filter = filter;
                          _copied = false;
                        }),
                      ),
                    ),
                ],
              ),
            ),
            const SizedBox(height: 8),
            Expanded(
              child: DecoratedBox(
                decoration: BoxDecoration(
                  color: dark ? const Color(0xff111317) : colors.surfaceContainerHighest,
                  borderRadius: BorderRadius.circular(8),
                  border: Border.all(color: colors.outlineVariant),
                ),
                child: entries.isEmpty
                    ? const Center(child: Text('No log entries yet.'))
                    : ListView.builder(
                        reverse: true,
                        padding: const EdgeInsets.all(8),
                        itemCount: entries.length,
                        itemBuilder: (_, index) {
                          final entry = entries[entries.length - 1 - index];
                          final color = switch (entry.level) {
                            StudioLogLevel.error => colors.error,
                            StudioLogLevel.warn =>
                              dark ? const Color(0xffffcf83) : const Color(0xff8a4b00),
                            StudioLogLevel.info => colors.onSurface,
                          };
                          return Padding(
                            padding: const EdgeInsets.symmetric(vertical: 2),
                            child: SelectableText(
                              entry.format(),
                              style: TextStyle(
                                fontFamily: 'monospace',
                                fontSize: 11,
                                height: 1.3,
                                color: color,
                              ),
                            ),
                          );
                        },
                      ),
              ),
            ),
          ],
        ),
      ),
      actions: [
        TextButton(
          onPressed: StudioLog.length == 0 ? null : StudioLog.clear,
          child: const Text('Clear'),
        ),
        FilledButton.tonalIcon(
          onPressed: () => _copy(entries),
          icon: Icon(_copied ? Icons.check : Icons.copy, size: 16),
          label: Text(_copied ? 'Copied' : 'Copy'),
        ),
        TextButton(
          onPressed: () => Navigator.pop(context),
          child: const Text('Close'),
        ),
      ],
    );
  }
}
