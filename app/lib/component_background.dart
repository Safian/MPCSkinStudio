// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:file_picker/file_picker.dart';
import 'package:material_ui/material_ui.dart';

import 'canvas.dart' show assetImage;
import 'component_inspector.dart' show InspectorSection;
import 'document.dart';
import 'tool_bridge.dart';

class ComponentBackground extends StatefulWidget {
  const ComponentBackground({super.key, required this.doc, required this.node});
  final StudioDocument doc;
  final Json node;

  @override
  State<ComponentBackground> createState() => _ComponentBackgroundState();
}

class _ComponentBackgroundState extends State<ComponentBackground> {
  String? target;

  @override
  void didUpdateWidget(ComponentBackground oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (oldWidget.node['id'] != widget.node['id'] ||
        oldWidget.node['definition'] != widget.node['definition']) {
      target = null;
    }
  }

  @override
  Widget build(BuildContext context) {
    final doc = widget.doc, node = widget.node;
    final background = node['definitionBackground'];
    if (doc.generic ||
        doc.binding.reference ||
        doc.livePreview ||
        background is! Json ||
        (node['editable'] != true && node['definitionEditable'] != true) ||
        doc.lockedLayers.contains(node['id']) ||
        doc.lockedLayers.contains("root/${node['topIndex']}")) {
      return const SizedBox.shrink();
    }
    final normal = background['unfocussed'], focused = background['focussed'];
    if (normal is! Json || focused is! Json) return const SizedBox.shrink();
    final different = normal['colour'] != focused['colour'] || normal['image'] != focused['image'];
    final state = target ?? (different ? 'unfocussed' : 'both');
    final current = state == 'focussed' ? focused : normal;
    final image = current['image'] as String? ?? '';
    final colour = (current['colour'] ?? '0').toString().padLeft(8, '0');
    return InspectorSection(
      'Background',
      detail: image.isNotEmpty
          ? 'Image'
          : colour.startsWith('00')
          ? 'Transparent'
          : '#${colour.toUpperCase()}',
      children: [
        if ((node['definitionReferences'] as int? ?? 0) > 1)
          Text('Applies to all instances', style: Theme.of(context).textTheme.bodySmall),
        DropdownButton<String>(
          isExpanded: true,
          value: state,
          items: const [
            DropdownMenuItem(value: 'both', child: Text('Normal and focused')),
            DropdownMenuItem(value: 'unfocussed', child: Text('Normal only')),
            DropdownMenuItem(value: 'focussed', child: Text('Focused only')),
          ],
          onChanged: doc.busy ? null : (value) => setState(() => target = value),
        ),
        _FillEditor(
          key: ValueKey((node['id'], node['definition'], state, colour, image)),
          doc: doc,
          node: node,
          state: state,
          colour: colour,
          image: image,
        ),
      ],
    );
  }
}

class _FillEditor extends StatefulWidget {
  const _FillEditor({
    super.key,
    required this.doc,
    required this.node,
    required this.state,
    required this.colour,
    required this.image,
  });
  final StudioDocument doc;
  final Json node;
  final String state, colour, image;

  @override
  State<_FillEditor> createState() => _FillEditorState();
}

class _FillEditorState extends State<_FillEditor> {
  static final _generated = RegExp(r'^round_([a-f0-9]{8})_(\d+)_[a-f0-9]{12}\.png$');
  late final rounded = _generated.firstMatch(widget.image);
  late final colour = TextEditingController(
    text: (rounded?.group(1) ?? widget.colour).toUpperCase(),
  );
  late final radius = TextEditingController(text: rounded?.group(2) ?? '0');
  bool get picture => widget.image.isNotEmpty && rounded == null;
  bool pending = false;
  String? error;

  @override
  void dispose() {
    colour.dispose();
    radius.dispose();
    super.dispose();
  }

  String? get argb {
    final text = colour.text.trim().replaceFirst(RegExp(r'^#'), '').toLowerCase();
    if (!RegExp(r'^(?:[a-f0-9]{6}|[a-f0-9]{8})$').hasMatch(text)) return null;
    return text.length == 6 ? 'ff$text' : text;
  }

  Future<void> save({bool pick = false, bool remove = false}) async {
    final doc = widget.doc, node = widget.node;
    if (pending || doc.busy) return;
    final fill = argb;
    final r = pick || remove || picture ? 0 : int.tryParse(radius.text.trim());
    final rect = (node['rect'] as List).cast<num>();
    final w = rect[2].round(), h = rect[3].round();
    final maxRadius = math.min(1024, math.min(w, h) ~/ 2);
    if (fill == null) {
      setState(() => error = 'Enter RRGGBB or AARRGGBB.');
      return;
    }
    if (r == null || r < 0 || r > maxRadius) {
      setState(() => error = 'Use a radius between 0 and $maxRadius px.');
      return;
    }
    if (r > 0 && (w > 4096 || h > 4096 || w * h > 4194304)) {
      setState(() => error = 'This component is too large to round.');
      return;
    }
    if (r > 0 && fill.startsWith('00')) {
      setState(() => error = 'Choose a visible fill before rounding.');
      return;
    }
    setState(() {
      pending = true;
      error = null;
    });
    try {
      Uint8List? bytes;
      if (pick) {
        final result = await FilePicker.platform.pickFiles(
          type: FileType.custom,
          allowedExtensions: ['png'],
          withData: true,
        );
        if (result == null) return;
        bytes = result.files.single.bytes;
        if (bytes == null || bytes.length > 8 * 1024 * 1024) {
          throw const FormatException('Choose a PNG up to 8 MB.');
        }
      } else if (r > 0) {
        bytes = await _rounded(w, h, Color(int.parse(fill, radix: 16)), r.toDouble());
      }
      if (!mounted || !identical(node, doc.selected)) return;
      await doc.setComponentBackground(
        node,
        colour: fill,
        state: widget.state,
        radius: r,
        bytes: bytes,
        clearImage: remove || (rounded != null && r == 0),
      );
    } catch (e) {
      if (mounted) setState(() => error = e.toString());
    } finally {
      if (mounted) setState(() => pending = false);
    }
  }

  Future<Uint8List> _rounded(int w, int h, Color color, double r) async {
    final recorder = ui.PictureRecorder();
    ui.Canvas(recorder).drawRRect(
      ui.RRect.fromRectAndRadius(
        ui.Rect.fromLTWH(0, 0, w.toDouble(), h.toDouble()),
        ui.Radius.circular(r),
      ),
      ui.Paint()..color = color,
    );
    final scene = recorder.endRecording();
    try {
      final image = await scene.toImage(w, h);
      try {
        final data = await image.toByteData(format: ui.ImageByteFormat.png);
        if (data == null) throw StateError('Could not render the background.');
        return data.buffer.asUint8List(data.offsetInBytes, data.lengthInBytes);
      } finally {
        image.dispose();
      }
    } finally {
      scene.dispose();
    }
  }

  @override
  Widget build(BuildContext context) {
    final busy = widget.doc.busy || pending;
    final fill = argb;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Row(
          children: [
            Expanded(
              flex: 3,
              child: TextField(
                controller: colour,
                enabled: !busy,
                onSubmitted: (_) => save(),
                onChanged: (_) => setState(() => error = null),
                decoration: InputDecoration(
                  labelText: 'Fill hex',
                  isDense: true,
                  prefixIconConstraints: const BoxConstraints(minWidth: 26),
                  prefixIcon: Icon(
                    Icons.circle,
                    size: 18,
                    color: fill == null ? Colors.transparent : Color(int.parse(fill, radix: 16)),
                  ),
                ),
              ),
            ),
            if (!picture) ...[
              const SizedBox(width: 8),
              Expanded(
                flex: 2,
                child: TextField(
                  controller: radius,
                  enabled: !busy,
                  keyboardType: TextInputType.number,
                  onSubmitted: (_) => save(),
                  decoration: const InputDecoration(
                    labelText: 'Radius',
                    suffixText: 'px',
                    isDense: true,
                  ),
                ),
              ),
            ],
          ],
        ),
        if (picture) ...[
          const SizedBox(height: 8),
          SizedBox(
            height: 48,
            child: Center(
              child: AspectRatio(
                aspectRatio:
                    math.max(1.0, (widget.node['rect'][2] as num).toDouble()) /
                    math.max(1.0, (widget.node['rect'][3] as num).toDouble()),
                child: assetImage(widget.doc.source ?? '', widget.image),
              ),
            ),
          ),
        ],
        if (error != null)
          Text(error!, style: TextStyle(color: Theme.of(context).colorScheme.error)),
        Wrap(
          spacing: 4,
          children: [
            OutlinedButton(onPressed: busy ? null : () => save(), child: const Text('Apply fill')),
            TextButton(
              onPressed: busy ? null : () => save(pick: true),
              child: Text(picture ? 'Replace PNG' : 'Add PNG'),
            ),
            if (picture)
              TextButton(
                onPressed: busy ? null : () => save(remove: true),
                child: const Text('Remove PNG'),
              ),
          ],
        ),
        if (picture)
          Text(
            'Remove the picture to round a solid fill.',
            style: Theme.of(context).textTheme.bodySmall,
          ),
      ],
    );
  }
}
