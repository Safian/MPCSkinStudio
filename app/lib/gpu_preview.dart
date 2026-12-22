// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:typed_data';

import 'package:material_ui/material_ui.dart';

import 'document.dart';
import 'tool_bridge.dart';

/// Uses the real scene renderer via the trusted local bridge. Fixture state is
/// separate from the skin and does not write plugin parameters.
class GpuPreviewDialog extends StatefulWidget {
  const GpuPreviewDialog({super.key, required this.document});
  final StudioDocument document;
  @override
  State<GpuPreviewDialog> createState() => _GpuPreviewDialogState();
}

class _GpuPreviewDialogState extends State<GpuPreviewDialog> {
  List<String> kinds = [];
  String? kind;
  int look = 1, sequence = 0;
  double value = 0.5;
  Uint8List? png;
  String? error;
  bool busy = false;

  @override
  void initState() {
    super.initState();
    initialize();
  }

  Future<void> initialize() async {
    try {
      final options = await widget.document.bridge.call('gpuPreviewOptions', {
        'tab': widget.document.screen?['name'],
      }) as Json;
      if (!mounted) return;
      setState(() {
        kinds = (options['kinds'] as List).cast<String>();
        kind = options['preferred'] as String? ?? kinds.first;
      });
      await render();
    } catch (e) {
      if (mounted) setState(() => error = e.toString());
    }
  }

  Future<void> render() async {
    if (kind == null) return;
    final id = ++sequence;
    final doc = widget.document;
    final rev = doc.inspection?['revision'];
    setState(() {
      busy = true;
      error = null;
      png = null;
    });
    try {
      final result = await doc.bridge.call('renderGpuPreview', {
        'kind': kind,
        'value': value,
        'look': look,
        if (doc.source != null) 'source': doc.source,
        if (doc.source != null) 'revision': rev,
      }) as Json;
      if (!mounted || id != sequence) return;
      if (result['revision'] != rev || doc.inspection?['revision'] != rev) {
        throw const BridgeException('Stale preview; refresh.');
      }
      setState(() {
        png = base64Decode(result['pngBase64'] as String);
      });
    } catch (e) {
      if (mounted && id == sequence) setState(() => error = e.toString());
    } finally {
      if (mounted && id == sequence) setState(() => busy = false);
    }
  }

  String get valueLabel => switch (kind) {
    'osc' => 'Wave phase',
    'noise' => 'Noise colour',
    'lfo' => 'Start phase',
    'env' => 'Sustain level',
    'filter' => 'Log cutoff',
    'fx-eq' => 'Mid gain',
    'fx-compressor' => 'Upper ratio',
    'fx-delay' => 'Feedback',
    'fx-distortion' => 'Drive',
    'fx-reverb' => 'Decay time',
    'fx-chorus' => 'Depth',
    'fx-flanger' => 'Depth',
    'fx-phaser' => 'Depth',
    'fx-hyperdim' => 'Detune',
    'fx-utility' => 'Width',
    'fx-bode' => 'Shift',
    'fx-convolve' => 'Decay',
    _ => 'Fixture value',
  };

  @override
  Widget build(BuildContext context) => AlertDialog(
    title: const Text('Native GPU scene preview'),
    content: SizedBox(
      width: 680,
      child: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          const Text(
            'Production C++ scene • CPU reference renderer • deterministic sample state, not live DSP or screen composition.',
          ),
          Wrap(
            spacing: 20,
            children: [
              if (kind != null)
                DropdownButton<String>(
                  value: kind,
                  items: [
                    for (final k in kinds) DropdownMenuItem(value: k, child: Text(k.toUpperCase())),
                  ],
                  onChanged: busy
                      ? null
                      : (k) {
                          setState(() => kind = k);
                          render();
                        },
                ),
              DropdownButton<int>(
                value: look,
                items: [
                  for (var i = 1; i <= 3; i++) DropdownMenuItem(value: i, child: Text('Look $i')),
                ],
                onChanged: busy
                    ? null
                    : (v) {
                        setState(() => look = v!);
                        render();
                      },
              ),
            ],
          ),
          SizedBox(
            height: 260,
            child: Center(
              child: busy
                  ? const CircularProgressIndicator()
                  : png != null
                  ? Image.memory(png!, fit: BoxFit.contain)
                  : Text(error ?? 'Loading preview…'),
            ),
          ),
          Text('$valueLabel: ${value.toStringAsFixed(2)}'),
          Slider(
            value: value,
            onChanged: busy || kind == null ? null : (v) => setState(() => value = v),
            onChangeEnd: (_) => render(),
          ),
          TextButton(onPressed: busy || kind == null ? null : render, child: const Text('Refresh')),
        ],
      ),
    ),
    actions: [TextButton(onPressed: () => Navigator.pop(context), child: const Text('Close'))],
  );
}
