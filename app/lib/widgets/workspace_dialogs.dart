// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:material_ui/material_ui.dart';

import '../document.dart';

class StudioMark extends StatelessWidget {
  const StudioMark({super.key});
  @override
  Widget build(BuildContext context) => ClipRRect(
    borderRadius: BorderRadius.circular(8),
    child: Image.asset('assets/app_icon.png', width: 32, height: 32, fit: BoxFit.cover),
  );
}

class OpenIntent extends Intent {
  const OpenIntent();
}

class OutputNameDialog extends StatefulWidget {
  const OutputNameDialog({super.key});
  @override
  State<OutputNameDialog> createState() => _OutputNameDialogState();
}

class _OutputNameDialogState extends State<OutputNameDialog> {
  final controller = TextEditingController(text: 'Exported Skin')
    ..selection = const TextSelection(baseOffset: 0, extentOffset: 13);
  @override
  void dispose() {
    controller.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final valid =
        controller.text.trim().isNotEmpty &&
        !RegExp(r'[\\/:*?"<>|]').hasMatch(controller.text) &&
        !controller.text.endsWith('.') &&
        !controller.text.endsWith(' ');
    return AlertDialog(
      title: const Text('New output folder'),
      content: TextField(
        controller: controller,
        autofocus: true,
        onChanged: (_) => setState(() {}),
        onSubmitted: (_) {
          if (valid) Navigator.pop(context, controller.text.trim());
        },
      ),
      actions: [
        TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
        FilledButton(
          onPressed: valid ? () => Navigator.pop(context, controller.text.trim()) : null,
          child: const Text('Export'),
        ),
      ],
    );
  }
}

class Diagnostics extends StatelessWidget {
  const Diagnostics({super.key, required this.doc, required this.onClose});
  final VoidCallback onClose;
  final StudioDocument doc;
  @override
  Widget build(BuildContext context) => Column(
    crossAxisAlignment: CrossAxisAlignment.start,
    children: [
      Row(
        children: [
          const SizedBox(width: 12),
          Expanded(
            child: Text(
              doc.diagnostics.isEmpty ? 'No issues listed' : 'Issues (${doc.diagnostics.length})',
            ),
          ),
          IconButton(tooltip: 'Close issues', onPressed: onClose, icon: const Icon(Icons.close)),
        ],
      ),
      Expanded(
        child: ListView.builder(
          itemCount: doc.diagnostics.length,
          itemBuilder: (_, i) {
            final item = doc.diagnostics[i];
            return ListTile(
              dense: true,
              leading: Icon(
                item['severity'] == 'error' ? Icons.error_outline : Icons.warning_amber,
              ),
              title: Tooltip(
                message: item['path']?.toString() ?? '',
                child: Text(item['message'].toString()),
              ),
            );
          },
        ),
      ),
    ],
  );
}
