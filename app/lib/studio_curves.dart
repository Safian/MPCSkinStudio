// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;

import 'package:flutter/foundation.dart' show listEquals;
import 'package:flutter/widgets.dart';

import 'core/bridge_types.dart';
import 'preview_state.dart';

/// Offline illustration of the DSP surface. Never included in TUI exports.
Widget? studioCurves(Json page, PreviewState preview) {
  final curve = studioCurveRegion(page, preview);
  if (curve == null) return null;
  final (:marker, :frame, :inputs) = curve;
  return SizedBox(
    width: 1280,
    height: 628,
    child: CustomPaint(painter: _Curve(marker, frame, inputs)),
  );
}

({String marker, Rect frame, List<double> inputs})? studioCurveRegion(
  Json page,
  PreviewState preview,
) {
  final graph = page['graph'];
  if (preview.overlay != null || graph is! Json || graph['inputs'] is! List) return null;
  final marker = graph['kind'];
  if (marker is! String ||
      !RegExp(r'^(env|osc|lfo[0-9]*|rnd[0-9]*|filter[12]|filternote|filtervelo)$')
          .hasMatch(marker)) {
    return null;
  }
  final ids = (graph['inputs'] as List).whereType<int>().toList();
  if (ids.length != (marker == 'env' ? 9 : 2)) return null;
  final inputs = [
    for (var i = 0; i < ids.length; i++)
      ids[i] < 0
          ? (marker == 'env' && i >= 4 && i <= 6 ? 0.5 : 0.0)
          : preview.value(ids[i]),
  ];
  final rect =
      graph['rect'] ??
      (page['nodes'] as List)
          .whereType<Json>()
          .where(
            (n) =>
                (n['name'] as String?)?.startsWith('Host Curve Frame ') == true &&
                preview.visible(n),
          )
          .firstOrNull?['rect'];
  if (rect is! List || rect.length != 4 || rect.any((v) => v is! num || !v.isFinite)) return null;
  final frame = Rect.fromLTWH(
    (rect[0] as num).toDouble(),
    (rect[1] as num).toDouble(),
    (rect[2] as num).toDouble(),
    (rect[3] as num).toDouble(),
  );
  if (frame.shortestSide <= 32) return null;
  return (marker: marker, frame: frame, inputs: inputs);
}

class _Curve extends CustomPainter {
  const _Curve(this.marker, this.frame, this.inputs);
  final String marker;
  final Rect frame;
  final List<double> inputs;

  @override
  bool shouldRepaint(_Curve oldDelegate) =>
      marker != oldDelegate.marker ||
      frame != oldDelegate.frame ||
      !listEquals(inputs, oldDelegate.inputs);

  @override
  void paint(Canvas canvas, Size size) {
    final env = marker.startsWith('env');
    final osc = marker.startsWith('osc');
    final lfo = marker.startsWith('lfo');
    final rnd = marker.startsWith('rnd');
    final mapping = marker == 'filternote' || marker == 'filtervelo';
    // The host images already contain axes. Anchor the plot inside those
    // printed ticks, including when a user resizes a frame on the canvas.
    Rect plot(double left, double top, double right, double bottom) => Rect.fromLTRB(
      frame.left + frame.width * left,
      frame.top + frame.height * top,
      frame.left + frame.width * right,
      frame.top + frame.height * bottom,
    );
    final rect = switch (marker) {
      'filternote' || 'filtervelo' => plot(.067, .08, .977, .91),
      'filter1' || 'filter2' => plot(.044, .08, .988, .91),
      _ when env => plot(.045, .085, .985, .925),
      _ when rnd => plot(.045, .09, .985, .92),
      _ when lfo => plot(.008, .08, .992, .92),
      _ => frame.deflate(14),
    };
    final color = switch (marker) {
      'filternote' => const Color(0xffb5dcf4),
      'filtervelo' => const Color(0xffffd477),
      _ when env => const Color(0xffffb37e),
      _ => const Color(0xff92edb1),
    };
    canvas.save();
    canvas.scale(size.width / 1280, size.height / 628);
    canvas.clipRect(frame);
    Offset point(double x, double y) =>
        Offset(rect.left + x * rect.width, rect.bottom - y * rect.height);
    final guide = Paint()..color = const Color(0x33dbcbae);
    if (osc || lfo) {
      for (var i = 1; i < 4; i++) {
        canvas.drawLine(point(i / 4, 0), point(i / 4, 1), guide);
        if (lfo || i == 2) canvas.drawLine(point(0, i / 4), point(1, i / 4), guide);
      }
    }
    final dots = <Offset>[];
    void cursor(double x, String text) {
      canvas.drawLine(point(x, 0), point(x, 1), Paint()..color = const Color(0xaaffb37e));
      final label = TextPainter(
        text: TextSpan(
          text: text,
          style: const TextStyle(color: Color(0xaaffdca6), fontSize: 12),
        ),
        textDirection: TextDirection.ltr,
      )..layout();
      label.paint(canvas, point(x, 1) + Offset(x > .5 ? -label.width - 6 : 6, 3));
      label.dispose();
    }

    late final double Function(double) curve;
    if (env) {
      double time(int i) => math.pow(inputs[i], 1 / .3).toDouble();
      final delay = time(7),
          attack = delay + time(0),
          hold = attack + time(8),
          decay = hold + time(1),
          sustain = inputs[2],
          release = time(3);
      final total = math.max(.00001, (decay + release) * 1.3);
      final off = total - release;
      double ramp(double t, double start, double end, int id) {
        final amount = inputs[id] * 40 - 20;
        final p = (t - start) / (end - start);
        return amount.abs() < .001 ? p : (math.exp(amount * p) - 1) / (math.exp(amount) - 1);
      }

      curve = (x) {
        final t = x * total;
        if (t < delay) return 0;
        if (t < attack) return ramp(t, delay, attack, 4);
        if (t < hold) return 1;
        if (t < decay) return 1 - (1 - sustain) * ramp(t, hold, decay, 5);
        if (t < off || release == 0) return sustain;
        return sustain * (1 - ramp(t, off, total, 6));
      };
      canvas.drawRect(
        Rect.fromPoints(point(decay / total, 1), point(off / total, 0)),
        Paint()..color = const Color(0x15ffb37e),
      );
      cursor(off / total, 'NOTE OFF');
      dots.addAll([
        point(attack / total, 1),
        point(decay / total, sustain),
        point(off / total, sustain),
      ]);
    } else if (osc || lfo) {
      final shape = (inputs.first * (osc ? 15 : 12)).round();
      final random = math.Random(8);
      final steps = lfo && shape == 8
          ? List.generate(8, (_) => random.nextDouble())
          : const <double>[];
      curve = (x) {
        final t = (x + inputs[1]) % 1;
        if (lfo) {
          final step = (8 * t).floor();
          return switch (shape) {
            1 => 1 - (2 * t - 1).abs(),
            2 => t,
            3 => 1 - t,
            4 => t < .5 ? 1.0 : 0.0,
            5 => t < .25 ? 1.0 : 0.0,
            6 => step / 7,
            7 => 1 - step / 7,
            8 => steps[step],
            9 => t * t,
            10 => (1 - t) * (1 - t),
            11 => math.sin(t * math.pi),
            _ => .5 - .47 * math.cos(t * 2 * math.pi),
          };
        }
        return switch (shape) {
          1 => t,
          2 => 1 - t,
          3 => 1 - (2 * t - 1).abs(),
          4 => t < .5 ? 1.0 : 0.0,
          _ => .5 + .47 * math.sin(t * 2 * math.pi),
        };
      };
      if (lfo) {
        cursor(0, 'START');
        for (var i = 0; i <= 2; i++) {
          dots.add(point(i / 2, curve(i / 2)));
        }
      }
    } else if (rnd) {
      final random = math.Random(int.tryParse(marker.substring(3)) ?? 1);
      // Smooth, repeatable Perlin-style preview rather than sample-and-hold.
      final steps = List.generate(5, (_) => .2 + .6 * random.nextDouble());
      curve = (x) {
        final index = math.min(3, (x * 4).floor());
        final u = x * 4 - index;
        return steps[index] + (steps[index + 1] - steps[index]) * u * u * (3 - 2 * u);
      };
    } else if (inputs.isNotEmpty) {
      final hz = 8 + 19992 * math.pow(inputs.first, 1 / .3);
      final cutoff = (math.log(hz / 20) / math.log(1000)).clamp(0.0, 1.0).toDouble();
      curve = (x) {
        final d = x - cutoff;
        // The printed dB scale runs from -48 to +24. A two-pole filter
        // reaches -3 dB at cutoff, before resonance is applied.
        final db =
            -10 * math.log(1 + math.pow(1000, 4 * d)) / math.ln10 +
            12 * inputs[1] * math.exp(-1200 * d * d);
        return ((db + 48) / 72).clamp(0.0, 1.0).toDouble();
      };
      dots.add(point(cutoff, curve(cutoff)));
    } else {
      curve = (x) => x;
      dots.addAll([point(0, 0), point(1, 1)]);
    }
    final line = Path();
    final count = rect.width.ceil().clamp(64, 1280);
    for (var i = 0; i <= count; i++) {
      final p = point(i / count, curve(i / count));
      if (i == 0) {
        line.moveTo(p.dx, p.dy);
      } else {
        line.lineTo(p.dx, p.dy);
      }
    }
    final baseline = osc || lfo || rnd ? rect.center.dy : rect.bottom;
    final fill = Path.from(line)
      ..lineTo(rect.right, baseline)
      ..lineTo(rect.left, baseline)
      ..close();
    if (!mapping && !rnd) {
      canvas.drawPath(
        fill,
        Paint()
          ..shader = LinearGradient(
            begin: Alignment.topCenter,
            end: Alignment.bottomCenter,
            colors: [color.withAlpha(56), color.withAlpha(6)],
          ).createShader(rect),
      );
    }
    final stroke = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = 1.6
      ..color = color;
    if (osc) {
      stroke.shader = LinearGradient(colors: [color, const Color(0xffffc450)]).createShader(rect);
    }
    canvas.drawPath(line, stroke);
    for (final p in dots) {
      canvas.drawCircle(p, 5, Paint()..color = const Color(0xff14111a));
      canvas.drawCircle(p, 5, stroke);
    }
    canvas.restore();
  }
}
