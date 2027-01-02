// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter/painting.dart';

/// The layers of every signal curve, back to front, as the SynthyBoy displays draw them
/// (shell-mpc/ui/display.h): the fill, a soft bloom of the line, the crisp line.
///
/// The fill is [fillColor] when given, otherwise a gradient of [color] that is faintest at [baseline]
/// (the bottom of [plot] by default). [shader] colours the line and its bloom.
void paintSignalCurve(
  Canvas canvas,
  Path line,
  Rect plot, {
  required Color color,
  Path? fill,
  Color? fillColor,
  double? baseline,
  Shader? shader,
  double width = 1.6,
  double glow = 0.45,
}) {
  if (fill != null) {
    final paint = Paint();
    if (fillColor != null) {
      paint.color = fillColor;
    } else {
      final strong = color.withAlpha(64), faint = color.withAlpha(6);
      final zero = baseline == null || plot.height <= 0
          ? 1.0
          : ((baseline - plot.top) / plot.height).clamp(0.0, 1.0);
      paint.shader = LinearGradient(
        begin: Alignment.topCenter,
        end: Alignment.bottomCenter,
        colors: [strong, faint, if (zero < 1) strong],
        stops: [0, zero, if (zero < 1) 1],
      ).createShader(plot);
    }
    canvas.drawPath(fill, paint);
  }
  Paint stroke(double strokeWidth, double alpha) => Paint()
    ..style = PaintingStyle.stroke
    ..strokeWidth = strokeWidth
    ..strokeJoin = StrokeJoin.round
    ..color = color.withValues(alpha: alpha)
    ..shader = shader;
  if (glow > 0) {
    canvas.drawPath(
      line,
      stroke(width * 3, glow)..maskFilter = MaskFilter.blur(BlurStyle.normal, width * 2.4),
    );
  }
  canvas.drawPath(line, stroke(width, 1));
}

/// A point on a curve: two rings of halo around a [core] dot with an outline.
void paintSignalNode(
  Canvas canvas,
  Offset centre, {
  required Color color,
  required Color core,
  double radius = 5,
}) {
  canvas.drawCircle(centre, radius * 2.4, Paint()..color = color.withValues(alpha: 0.12));
  canvas.drawCircle(centre, radius * 1.45, Paint()..color = color.withValues(alpha: 0.3));
  canvas.drawCircle(centre, radius, Paint()..color = core);
  canvas.drawCircle(
    centre,
    radius,
    Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = 1.6
      ..color = color,
  );
}
