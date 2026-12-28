// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'number_selection.dart';

import 'dart:math' as math;

import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import 'canvas.dart' show canvasPreviewColour, nodeFace;
import 'core/skin_structure.dart' show fontHeightPerEm;
import 'document.dart';
import 'tool_bridge.dart';
import 'shape_artwork.dart';

/// Repeatable placement of ordinary native controls at artboard coordinates.
class PlacePanel extends StatefulWidget {
  const PlacePanel({
    super.key,
    required this.doc,
    required this.done,
    this.origin,
    this.onInserted,
    this.scrollController,
  });
  final StudioDocument doc;
  final VoidCallback done;
  final Offset? origin;
  final VoidCallback? onInserted;
  final ScrollController? scrollController;
  @override
  State<PlacePanel> createState() => _PlacePanelState();
}

class _PlacePanelState extends State<PlacePanel> {
  String kind = 'Text';
  final xPosition = TextEditingController(),
      yPosition = TextEditingController(),
      width = TextEditingController(),
      height = TextEditingController(),
      title = TextEditingController(text: 'Label'),
      size = TextEditingController(text: '18'),
      colour = TextEditingController(text: 'FFEFE1CE'),
      fill = TextEditingController(text: 'FF30291F'),
      border = TextEditingController(text: 'FF79684F'),
      radius = TextEditingController(text: '0'),
      parameter = TextEditingController();
  late (Object?, Object?) _screen;
  bool pending = false;
  bool _positionExpanded = false;
  String? error;
  late final previewFields = Listenable.merge([
    width,
    height,
    title,
    size,
    colour,
    fill,
    border,
    radius,
    parameter,
  ]);
  bool get staticLabel => kind == 'Text' || kind == 'Field';
  bool get artwork => const ['Sine', 'Panel', 'Power', 'Routing'].contains(kind);
  bool get bound => const ['Dial', 'Side', 'Stack', 'Value', 'Name', 'Menu'].contains(kind);
  List<TextEditingController> get coordinates => [xPosition, yPosition, width, height];
  (Object?, Object?) get screen => (widget.doc.screen?['tab'], widget.doc.screen?['screen']);

  @override
  void initState() {
    super.initState();
    _screen = screen;
    suggestBounds();
  }

  @override
  void didUpdateWidget(PlacePanel oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (!identical(oldWidget.doc, widget.doc) || _screen != screen) {
      _screen = screen;
      error = null;
      suggestBounds();
    }
  }

  void suggestBounds({bool keepSize = false}) {
    final (defaultWidth, defaultHeight) = switch (kind) {
      'Text' || 'Name' || 'Value' => (200, 40),
      'Field' || 'Menu' => (240, 48),
      'Dial' => (100, 100),
      'Side' => (240, 100),
      'Stack' => (140, 180),
      _ => (240, 160),
    };
    final board = widget.doc.projection?['rect'] as List?;
    final requestedWidth = keepSize ? int.tryParse(width.text) ?? defaultWidth : defaultWidth;
    final requestedHeight = keepSize ? int.tryParse(height.text) ?? defaultHeight : defaultHeight;
    final w = board == null ? requestedWidth : math.min(requestedWidth, (board[2] as num).floor());
    final h = board == null
        ? requestedHeight
        : math.min(requestedHeight, (board[3] as num).floor());
    final at =
        widget.origin ??
        widget.doc.suggestedPlacement(Size(w.toDouble(), h.toDouble())) ??
        Offset.zero;
    final maxX = board == null ? at.dx.round() : (board[2] as num).floor() - w;
    final maxY = board == null ? at.dy.round() : (board[3] as num).floor() - h;
    xPosition.text = at.dx.round().clamp(0, math.max(0, maxX)).toString();
    yPosition.text = at.dy.round().clamp(0, math.max(0, maxY)).toString();
    width.text = w.toString();
    height.text = h.toString();
  }

  @override
  void dispose() {
    for (final c in [...coordinates, title, size, colour, fill, border, radius, parameter]) {
      c.dispose();
    }
    super.dispose();
  }

  String hex(TextEditingController c) {
    final s = c.text.trim().replaceFirst('#', '');
    if (!RegExp(r'^(?:[0-9a-fA-F]{6}|[0-9a-fA-F]{8})$').hasMatch(s)) {
      throw const FormatException('Use RRGGBB or AARRGGBB.');
    }
    return s.length == 6 ? 'ff$s' : s;
  }

  List<Json> partsFor(int w, int h, {bool preview = false}) {
    final r = [0, 0, w, h];
    final enteredText = staticLabel ? title.text.trim() : '';
    final text = staticLabel && enteredText.isEmpty ? 'Label' : enteredText;
    if (text.length > 256) throw const FormatException('Enter a label up to 256 characters.');
    final enteredId = bound ? int.tryParse(parameter.text.trim()) : null;
    final id = enteredId != null && enteredId >= 0 && enteredId < 4096 ? enteredId : null;
    if (bound && id == null && !preview) {
      throw const FormatException('Choose a parameter from 0 to 4095.');
    }
    final name = staticLabel
        ? text
        : id == null
        ? kind
        : widget.doc.parameterSettings(id).name;
    final parts = <Json>[];
    if (artwork || kind == 'Field') {
      final curve = double.tryParse(radius.text);
      if (curve == null || !curve.isFinite || curve < 0) {
        throw const FormatException('Invalid corner radius.');
      }
      parts.add({
        'sdk': 'image',
        'name': kind,
        'rect': r,
        'shape': artwork ? kind : 'Panel',
        'fill': hex(fill),
        'border': hex(border),
        'radius': curve,
      });
    }
    void label(String type, List<int> rect) {
      final em = double.tryParse(size.text);
      if (em == null || !em.isFinite || em < 1 || em > 160) {
        throw const FormatException('Font size must be 1–160.');
      }
      parts.add({
        'sdk': 'label-$type',
        'rect': rect,
        'name': name,
        if (type == 'text') 'text': text,
        if (type != 'text') 'parameter': id,
        'height': em * fontHeightPerEm,
        'colour': hex(colour),
      });
    }

    if (staticLabel) label('text', r);
    if (kind == 'Value' || kind == 'Name') label(kind.toLowerCase(), r);
    if (kind == 'Menu') parts.add({'sdk': 'combobox', 'name': name, 'parameter': id, 'rect': r});
    if (const ['Dial', 'Side', 'Stack'].contains(kind)) {
      final side = kind == 'Side'
          ? math.min(h, w ~/ 2)
          : kind == 'Stack'
          ? math.min(w, h ~/ 2)
          : math.min(w, h);
      if (side < 8) throw const FormatException('Allow more room for the dial.');
      final left = kind == 'Side' ? 0 : (w - side) ~/ 2;
      parts.add({
        'sdk': 'knob-nolabel',
        'name': name,
        'parameter': id,
        'rect': [left, (h - side) ~/ 2, side, side],
      });
      if (kind == 'Side') {
        label('name', [side, 0, w - side, h ~/ 2]);
        label('value', [side, h ~/ 2, w - side, h ~/ 2]);
      }
      if (kind == 'Stack') {
        label('name', [0, 0, w, (h - side) ~/ 2]);
        label('value', [0, h - (h - side) ~/ 2, w, (h - side) ~/ 2]);
      }
    }
    return parts;
  }

  Future<void> add() async {
    final doc = widget.doc;
    if (pending || doc.busy) return;
    final page = doc.projection;
    if (page == null) return;
    setState(() {
      pending = true;
      error = null;
    });
    try {
      final [x, y, w, h] = coordinates.map((c) => int.tryParse(c.text)).toList();
      if (x == null ||
          y == null ||
          w == null ||
          h == null ||
          x < 0 ||
          y < 0 ||
          w <= 0 ||
          h <= 0 ||
          x + w > page['rect'][2] ||
          y + h > page['rect'][3]) {
        throw const FormatException('Position and size must fit inside the screen.');
      }
      final parts = partsFor(w, h);
      for (final part in parts) {
        final [left, top, partWidth, partHeight] = part['rect'] as List<int>;
        part['rect'] = [x + left, y + top, partWidth, partHeight];
        if (part['shape'] case final String shape) {
          part['bytes'] = await shapeArtwork(
            width: partWidth,
            height: partHeight,
            fill: part['fill'] as String,
            border: part['border'] as String,
            radius: part['radius'] as double,
            shape: shape,
          );
        }
      }
      if (!mounted || !identical(page, doc.projection)) return;
      await doc.placeElements(parts);
      if (!mounted) return;
      if (doc.error != null) {
        error = doc.error;
        return;
      }
      if (widget.onInserted case final VoidCallback onInserted) {
        onInserted();
      } else {
        suggestBounds(keepSize: true);
      }
    } catch (e) {
      error = e is FormatException ? e.message : e.toString();
    } finally {
      if (mounted) setState(() => pending = false);
    }
  }

  Widget previewPart(Json part, List<double> bounds) {
    if (part['shape'] is String) return CustomPaint(painter: _PlacedShape(part));
    final item = widget.doc.kitItem('sdk:${part['sdk']}');
    final templates = item?['nodes'] as List?;
    if (templates == null || templates.isEmpty) return const SizedBox.shrink();
    final template = templates.first as Json;
    final data = {...template['data'] as Json};
    if (template['type'] == 'Label') {
      final style = data['textStyle'] as Json;
      data['textStyle'] = {
        ...style,
        'colour': part['colour'],
        'font': {...style['font'] as Json, 'height': part['height'], 'style': 'Bold'},
      };
      if (part['text'] != null) data['text'] = part['text'];
    }
    final id = part['parameter'] as int?;
    return nodeFace(
      widget.doc,
      {
        ...template,
        'data': data,
        'name': part['name'],
        'previewParameter': id,
        if (id != null) 'hostPreview': widget.doc.parameterSettings(id),
      },
      bounds,
      1,
      '',
      sample: id == null,
    );
  }

  Widget preview(BuildContext context) => ListenableBuilder(
    listenable: previewFields,
    builder: (context, _) {
      final colors = Theme.of(context).colorScheme;
      final doc = widget.doc;
      final background = (doc.projection?['background'] as Json?)?['unfocussed'] as Json?;
      final boardColour = canvasPreviewColour(
        doc,
        background?['colour'],
        colors.surfaceContainerLowest,
      );
      final w = int.tryParse(width.text), h = int.tryParse(height.text);
      List<Json> parts = const [];
      if (w != null && h != null && w > 0 && h > 0 && w <= 4096 && h <= 4096) {
        try {
          parts = partsFor(w, h, preview: true);
        } on FormatException {
          // A partially typed field is not ready to render.
        }
      }
      return Semantics(
        label: 'Element preview',
        child: Container(
          height: 110,
          padding: const EdgeInsets.all(8),
          decoration: BoxDecoration(
            color: boardColour,
            border: Border.all(color: colors.outlineVariant),
            borderRadius: BorderRadius.circular(7),
          ),
          child: parts.isEmpty
              ? const Center(child: Text('Preview unavailable'))
              : FittedBox(
                  fit: BoxFit.scaleDown,
                  child: SizedBox(
                    width: w!.toDouble(),
                    height: h!.toDouble(),
                    child: Stack(
                      children: [
                        for (final part in parts)
                          Builder(
                            builder: (_) {
                              final bounds = (part['rect'] as List<int>)
                                  .map((v) => v.toDouble())
                                  .toList();
                              return Positioned(
                                left: bounds[0],
                                top: bounds[1],
                                width: bounds[2],
                                height: bounds[3],
                                child: previewPart(part, bounds),
                              );
                            },
                          ),
                      ],
                    ),
                  ),
                ),
        ),
      );
    },
  );

  static final _wholeNumber = TextInputFormatter.withFunction(
    (oldValue, newValue) => RegExp(r'^\d*$').hasMatch(newValue.text) ? newValue : oldValue,
  );

  Widget field(
    String label,
    TextEditingController c, {
    bool wholeNumber = false,
    bool decimal = false,
  }) => Padding(
    padding: const EdgeInsets.all(4),
    child: NumberSelection(
      controller: c,
      enabled: wholeNumber || decimal,
      child: TextField(
        controller: c,
        enabled: !pending,
        selectAllOnFocus: true,
        keyboardType: wholeNumber
            ? TextInputType.number
            : decimal
            ? const TextInputType.numberWithOptions(decimal: true)
            : TextInputType.text,
        inputFormatters: wholeNumber ? [_wholeNumber] : null,
        textInputAction: wholeNumber ? TextInputAction.next : null,
        onSubmitted: wholeNumber ? null : (_) => add(),
        decoration: InputDecoration(
          labelText: label,
          isDense: true,
          border: const OutlineInputBorder(),
        ),
      ),
    ),
  );
  Widget pair(Widget a, Widget b) => Row(
    children: [
      Expanded(child: a),
      Expanded(child: b),
    ],
  );
  @override
  Widget build(BuildContext context) => SingleChildScrollView(
    controller: widget.scrollController,
    padding: const EdgeInsets.all(12),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Row(
          children: [
            const Expanded(
              child: Text(
                'Place element',
                style: TextStyle(fontSize: 18, fontWeight: FontWeight.bold),
              ),
            ),
            TextButton(onPressed: pending ? null : widget.done, child: const Text('Properties')),
          ],
        ),
        Wrap(
          spacing: 4,
          children: [
            for (final k in [
              'Text',
              'Panel',
              'Field',
              'Dial',
              'Name',
              'Value',
              'Side',
              'Stack',
              'Menu',
              'Sine',
              'Power',
              'Routing',
            ])
              ChoiceChip(
                label: Text(k),
                selected: kind == k,
                showCheckmark: false,
                visualDensity: VisualDensity.compact,
                onSelected: pending
                    ? null
                    : (_) {
                        if (kind == k) return;
                        setState(() {
                          kind = k;
                          error = null;
                          title.text = k == 'Text' || k == 'Field' ? 'Label' : '';
                          suggestBounds();
                        });
                      },
              ),
          ],
        ),
        const SizedBox(height: 8),
        preview(context),
        const SizedBox(height: 8),
        if (MediaQuery.sizeOf(context).width < 600) ...[
          InkWell(
            borderRadius: BorderRadius.circular(8),
            onTap: () => setState(() => _positionExpanded = !_positionExpanded),
            child: Padding(
              padding: const EdgeInsets.symmetric(vertical: 6, horizontal: 4),
              child: Row(
                children: [
                  const Expanded(
                    child: Text(
                      'Position & size',
                      style: TextStyle(fontSize: 13, fontWeight: FontWeight.w600),
                    ),
                  ),
                  Text(
                    '${xPosition.text}, ${yPosition.text} · ${width.text}×${height.text}',
                    style: TextStyle(
                      fontSize: 12,
                      color: Theme.of(context).colorScheme.onSurfaceVariant,
                    ),
                  ),
                  const SizedBox(width: 4),
                  Icon(
                    _positionExpanded ? Icons.expand_less : Icons.expand_more,
                    size: 18,
                  ),
                ],
              ),
            ),
          ),
          if (_positionExpanded) ...[
            pair(field('X', xPosition, wholeNumber: true), field('Y', yPosition, wholeNumber: true)),
            pair(
              field('Width', width, wholeNumber: true),
              field('Height', height, wholeNumber: true),
            ),
          ],
        ] else ...[
          pair(field('X', xPosition, wholeNumber: true), field('Y', yPosition, wholeNumber: true)),
          pair(field('Width', width, wholeNumber: true), field('Height', height, wholeNumber: true)),
        ],
        if (staticLabel) field('Text', title),
        if (bound) field('Parameter number', parameter, wholeNumber: true),
        if (!artwork && kind != 'Dial' && kind != 'Menu')
          pair(field('Font size', size, decimal: true), field('Text colour', colour)),
        if (artwork || kind == 'Field') ...[
          pair(field('Fill', fill), field('Border', border)),
          field('Corner radius', radius, decimal: true),
        ],
        if (error != null)
          Text(error!, style: TextStyle(color: Theme.of(context).colorScheme.error)),
        FilledButton(
          onPressed: pending || widget.doc.busy ? null : add,
          child: const Text('Insert'),
        ),
      ],
    ),
  );
}

class _PlacedShape extends CustomPainter {
  const _PlacedShape(this.part);
  final Json part;

  @override
  void paint(Canvas canvas, Size size) => paintShapeArtwork(
    canvas,
    size,
    fill: part['fill'] as String,
    border: part['border'] as String,
    radius: part['radius'] as double,
    shape: part['shape'] as String,
  );

  @override
  bool shouldRepaint(_PlacedShape oldDelegate) => oldDelegate.part != part;
}
