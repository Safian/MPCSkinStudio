// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:material_ui/material_ui.dart';

import 'document.dart';
import 'shape_artwork.dart';
import 'tool_bridge.dart';

class WaveStripPanel extends StatefulWidget {
  const WaveStripPanel({super.key, required this.doc, required this.node});
  final StudioDocument doc;
  final Json node;

  @override
  State<WaveStripPanel> createState() => _WaveStripPanelState();
}

class _WaveStripPanelState extends State<WaveStripPanel> {
  final parameter = TextEditingController();
  bool expanded = false, pending = false;
  String? error;

  @override
  void dispose() {
    parameter.dispose();
    super.dispose();
  }

  @override
  void didUpdateWidget(WaveStripPanel oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (!identical(oldWidget.node, widget.node)) {
      expanded = false;
      error = null;
      parameter.clear();
    }
  }

  bool get available {
    final doc = widget.doc;
    return !doc.busy &&
        !doc.livePreview &&
        doc.selectedIds.length == 1 &&
        identical(widget.node, doc.selected) &&
        !doc.lockedLayers.contains(widget.node['id']);
  }

  Future<void> apply() async {
    if (!available || pending) return;
    final doc = widget.doc;
    final node = widget.node;
    final id = int.tryParse(parameter.text.trim());
    if (id == null || id < 0 || id >= 4096) {
      setState(() => error = 'Enter a parameter number from 0 to 4095.');
      return;
    }
    final options = doc.parameterSettings(id).choices;
    setState(() {
      pending = true;
      error = null;
    });
    try {
      final bytes = await waveStripArtwork(options);
      if (!mounted || !available || !identical(widget.node, node)) return;
      await doc.editProperty(node, {
        'op': 'setWaveStrip',
        'parameter': id,
        'bytes': bytes,
        'frames': options.length,
      });
    } on FormatException catch (e) {
      if (mounted && identical(widget.node, node)) setState(() => error = e.message);
    } catch (e) {
      if (mounted) doc.reportError(e);
    } finally {
      if (mounted) setState(() => pending = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    final doc = widget.doc;
    final node = widget.node;
    if (node['type'] != 'Image' ||
        node['editable'] != true ||
        node['id'] != "root/${node['topIndex']}" ||
        node['definition'] != null ||
        doc.generic ||
        doc.binding.reference ||
        doc.livePreview ||
        !const {'Regular', 'FilmStrip'}.contains(node['data']?['imageType'])) {
      return const SizedBox.shrink();
    }
    if (!expanded) {
      return OutlinedButton(
        onPressed: !available || pending
            ? null
            : () {
                if (node['data']?['imageType'] == 'FilmStrip') {
                  parameter.text = node['previewParameter']?.toString() ?? '';
                }
                setState(() => expanded = true);
              },
        child: const Text('Link waveform'),
      );
    }
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        const Text(
          'Replace this image with an illustrated waveform for each choice. This is not a live signal.',
        ),
        TextField(
          controller: parameter,
          autofocus: true,
          selectAllOnFocus: true,
          enabled: available && !pending,
          keyboardType: TextInputType.number,
          decoration: InputDecoration(
            labelText: 'Waveform parameter number',
            errorText: error,
            errorMaxLines: 3,
          ),
          onSubmitted: (_) => apply(),
        ),
        Wrap(
          alignment: WrapAlignment.end,
          children: [
            TextButton(
              onPressed: pending
                  ? null
                  : () => setState(() {
                      expanded = false;
                      error = null;
                    }),
              child: const Text('Cancel'),
            ),
            FilledButton(
              onPressed: !available || pending ? null : apply,
              child: const Text('Create waveform'),
            ),
          ],
        ),
      ],
    );
  }
}
