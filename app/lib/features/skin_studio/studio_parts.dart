// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The pieces the new skin flow and the scene editor share.

import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import '../../agent_dictation.dart';
import '../../studio_theme.dart';

/// The one compact bar of a full-screen Skin Studio page.
class StudioTopBar extends StatelessWidget {
  const StudioTopBar({
    super.key,
    required this.title,
    required this.onBack,
    this.chip,
    this.center = const [],
    this.actions = const [],
  });

  final String title;
  final VoidCallback? onBack;
  final Widget? chip;
  final List<Widget> center, actions;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final narrow = MediaQuery.sizeOf(context).width < 720;
    return Container(
      height: 56,
      padding: EdgeInsets.symmetric(horizontal: narrow ? 8 : 16),
      decoration: BoxDecoration(
        border: Border(bottom: BorderSide(color: tokens.borderSubtle)),
      ),
      // A window too narrow for every button (large text, long device names) scrolls the bar.
      child: LayoutBuilder(
        builder: (context, room) => SingleChildScrollView(
          scrollDirection: Axis.horizontal,
          child: ConstrainedBox(
            constraints: BoxConstraints(minWidth: room.maxWidth),
            child: IntrinsicWidth(child: _row(context, tokens, narrow)),
          ),
        ),
      ),
    );
  }

  Widget _row(BuildContext context, StudioTokens tokens, bool narrow) => Row(
        children: [
          if (narrow)
            IconButton(tooltip: 'Skins', onPressed: onBack, icon: const Icon(Icons.arrow_back))
          else
            OutlinedButton.icon(
              onPressed: onBack,
              icon: const Icon(Icons.arrow_back, size: 16),
              label: const Text('Skins'),
            ),
          const SizedBox(width: 10),
          Expanded(
            child: Row(
              children: [
                Flexible(
                  child: ConstrainedBox(
                    constraints: const BoxConstraints(maxWidth: 220),
                    child: Text(
                      title,
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                      style: tokens.title,
                    ),
                  ),
                ),
                if (chip != null) ...[const SizedBox(width: 10), Flexible(child: chip!)],
              ],
            ),
          ),
          for (final item in center) ...[const SizedBox(width: 8), item],
          if (!narrow) const Spacer(),
          for (final item in actions) ...[SizedBox(width: narrow ? 4 : 10), item],
        ],
      );
}

/// A toolbar button that shows an icon only, named by its tooltip. [small] is the form for a narrow window.
class StudioIconButton extends StatelessWidget {
  const StudioIconButton({
    super.key,
    required this.tooltip,
    required this.icon,
    required this.onPressed,
    this.selected = false,
    this.small = false,
  });

  final String tooltip;
  final IconData icon;
  final VoidCallback? onPressed;
  final bool selected, small;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final size = small ? 30.0 : 32.0;
    return IconButton(
      tooltip: tooltip,
      onPressed: onPressed,
      isSelected: selected,
      visualDensity: VisualDensity.standard,
      padding: EdgeInsets.zero,
      constraints: BoxConstraints.tightFor(width: size, height: size),
      style: IconButton.styleFrom(
        minimumSize: Size.square(size),
        tapTargetSize: MaterialTapTargetSize.shrinkWrap,
        foregroundColor: tokens.textPrimary,
        backgroundColor: selected
            ? tokens.accentSoft
            : small
            ? null
            : tokens.surface4,
        side: small ? null : BorderSide(color: tokens.borderSubtle),
        shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(tokens.radiusSm)),
      ),
      icon: Icon(icon, size: 18),
    );
  }
}

/// The message field with dictation and Send.
class StudioPromptField extends StatelessWidget {
  const StudioPromptField({
    super.key,
    required this.controller,
    required this.hint,
    required this.onSend,
    this.trailing = const [],
    this.sendLabel = 'Send',
  });

  final TextEditingController controller;
  final String hint, sendLabel;
  final VoidCallback? onSend;
  final List<Widget> trailing;

  Future<void> _dictate(BuildContext context) async {
    final text = await showAgentDictation(context, onDevice: false);
    if (text != null) controller.text = '${controller.text} $text'.trim();
  }

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, constraints) {
      final field = CallbackShortcuts(
        bindings: {const SingleActivator(LogicalKeyboardKey.enter): () => onSend?.call()},
        child: TextField(
          controller: controller,
          minLines: 1,
          maxLines: 4,
          style: context.studio.body,
          textInputAction: TextInputAction.send,
          onSubmitted: (_) => onSend?.call(),
          decoration: InputDecoration(hintText: hint),
        ),
      );
      final actions = [
        for (final item in trailing) ...[const SizedBox(width: 8), item],
        if (supportsAgentDictation) ...[
          const SizedBox(width: 8),
          Tooltip(
            message: 'Dictate',
            child: OutlinedButton(onPressed: () => _dictate(context), child: const Text('Mic')),
          ),
        ],
        const SizedBox(width: 8),
        FilledButton(onPressed: onSend, child: Text(sendLabel)),
      ];
      // On a phone the buttons would squeeze the field to a few words per line. The editor's chat column
      // still fits Mic and Send; each further button needs its own room.
      if (constraints.maxWidth < 290 + 110 * trailing.length) {
        return Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            field,
            const SizedBox(height: 8),
            Row(mainAxisAlignment: MainAxisAlignment.end, children: actions),
          ],
        );
      }
      return Row(
        crossAxisAlignment: CrossAxisAlignment.end,
        children: [
          Expanded(child: field),
          ...actions,
        ],
      );
    },
  );
}

/// The user's own words in a conversation.
class StudioBubble extends StatelessWidget {
  const StudioBubble({super.key, required this.text, this.tag});

  final String text;
  final String? tag;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return Align(
      alignment: Alignment.centerRight,
      child: Container(
        margin: const EdgeInsets.only(bottom: 12, left: 32),
        padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 10),
        decoration: BoxDecoration(
          color: tokens.accentSoft,
          borderRadius: BorderRadius.circular(tokens.radiusLg),
        ),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            if (tag != null) ...[Text(tag!, style: tokens.caption), const SizedBox(height: 4)],
            Text(text, style: tokens.body),
          ],
        ),
      ),
    );
  }
}

/// A running request with its Cancel button.
class StudioProgress extends StatelessWidget {
  const StudioProgress({super.key, required this.label, this.onCancel});

  final String label;
  final VoidCallback? onCancel;

  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.only(bottom: 12),
    child: Row(
      children: [
        const SizedBox(width: 16, height: 16, child: CircularProgressIndicator(strokeWidth: 2)),
        const SizedBox(width: 10),
        Expanded(child: Text(label, style: context.studio.body)),
        if (onCancel != null) TextButton(onPressed: onCancel, child: const Text('Cancel')),
      ],
    ),
  );
}
