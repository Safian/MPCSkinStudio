// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;

import 'package:flutter/widgets.dart';

import 'preview_state.dart';
import 'studio_curves.dart';
import 'tool_bridge.dart';

bool hasPlayDisplay(Json page) => page['graph'] is Json && page['graph']['kind'] == 'play';

Map<String, Rect> playGraphRects(bool compact) {
  final sideHeight = compact ? 288.0 : 328.0;
  return {
    'osc': Rect.fromLTWH(14, 74, 408, sideHeight),
    'env': const Rect.fromLTWH(446, 74, 388, 328),
    'lfo': Rect.fromLTWH(864, 74, 396, sideHeight),
  };
}

/// Offline counterpart of shell-mpc/overlay/play_view.h. This is a preview
/// plane, never an exported bitmap, source of audio or live playback cursor.
Widget? playDisplay(Json page, PreviewState preview) {
  if (!hasPlayDisplay(page)) return studioCurves(page, preview);
  final graph = page['graph'] as Json;
  if (graph['inputs'] is! List) return null;
  final ids = (graph['inputs'] as List).whereType<int>().toList();
  if (ids.length != 6) return null;
  final ranges = page['graphRanges'] as Map?;
  double time(int id) {
    if (id < 0) return 0;
    final host = ranges?[id];
    final range = preview.reading(id) != null ? host : preview.settings[id] ?? host;
    final norm = preview.value(id).clamp(0.0, 1.0);
    if (range == null || (range.min == 0 && range.max == 1 && range.skew == 1)) {
      return 10000.0 * math.pow(norm, 1 / 0.3).toDouble();
    }
    return (range.min + (range.max - range.min) * math.pow(norm, 1 / range.skew)).toDouble();
  }

  return SizedBox(
    width: 1280,
    height: 628,
    child: CustomPaint(
      painter: _PlayDisplay(
        time(ids[0]),
        time(ids[1]),
        preview.value(ids[2]),
        time(ids[3]),
        (preview.value(ids[4]) * 12).round(),
        (preview.value(ids[5]) * 15).round(),
        graph['compact'] == true,
      ),
    ),
  );
}

class _PlayDisplay extends CustomPainter {
  const _PlayDisplay(
    this.attack,
    this.decay,
    this.sustain,
    this.release,
    this.shape,
    this.wave,
    this.compact,
  );
  final bool compact;
  final double attack, decay, sustain, release;
  final int shape, wave;

  Paint _stroke(int color, [double width = 1]) => Paint()
    ..color = Color(color)
    ..style = PaintingStyle.stroke
    ..strokeWidth = width;

  @override
  void paint(Canvas canvas, Size size) {
    canvas.save();
    canvas.scale(size.width / 1280, size.height / 628);
    final sideHeight = compact ? 288.0 : 328.0;
    for (final panel in playGraphRects(compact).values) {
      final border = RRect.fromRectAndRadius(panel.deflate(0.5), const Radius.circular(14));
      final fill = Paint()..color = const Color(0xff191610);
      if (panel.left == 864) {
        fill.shader = const LinearGradient(
          begin: Alignment.topCenter,
          end: Alignment.bottomCenter,
          colors: [Color(0xff211b14), Color(0xff100f0e)],
          stops: [0.35, 0.7],
        ).createShader(panel);
      }
      canvas.drawRRect(border, fill);
      canvas.drawRRect(border, _stroke(0xff79684f));
    }
    _cycle(canvas, Rect.fromLTRB(28, 84, 408, sideHeight + 54), true);
    _envelope(canvas);
    _cycle(canvas, Rect.fromLTRB(878, 84, 1246, sideHeight + 54), false);
    canvas.restore();
  }

  // Wavetable content, custom shapes and random LFO data are not available
  // offline. Use the representative sine cycle for those signals.
  double _lfo(double t) => switch (shape) {
    1 => 1 - 4 * (t - 0.5).abs(),
    2 => 2 * t - 1,
    3 => 1 - 2 * t,
    4 => t < 0.5 ? 1 : -1,
    5 => t < 0.25 ? 1 : -1,
    6 => 2 * (t * 8).floor().clamp(0, 7) / 7 - 1,
    7 => 1 - 2 * (t * 8).floor().clamp(0, 7) / 7,
    9 => 2 * t * t - 1,
    10 => 2 * (1 - t) * (1 - t) - 1,
    11 => 2 * math.sin(t * math.pi) - 1,
    _ => -math.cos(2 * math.pi * t),
  };

  void _cycle(Canvas c, Rect r, bool osc) {
    final y = r.center.dy;
    final grid = _stroke(0xff5b4d40, 0.85);
    for (var i = osc ? 1 : 0; i < 4; i++) {
      final x = r.left + r.width * i / 4;
      c.drawLine(Offset(x, r.top), Offset(x, r.bottom), grid);
    }
    c.drawLine(Offset(r.left, y), Offset(r.right, y), grid);
    final line = Path();
    for (var i = 0; i <= 380; i++) {
      final t = i / 380;
      final v = !osc
          ? _lfo(t)
          : switch (wave) {
              1 => 2 * t - 1,
              2 => t < .5 ? 1.0 : -1.0,
              3 => 1 - 4 * (t - .5).abs(),
              4 => t < .25 ? 1.0 : -1.0,
              14 => 1 - 2 * t,
              _ => math.sin(2 * math.pi * t),
            };
      final x = r.left + t * r.width, py = y - v * (osc ? 132 : 134) * (r.height / 298);
      if (i == 0) {
        line.moveTo(x, py);
      } else {
        line.lineTo(x, py);
      }
    }
    final area = Path.from(line)
      ..lineTo(r.right, y)
      ..lineTo(r.left, y)
      ..close();
    if (osc) {
      c.drawPath(area, Paint()..color = const Color(0x454e8460));
      c.drawPath(
        line,
        _stroke(0x884adea2, 2)..maskFilter = const MaskFilter.blur(BlurStyle.normal, 6),
      );
      c.drawPath(
        line,
        _stroke(0xffffffff, 1.3)
          ..shader = const LinearGradient(
            colors: [Color(0xffdcffed), Color(0xff98e9ac), Color(0xffffb732)],
          ).createShader(r),
      );
    } else {
      c.drawPath(
        area,
        Paint()
          ..shader = const LinearGradient(
            begin: Alignment.topCenter,
            end: Alignment.center,
            colors: [Color(0x405e886c), Color(0x005e886c)],
          ).createShader(r),
      );
      c.drawPath(line, _stroke(0xff92edb1, 1.45));
    }
  }

  void _envelope(Canvas c) {
    const plot = Rect.fromLTRB(460, 84, 820, 382);
    const bottom = 382.0;
    final timed = attack + decay + release;
    final hold = math.max(100.0, timed * 0.25);
    final total = timed + hold;
    // Keep even short attack segments visible, as in core/src/env_display.cpp.
    double weight(double ms) => ms == 0 ? 0 : math.max(0.015, ms / total);
    final scale = plot.width / (weight(attack) + weight(decay) + hold / total + weight(release));
    final peak = plot.left + scale * weight(attack);
    final start = peak + scale * weight(decay);
    final off = start + scale * hold / total;
    final level = bottom - sustain * plot.height;
    void caption(String text, double x, double y) {
      final p = TextPainter(
        text: TextSpan(
          text: text,
          style: const TextStyle(color: Color(0xffae997c), fontSize: 10),
        ),
        textDirection: TextDirection.ltr,
      )..layout();
      p.paint(c, Offset(x - p.width / 2, y));
      p.dispose();
    }

    final grid = _stroke(0xff393025);
    for (final y in [plot.top, plot.center.dy, bottom]) {
      c.drawLine(Offset(plot.left, y), Offset(plot.right, y), grid);
    }
    final interval = total > 5000
        ? 5000
        : total > 2000
        ? 1000
        : total > 500
        ? 500
        : 100;
    for (var i = 1; i < 10 && i * interval < total; i++) {
      final ms = interval * i;
      final x = plot.left + plot.width * ms / total;
      c.drawLine(Offset(x, plot.top), Offset(x, bottom), grid);
      caption(ms % 1000 == 0 ? '${ms ~/ 1000} s' : '$ms ms', x, bottom + 3);
    }
    c.drawRect(
      Rect.fromLTRB(start, plot.top, off, bottom),
      Paint()..color = const Color(0x30765143),
    );
    c.drawLine(Offset(off, plot.top), Offset(off, bottom), _stroke(0xffa57252));
    caption('NOTE OFF', off - 30, plot.top + 2);
    caption('SUSTAIN', start + 35, math.max(plot.top + 17, level - 16));
    final curve = Path()
      ..moveTo(plot.left, bottom)
      ..lineTo(peak, plot.top);
    void segment(double left, double right, double y1, double y2) {
      for (var i = 1; i <= 96; i++) {
        final t = i / 96;
        final power = (1 - math.exp(-3 * t)) / (1 - math.exp(-3));
        curve.lineTo(left + t * (right - left), y1 + power * (y2 - y1));
      }
    }

    segment(peak, start, plot.top, level);
    curve.lineTo(off, level);
    segment(off, plot.right, level, bottom);
    c.drawPath(
      Path.from(curve)..close(),
      Paint()
        ..shader = const LinearGradient(
          begin: Alignment.topCenter,
          end: Alignment.bottomCenter,
          colors: [Color(0x40f2b58b), Color(0x00f2b58b)],
        ).createShader(plot),
    );
    c.drawPath(curve, _stroke(0xffffb37e, 1.5));
    for (final p in [
      plot.bottomLeft,
      Offset(peak, plot.top),
      Offset(start, level),
      plot.bottomRight,
    ]) {
      c.drawCircle(p, 6, Paint()..color = const Color(0xff100c09));
      c.drawCircle(p, 6, _stroke(0xffffad74, 1.6));
    }
  }

  @override
  bool shouldRepaint(_PlayDisplay old) =>
      attack != old.attack ||
      decay != old.decay ||
      sustain != old.sustain ||
      release != old.release ||
      shape != old.shape ||
      wave != old.wave ||
      compact != old.compact;
}
