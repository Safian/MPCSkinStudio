// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:material_ui/material_ui.dart';

import 'document.dart';
import 'tool_bridge.dart';

/// One reusable 96 x 3936 strip per finish. A centre frame is essential
/// for pan and other bipolar controls. Keep within a 4096 px texture.
const _frames = 41;
const _side = 96;

enum _Finish { brass, centred, muted }

class MetalDialPanel extends StatefulWidget {
  const MetalDialPanel({super.key, required this.doc, required this.node});
  final StudioDocument doc;
  final Json node;

  @override
  State<MetalDialPanel> createState() => _MetalDialPanelState();
}

class _MetalDialPanelState extends State<MetalDialPanel> {
  bool pending = false;
  bool get available {
    final doc = widget.doc;
    final n = widget.node;
    return !doc.livePreview &&
        !doc.generic &&
        !doc.binding.reference &&
        !doc.busy &&
        !doc.lockedLayers.contains(n['id']) &&
        !doc.lockedLayers.contains("root/${n['topIndex']}") &&
        doc.selectedIds.length == 1 &&
        identical(n, doc.selected) &&
        (n['editable'] == true || n['definitionEditable'] == true);
  }

  Future<void> apply(_Finish finish) async {
    if (!available || pending) return;
    final doc = widget.doc;
    final node = widget.node;
    setState(() => pending = true);
    try {
      final bytes = await _strip(finish);
      if (!mounted || !identical(node, widget.node) || !available) return;
      await doc.editProperty(node, {'op': 'setDialStrip', 'frames': _frames, 'bytes': bytes});
    } catch (e) {
      if (mounted) doc.reportError(e);
    } finally {
      if (mounted) setState(() => pending = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    final data = widget.node['data'] as Json?;
    if (widget.node['type'] != 'Knob' ||
        !const {'GenericNoLabel', 'FilmStrip'}.contains(data?['knobType'])) {
      return const SizedBox.shrink();
    }
    return Padding(
      padding: const EdgeInsets.symmetric(vertical: 8),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          const Text('Metal dial', style: TextStyle(fontWeight: FontWeight.w600)),
          const SizedBox(height: 6),
          Row(
            children: [
              for (final finish in _Finish.values)
                Expanded(
                  child: TextButton(
                    onPressed: pending || !available ? null : () => apply(finish),
                    style: TextButton.styleFrom(padding: const EdgeInsets.symmetric(vertical: 6)),
                    child: Column(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        CustomPaint(size: const Size.square(44), painter: _DialPreview(finish)),
                        Text(const ['Brass', 'Bipolar', 'Muted'][finish.index]),
                      ],
                    ),
                  ),
                ),
            ],
          ),
          if (pending) const LinearProgressIndicator(),
        ],
      ),
    );
  }
}

class _DialPreview extends CustomPainter {
  const _DialPreview(this.finish);
  final _Finish finish;
  @override
  void paint(Canvas canvas, Size size) {
    canvas.save();
    canvas.scale(size.width / _side, size.height / _side);
    _frame(canvas, finish, .72);
    canvas.restore();
  }

  @override
  bool shouldRepaint(_DialPreview oldDelegate) => oldDelegate.finish != finish;
}

Future<Uint8List> _strip(_Finish finish) async {
  final recorder = ui.PictureRecorder();
  final canvas = Canvas(recorder);
  for (var i = 0; i < _frames; i++) {
    canvas.save();
    canvas.translate(0, i * _side.toDouble());
    _frame(canvas, finish, i / (_frames - 1));
    canvas.restore();
  }
  final picture = recorder.endRecording();
  try {
    final image = await picture.toImage(_side, _side * _frames);
    try {
      final png = await image.toByteData(format: ui.ImageByteFormat.png);
      if (png == null) throw StateError('Unable to render the dial.');
      return Uint8List.sublistView(png);
    } finally {
      image.dispose();
    }
  } finally {
    picture.dispose();
  }
}

void _frame(Canvas canvas, _Finish finish, double fraction) {
  const centre = Offset(48, 48);
  const start = math.pi * .75;
  const span = math.pi * 1.5;
  final muted = finish == _Finish.muted;
  final angle = start + span * fraction;
  final anchor = finish == _Finish.centred ? .5 : 0.0;
  final ring = Rect.fromCircle(center: centre, radius: 41);
  final arc = Paint()
    ..style = PaintingStyle.stroke
    ..strokeWidth = 6.4
    ..strokeCap = StrokeCap.round
    ..color = muted ? const Color(0xff544e49) : const Color(0xff514639);
  canvas.drawArc(ring, start, span, false, arc);
  if (fraction != anchor) {
    if (muted) {
      arc.color = const Color(0xff868380);
    } else {
      arc.shader = ui.Gradient.linear(
        const Offset(48, 79),
        const Offset(48, 10),
        const [Color(0xff75e4aa), Color(0xfff9cd54), Color(0xffff9d19)],
        const [0, .56, 1],
      );
    }
    canvas.drawArc(ring, start + anchor * span, (fraction - anchor) * span, false, arc);
  }
  final dark = muted ? const Color(0xff333336) : const Color(0xff574638);
  final light = muted ? const Color(0xff79797c) : const Color(0xffd5c1a2);
  final mid = muted ? const Color(0xff545356) : const Color(0xff877563);
  canvas.drawCircle(centre, 33, Paint()..color = const Color(0x70000000));
  canvas.drawCircle(
    centre,
    31,
    Paint()
      ..shader = ui.Gradient.linear(
        const Offset(30, 21),
        const Offset(67, 75),
        [light, mid, light],
        const [0, .53, 1],
      ),
  );
  canvas.drawCircle(
    centre,
    28.5,
    Paint()
      ..shader = ui.Gradient.sweep(
        centre,
        [mid, dark, light, mid, dark, light, mid, dark, light, mid],
        const [0, .12, .25, .35, .39, .51, .64, .72, .89, 1],
      ),
  );
  final axis = Offset(math.cos(angle), math.sin(angle));
  final ink = muted ? const Color(0xff9a9998) : const Color(0xffffeed2);
  canvas.drawLine(
    centre + axis * 10,
    centre + axis * 26,
    Paint()
      ..strokeWidth = 2.2
      ..color = ink.withAlpha(160),
  );
  canvas.drawCircle(centre + axis * 41, 6.7, Paint()..color = ink);
}
