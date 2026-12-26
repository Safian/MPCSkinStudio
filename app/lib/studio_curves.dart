// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;

import 'package:flutter/foundation.dart' show listEquals;
import 'package:flutter/widgets.dart';

import 'core/bridge_types.dart';
import 'preview_state.dart';

/// Offline illustration of the DSP surface. Never included in TUI exports.
Widget? studioCurves(Json page, PreviewState preview) {
  final curve = _studioCurveData(page, preview);
  if (curve == null) return null;
  final (:marker, :frame, :inputs, :phaseBound) = curve;
  return SizedBox(
    width: 1280,
    height: 628,
    child: CustomPaint(painter: _Curve(marker, frame, inputs, phaseBound: phaseBound)),
  );
}

({String marker, Rect frame, List<double> inputs})? studioCurveRegion(
  Json page,
  PreviewState preview,
) {
  final curve = _studioCurveData(page, preview);
  if (curve == null) return null;
  return (marker: curve.marker, frame: curve.frame, inputs: curve.inputs);
}

({String marker, Rect frame, List<double> inputs, bool phaseBound})? _studioCurveData(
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
  return (
    marker: marker,
    frame: frame,
    inputs: inputs,
    phaseBound: ids.length > 1 && ids[1] >= 0,
  );
}

/// Shared DAHDSR segment geometry matching `shell-mpc/ui/env_graph.h` and `core/src/env_display.cpp`.
class EnvSegments {
  const EnvSegments({
    required this.x,
    required this.cu,
    required this.sustain,
    required this.totalMs,
    required this.curveA,
    required this.curveD,
    required this.curveR,
  });

  /// Plot x coordinates `[x0..x6]` for delay, attack, hold, decay, sustain, release.
  final List<double> x;

  /// Cumulative durations in ms at `[0..6]` (sustain has zero duration on the time ruler).
  final List<double> cu;
  final double sustain;
  final double totalMs;
  final double curveA;
  final double curveD;
  final double curveR;

  double xAtMs(double ms) {
    if (ms <= 0) return x[0];
    if (ms >= cu[6]) return x[6];
    const from = [0, 1, 2, 3, 5];
    for (var k = 0; k < 5; k++) {
      final a = from[k];
      final b = k == 4 ? 6 : k + 1;
      if (ms <= cu[b] + 1e-9 || k == 4) {
        final span = cu[b] - cu[a];
        return span > 1e-12
            ? x[a] + (x[b] - x[a]) * ((ms - cu[a]) / span).clamp(0.0, 1.0)
            : x[b];
      }
    }
    return x[6];
  }
}

double envPowerShape(double p, double power) =>
    power.abs() < 1e-4 ? p : (math.exp(power * p) - 1) / (math.exp(power) - 1);

EnvSegments computeEnvSegments(
  Rect plot, {
  required double delayMs,
  required double attackMs,
  required double holdMs,
  required double decayMs,
  required double sustain,
  required double releaseMs,
  double curveA = 0.0,
  double curveD = -3.0,
  double curveR = -3.0,
  double minStageW = 14.0,
}) {
  final u = [
    delayMs > 0 ? delayMs : 0.0,
    attackMs > 0 ? attackMs : 0.0,
    holdMs > 0 ? holdMs : 0.0,
    decayMs > 0 ? decayMs : 0.0,
    releaseMs > 0 ? releaseMs : 0.0,
  ];
  final timed = u[0] + u[1] + u[2] + u[3] + u[4];
  final sustainMs = math.max(100.0, timed * 0.25);
  final totalMs = timed + sustainMs;
  final sustainWidth = timed > 0 ? plot.width / 5.0 : plot.width;
  final availW = math.max(0.0, plot.width - sustainWidth);
  final w = List<double>.filled(5, 0.0);
  final nonZero = u.where((v) => v > 0).length;
  if (nonZero > 0 && availW > 0) {
    if (nonZero * minStageW >= availW) {
      for (var i = 0; i < 5; i++) {
        w[i] = u[i] > 0 ? availW / nonZero : 0.0;
      }
    } else {
      var lo = 0.0;
      var hi = availW / timed;
      for (var it = 0; it < 60; it++) {
        final mid = 0.5 * (lo + hi);
        var sum = 0.0;
        for (var i = 0; i < 5; i++) {
          if (u[i] > 0) sum += math.max(minStageW, u[i] * mid);
        }
        if (sum < availW) {
          lo = mid;
        } else {
          hi = mid;
        }
      }
      for (var i = 0; i < 5; i++) {
        w[i] = u[i] > 0 ? math.max(minStageW, u[i] * hi) : 0.0;
      }
    }
  }
  final x0 = plot.left;
  final x1 = x0 + w[0];
  final x2 = x1 + w[1];
  final x3 = x2 + w[2];
  final x4 = x3 + w[3];
  final x5 = x4 + sustainWidth;
  final x6 = x5 + w[4];
  final cu0 = 0.0;
  final cu1 = u[0];
  final cu2 = cu1 + u[1];
  final cu3 = cu2 + u[2];
  final cu4 = cu3 + u[3];
  final cu5 = cu4;
  final cu6 = cu4 + u[4];
  return EnvSegments(
    x: [x0, x1, x2, x3, x4, x5, x6],
    cu: [cu0, cu1, cu2, cu3, cu4, cu5, cu6],
    sustain: sustain.clamp(0.0, 1.0).toDouble(),
    totalMs: totalMs,
    curveA: curveA,
    curveD: curveD,
    curveR: curveR,
  );
}

({Path line, Path fill}) buildEnvPaths(Rect plot, EnvSegments seg, {int stepsPerSegment = 64}) {
  final top = plot.top;
  final bottom = plot.bottom;
  final sustainY = bottom - seg.sustain * plot.height;
  final line = Path()..moveTo(seg.x[0], bottom);
  if (seg.x[1] > seg.x[0]) {
    line.lineTo(seg.x[1], bottom);
  }
  if (seg.x[2] > seg.x[1]) {
    for (var i = 1; i <= stepsPerSegment; i++) {
      final p = i / stepsPerSegment;
      final y = bottom - envPowerShape(p, -seg.curveA) * plot.height;
      line.lineTo(seg.x[1] + p * (seg.x[2] - seg.x[1]), y);
    }
  } else {
    line.lineTo(seg.x[2], top);
  }
  if (seg.x[3] > seg.x[2]) {
    line.lineTo(seg.x[3], top);
  }
  if (seg.x[4] > seg.x[3]) {
    for (var i = 1; i <= stepsPerSegment; i++) {
      final p = i / stepsPerSegment;
      final y = top + envPowerShape(p, seg.curveD) * (sustainY - top);
      line.lineTo(seg.x[3] + p * (seg.x[4] - seg.x[3]), y);
    }
  } else {
    line.lineTo(seg.x[4], sustainY);
  }
  line.lineTo(seg.x[5], sustainY);
  if (seg.x[6] > seg.x[5]) {
    for (var i = 1; i <= stepsPerSegment; i++) {
      final p = i / stepsPerSegment;
      final y = sustainY + envPowerShape(p, seg.curveR) * (bottom - sustainY);
      line.lineTo(seg.x[5] + p * (seg.x[6] - seg.x[5]), y);
    }
  }
  final fill = Path.from(line)
    ..lineTo(seg.x[6], bottom)
    ..lineTo(seg.x[0], bottom)
    ..close();
  return (line: line, fill: fill);
}

class _Curve extends CustomPainter {
  const _Curve(this.marker, this.frame, this.inputs, {this.phaseBound = false});
  final String marker;
  final Rect frame;
  final List<double> inputs;
  final bool phaseBound;

  @override
  bool shouldRepaint(_Curve oldDelegate) =>
      marker != oldDelegate.marker ||
      frame != oldDelegate.frame ||
      phaseBound != oldDelegate.phaseBound ||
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
    Path? envLine;
    Path? envFill;
    if (env) {
      double timeMs(int i, double maxMs, double skew) =>
          inputs[i] <= 0 ? 0.0 : maxMs * math.pow(inputs[i], 1 / skew).toDouble();
      final delayMs = timeMs(7, 4000, 0.4);
      final attackMs = timeMs(0, 10000, 0.3);
      final holdMs = timeMs(8, 4000, 0.4);
      final decayMs = timeMs(1, 10000, 0.3);
      final sustain = inputs[2].clamp(0.0, 1.0).toDouble();
      final releaseMs = timeMs(3, 10000, 0.3);
      final seg = computeEnvSegments(
        rect,
        delayMs: delayMs,
        attackMs: attackMs,
        holdMs: holdMs,
        decayMs: decayMs,
        sustain: sustain,
        releaseMs: releaseMs,
        curveA: inputs[4] * 40 - 20,
        curveD: inputs[5] * 40 - 20,
        curveR: inputs[6] * 40 - 20,
      );
      final paths = buildEnvPaths(rect, seg);
      envLine = paths.line;
      envFill = paths.fill;
      curve = (x) => sustain;
      canvas.drawRect(
        Rect.fromLTRB(seg.x[4], rect.top, seg.x[5], rect.bottom),
        Paint()..color = const Color(0x15ffb37e),
      );
      final offNorm = rect.width > 0 ? ((seg.x[5] - rect.left) / rect.width).clamp(0.0, 1.0) : 1.0;
      cursor(offNorm, 'NOTE OFF');
      final sustainY = rect.bottom - sustain * rect.height;
      if (delayMs > 0) dots.add(Offset(seg.x[1], rect.bottom));
      dots.add(Offset(seg.x[2], rect.top));
      if (holdMs > 0) dots.add(Offset(seg.x[3], rect.top));
      dots.add(Offset(seg.x[4], sustainY));
      dots.add(Offset(seg.x[5], sustainY));
      if (releaseMs > 0) dots.add(Offset(seg.x[6], rect.bottom));
    } else if (osc || lfo) {
      final shape = (inputs.first * (osc ? 15 : 12)).round();
      final random = math.Random(8);
      final steps = lfo && shape == 8
          ? List.generate(8, (_) => random.nextDouble())
          : const <double>[];
      curve = (x) {
        final t = lfo ? x : (x + inputs[1]) % 1;
        if (lfo) {
          final step = (8 * t).floor().clamp(0, 7);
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
        final phase = phaseBound ? inputs[1].clamp(0.0, 1.0).toDouble() : 0.0;
        if (phaseBound) {
          cursor(phase, 'START');
          dots.add(point(phase, curve(phase)));
        }
        for (var i = 0; i <= 2; i++) {
          final x = i / 2;
          if (!phaseBound || (x - phase).abs() > 0.02) {
            dots.add(point(x, curve(x)));
          }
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
    late final Path line;
    late final Path fill;
    if (envLine != null && envFill != null) {
      line = envLine;
      fill = envFill;
    } else {
      line = Path();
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
      fill = Path.from(line)
        ..lineTo(rect.right, baseline)
        ..lineTo(rect.left, baseline)
        ..close();
    }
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
