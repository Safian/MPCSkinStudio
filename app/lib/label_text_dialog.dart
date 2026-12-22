// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

class LabelTextDialog extends StatefulWidget {
  const LabelTextDialog({super.key, required this.initial, this.shared = false});
  final String initial;
  final bool shared;

  @override
  State<LabelTextDialog> createState() => _LabelTextDialogState();
}

class _LabelTextDialogState extends State<LabelTextDialog> {
  late final _controller = TextEditingController.fromValue(
    TextEditingValue(
      text: widget.initial,
      selection: TextSelection(baseOffset: 0, extentOffset: widget.initial.length),
    ),
  );

  void _close([String? value]) {
    if (ModalRoute.of(context)?.isCurrent == true) Navigator.pop(context, value);
  }

  @override
  void dispose() {
    _controller.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => CallbackShortcuts(
    bindings: {
      const SingleActivator(LogicalKeyboardKey.escape): () => _close(),
      const SingleActivator(LogicalKeyboardKey.enter): () => _close(_controller.text),
      const SingleActivator(LogicalKeyboardKey.numpadEnter): () => _close(_controller.text),
    },
    child: AlertDialog(
      title: const Text('Edit label'),
      content: TextField(
        autofocus: true,
        controller: _controller,
        maxLength: 256,
        maxLines: 1,
        textInputAction: TextInputAction.done,
        onSubmitted: (value) => _close(value),
        decoration: InputDecoration(
          labelText: 'Text',
          helperText: widget.shared ? 'Changes every instance of this component.' : null,
          helperMaxLines: 2,
        ),
      ),
      actions: [
        TextButton(onPressed: () => _close(), child: const Text('Cancel')),
        FilledButton(onPressed: () => _close(_controller.text), child: const Text('Apply')),
      ],
    ),
  );
}
