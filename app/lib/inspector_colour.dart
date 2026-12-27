// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:material_ui/material_ui.dart';

import 'canvas.dart' show skinColor;
import 'widgets/studio_chrome.dart';

class InspectorColour extends StatefulWidget {
  const InspectorColour({super.key, required this.title, required this.initial});
  final String title;
  final Object? initial;

  @override
  State<InspectorColour> createState() => _InspectorColourState();
}

class _InspectorColourState extends State<InspectorColour> {
  late final TextEditingController input;
  late int alpha;

  @override
  void initState() {
    super.initState();
    final initial = widget.initial?.toString().replaceFirst('#', '') ?? '';
    final argb = initial == '0'
        ? '00000000'
        : RegExp(r'^[0-9a-fA-F]{8}$').hasMatch(initial)
        ? initial
        : RegExp(r'^[0-9a-fA-F]{6}$').hasMatch(initial)
        ? 'ff$initial'
        : 'ff000000';
    alpha = int.parse(argb.substring(0, 2), radix: 16);
    input = TextEditingController(text: argb.substring(2).toUpperCase())
      ..selection = const TextSelection(baseOffset: 0, extentOffset: 6);
  }

  @override
  void dispose() {
    input.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final text = input.text.trim();
    final valid = RegExp(r'^#?[a-fA-F0-9]{6}$').hasMatch(text);
    final colour =
        alpha.toRadixString(16).padLeft(2, '0') + text.replaceFirst('#', '').toLowerCase();
    return StudioModal(
      title: widget.title,
      titleIcon: Icons.palette_outlined,
      width: 360,
      footer: Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
          const SizedBox(width: 8),
          FilledButton(
            onPressed: valid ? () => Navigator.pop(context, colour) : null,
            child: const Text('Apply'),
          ),
        ],
      ),
      child: SingleChildScrollView(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
              Wrap(
                spacing: 4,
                runSpacing: 4,
                children: [
                  for (final rgb in [
                    'FFFFFF',
                    '101820',
                    'FF5454',
                    'FFAA33',
                    'FFDD55',
                    '39D98A',
                    '49AAFF',
                    'AD80FF',
                  ])
                    IconButton(
                      tooltip: '#$rgb',
                      onPressed: () => setState(() {
                        input.text = rgb;
                        if (alpha == 0) alpha = 255;
                      }),
                      icon: Icon(Icons.circle, color: skinColor('ff$rgb')),
                    ),
                ],
              ),
              const SizedBox(height: 12),
              TextField(
                controller: input,
                autofocus: true,
                onChanged: (_) => setState(() {}),
                onSubmitted: (_) {
                  if (valid) Navigator.pop(context, colour);
                },
                decoration: InputDecoration(
                  labelText: 'Hex colour',
                  hintText: '#49AAFF',
                  errorText: valid ? null : 'Use six digits, for example #49AAFF',
                  suffixIcon: Icon(
                    Icons.circle,
                    color: valid ? skinColor(colour) : Colors.transparent,
                  ),
                ),
              ),
              const SizedBox(height: 12),
              Text('Opacity ${(alpha * 100 / 255).round()}%'),
              Slider(
                value: alpha.toDouble(),
                max: 255,
                onChanged: (v) => setState(() => alpha = v.round()),
              ),
            ],
          ),
        ),
      );
  }
}
