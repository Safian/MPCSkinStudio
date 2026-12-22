// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter/widgets.dart';

/// iOS can move the caret after EditableText handles the initial focus.
/// Wait for that frame, leaving subsequent taps and drags alone.
class NumberSelection extends StatelessWidget {
  const NumberSelection({
    super.key,
    required this.controller,
    required this.child,
    this.enabled = true,
  });
  final TextEditingController controller;
  final Widget child;
  final bool enabled;

  @override
  Widget build(BuildContext context) => Focus(
    canRequestFocus: false,
    skipTraversal: true,
    onFocusChange: (focused) {
      if (!focused || !enabled || controller.text.isEmpty) return;
      final text = controller.text;
      final field = FocusManager.instance.primaryFocus;
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (!context.mounted ||
            field?.hasPrimaryFocus != true ||
            controller.text != text ||
            !controller.value.composing.isCollapsed) {
          return;
        }
        controller.selection = TextSelection(baseOffset: 0, extentOffset: text.length);
      });
    },
    child: child,
  );
}
