// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

import '../core/bridge_types.dart' show Json;
import '../core/skin_structure.dart' show fontHeightPerEm;

Color skinColor(Object? value, [Color fallback = Colors.transparent]) {
  final text = value?.toString() ?? '';
  if (text == '0') return Colors.transparent;
  final parsed = int.tryParse(text, radix: 16);
  return parsed != null && text.length == 8 ? Color(parsed) : fallback;
}

class MeterClip extends CustomClipper<Rect> {
  const MeterClip(this.value, this.direction);
  final double value;
  final String direction;
  @override
  Rect getClip(Size size) {
    final fraction = value.clamp(0.0, 1.0).toDouble();
    return switch (direction) {
      'Down' => Rect.fromLTWH(0, 0, size.width, size.height * fraction),
      'Right' => Rect.fromLTWH(0, 0, size.width * fraction, size.height),
      'Left' => Rect.fromLTWH(size.width * (1 - fraction), 0, size.width * fraction, size.height),
      'UpDown' => Rect.fromLTWH(
        0,
        size.height * (1 - fraction) / 2,
        size.width,
        size.height * fraction,
      ),
      'LeftRight' => Rect.fromLTWH(
        size.width * (1 - fraction) / 2,
        0,
        size.width * fraction,
        size.height,
      ),
      _ => Rect.fromLTWH(0, size.height * (1 - fraction), size.width, size.height * fraction),
    };
  }

  @override
  bool shouldReclip(MeterClip oldClipper) =>
      value != oldClipper.value || direction != oldClipper.direction;
}

/// Clips to the [from, to] fraction of a slider track (vertical tracks grow upward).
class SpanClip extends CustomClipper<Rect> {
  const SpanClip(this.from, this.to, this.vertical);
  final double from, to;
  final bool vertical;
  @override
  Rect getClip(Size size) {
    final a = from.clamp(0.0, 1.0).toDouble(), b = to.clamp(0.0, 1.0).toDouble();
    return vertical
        ? Rect.fromLTRB(0, size.height * (1 - b), size.width, size.height * (1 - a))
        : Rect.fromLTRB(size.width * a, 0, size.width * b, size.height);
  }

  @override
  bool shouldReclip(SpanClip old) => old.from != from || old.to != to || old.vertical != vertical;
}

/// The widgets the MPC draws without artwork (SDK ui-reference 6.2 generic knob, 6.7, 6.8, 6.13, 6.14, 6.16, 6.17, 6.19):
/// their documented shape and colour keys, at the given normalized value.
class HostWidgetPainter extends CustomPainter {
  HostWidgetPainter(
    this.kind,
    this.data,
    this.value,
    this.scale,
    this.caption,
    this.textColour,
    this.textHeight,
    this.colour,
  );
  final String kind;
  final Json data;
  final double value, scale, textHeight;
  final String? caption;
  final Color textColour;
  final Color Function(String key, [Color fallback]) colour;
  static const red = Color(0xffd31145), grey = Color(0xff6a6a6c), dark = Color(0xff2a2a2a);

  void _text(
    Canvas canvas,
    String text,
    Rect box, {
    double? height,
    Color? color,
    Alignment align = Alignment.center,
  }) {
    final font = data['textStyle']?['font'] as Json?;
    final em = height ?? (font == null ? textHeight : textHeight / fontHeightPerEm);
    final painter = TextPainter(
      text: TextSpan(
        text: text,
        style: TextStyle(
          fontSize: math.max(5.0, em * scale),
          color: color ?? textColour,
          fontFamily: font?['name'] as String?,
          fontWeight: font?['style'] == 'Bold' ? FontWeight.bold : FontWeight.normal,
        ),
      ),
      textDirection: TextDirection.ltr,
      maxLines: 1,
    )..layout();
    final fit = applyBoxFit(BoxFit.scaleDown, painter.size, box.size).destination;
    if (!fit.isEmpty) {
      final origin = align.inscribe(fit, box).topLeft;
      canvas.save();
      canvas.translate(origin.dx, origin.dy);
      canvas.scale(fit.width / painter.width);
      painter.paint(canvas, Offset.zero);
      canvas.restore();
    }
    painter.dispose();
  }

  void _arc(Canvas canvas, Rect box, double from, double to, Color color, double width) {
    // Angles are fractions of a turn relative to the top (SDK 6.17 arcMin/arcMax).
    canvas.drawArc(
      box,
      (from - 0.25) * 2 * math.pi,
      (to - from) * 2 * math.pi,
      false,
      Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = width
        ..strokeCap = StrokeCap.round
        ..color = color,
    );
  }

  @override
  void paint(Canvas canvas, Size size) {
    final all = Offset.zero & size;
    final line = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = math.max(1, 2 * scale);
    switch (kind) {
      case 'Knob' when data['knobType'] == 'ValueSlider':
        _text(canvas, caption ?? '', all);
      case 'Knob':
        final labelled = data['knobType'] == 'GenericLegacy';
        final area = labelled ? Rect.fromLTWH(0, 0, size.width, size.height * 0.78) : all;
        final side = math.min(area.width, area.height) * 0.8;
        final ring = Rect.fromCenter(center: area.center, width: side, height: side);
        final width = math.max(2.0, side * 0.09);
        _arc(canvas, ring, -0.375, 0.375, dark, width);
        final at = -0.375 + 0.75 * value;
        if (data['polarity'] == 'BiPolar') {
          _arc(canvas, ring, math.min(0, at), math.max(0, at), red, width);
        } else {
          _arc(canvas, ring, -0.375, at, red, width);
        }
        final angle = (at - 0.25) * 2 * math.pi;
        canvas.drawLine(
          ring.center,
          ring.center + Offset(math.cos(angle), math.sin(angle)) * side * 0.36,
          line
            ..color = Colors.white
            ..strokeWidth = math.max(1, side * 0.05),
        );
        if (labelled) {
          _text(
            canvas,
            caption ?? '',
            Rect.fromLTWH(0, size.height * 0.78, size.width, size.height * 0.22),
            height: 20,
            color: Colors.white,
          );
        }
      case 'HaloDisplay':
        final width = ((data['lineWidth'] as num?) ?? 5).toDouble() * scale;
        final on = value >= 1 ? colour('clipColour', red) : colour('lineColour', red);
        if (data['style'] == 'Circular') {
          final lo = ((data['arcMin'] as num?) ?? -0.67).toDouble() / 2,
              hi = ((data['arcMax'] as num?) ?? 0.67).toDouble() / 2;
          _arc(canvas, all.deflate(width), lo, lo + (hi - lo) * value, on, width);
        } else if (data['style'] == 'Vertical') {
          canvas.drawRect(
            Rect.fromLTRB(0, size.height * (1 - value), size.width, size.height),
            Paint()..color = on,
          );
        } else {
          canvas.drawRect(
            Rect.fromLTWH(0, 0, size.width * value, size.height),
            Paint()..color = on,
          );
        }
      case 'Separator':
        canvas.drawRect(all, Paint()..color = colour('colour', grey));
      case 'ComboBox':
        final justification = data['textStyle']?['justification']?.toString().toLowerCase() ?? '';
        final align = justification.contains('left')
            ? Alignment.centerLeft
            : justification.contains('right')
            ? Alignment.centerRight
            : Alignment.center;
        final inset = math.min(8 * scale, size.width / 8);
        _text(
          canvas,
          caption ?? '',
          Rect.fromLTWH(
            inset,
            0,
            math.max(1.0, size.width - size.height * .8 - inset),
            size.height,
          ),
          align: align,
        );
        final c = Offset(size.width - size.height / 2, size.height / 2), r = size.height * 0.16;
        canvas.drawPath(
          Path()
            ..moveTo(c.dx - r, c.dy - r / 2)
            ..lineTo(c.dx + r, c.dy - r / 2)
            ..lineTo(c.dx, c.dy + r)
            ..close(),
          Paint()..color = textColour,
        );
      case 'Envelope':
        canvas.drawRect(all, Paint()..color = colour('backgroundColour', const Color(0xff1e1d1e)));
        final header = data['envelopeStyle'] == 'WithHeader'
            ? math.min(size.height * 0.2, 36 * scale)
            : 0.0;
        if (header > 0) {
          _text(
            canvas,
            data['envelopeName']?.toString() ?? '',
            Rect.fromLTWH(8 * scale, 0, size.width, header),
            height: 20,
            color: Colors.white,
            align: Alignment.centerLeft,
          );
        }
        final plot = Rect.fromLTRB(
          10 * scale,
          header + 10 * scale,
          size.width - 10 * scale,
          size.height - 10 * scale,
        );
        final scaleLine = Paint()
          ..color = colour('scaleColour', const Color(0xff3a3a3a))
          ..strokeWidth = 1;
        for (var i = 0; i <= 4; i++) {
          canvas.drawLine(
            Offset(plot.left + plot.width * i / 4, plot.top),
            Offset(plot.left + plot.width * i / 4, plot.bottom),
            scaleLine,
          );
        }
        // A resting ADSR shape: the stage values come from four parameters the board does not simulate together.
        final points = [
          plot.bottomLeft,
          Offset(plot.left + plot.width * 0.18, plot.top),
          Offset(plot.left + plot.width * 0.42, plot.top + plot.height * 0.4),
          Offset(plot.left + plot.width * 0.72, plot.top + plot.height * 0.4),
          plot.bottomRight,
        ];
        final curve = Path()..moveTo(points.first.dx, points.first.dy);
        for (final p in points.skip(1)) {
          curve.lineTo(p.dx, p.dy);
        }
        canvas.drawPath(
          Path.from(curve)..close(),
          Paint()..color = colour('fillColour', const Color(0x40d31145)),
        );
        canvas.drawPath(
          curve,
          line
            ..color = colour('lineColour', red)
            ..strokeWidth = ((data['lineWidth'] as num?) ?? 3).toDouble() * scale,
        );
        final hw = ((data['handleWidth'] as num?) ?? 15).toDouble() * scale / 2;
        for (final p in points.sublist(1, 4)) {
          canvas.drawCircle(
            p,
            hw,
            Paint()..color = colour('handleFillColour', const Color(0xff1e1d1e)),
          );
          canvas.drawCircle(
            p,
            hw,
            line
              ..color = colour('handleLineColour', Colors.white)
              ..strokeWidth = ((data['handleLineWidth'] as num?) ?? 2).toDouble() * scale,
          );
        }
      case 'Plotter':
        canvas.drawRect(all, Paint()..color = colour('backgroundColour', const Color(0xff1e1d1e)));
        final trace = Path();
        for (var i = 0; i <= 48; i++) {
          final y =
              size.height * (0.5 - 0.35 * math.sin(i / 48 * 2 * math.pi) * (0.4 + 0.6 * value));
          i == 0 ? trace.moveTo(0, y) : trace.lineTo(size.width * i / 48, y);
        }
        canvas.drawPath(
          Path.from(trace)
            ..lineTo(size.width, size.height)
            ..lineTo(0, size.height)
            ..close(),
          Paint()..color = colour('fillColourStart', const Color(0x40d31145)),
        );
        canvas.drawPath(
          trace,
          line
            ..color = colour('lineColourStart', red)
            ..strokeWidth = ((data['lineWidth'] as num?) ?? 2).toDouble() * scale,
        );
      case 'XYPad':
        canvas.drawRect(all.deflate(0.5), line..color = grey);
        final puck = Offset(size.width * value, size.height * (1 - value));
        canvas.drawLine(Offset(puck.dx, 0), Offset(puck.dx, size.height), Paint()..color = dark);
        canvas.drawLine(Offset(0, puck.dy), Offset(size.width, puck.dy), Paint()..color = dark);
        canvas.drawCircle(puck, math.max(3, 12 * scale), Paint()..color = red);
      case 'Path':
        final tokens = (data['path']?.toString() ?? '').trim().split(RegExp(r'\s+'));
        final path = Path();
        double n(int i) => (i < tokens.length ? double.tryParse(tokens[i]) : null) ?? 0;
        for (var i = 0; i < tokens.length;) {
          switch (tokens[i]) {
            case 'm':
              path.moveTo(n(i + 1) * scale, n(i + 2) * scale);
              i += 3;
            case 'l':
              path.lineTo(n(i + 1) * scale, n(i + 2) * scale);
              i += 3;
            case 'q':
              path.quadraticBezierTo(
                n(i + 1) * scale,
                n(i + 2) * scale,
                n(i + 3) * scale,
                n(i + 4) * scale,
              );
              i += 5;
            case 'c':
              path.cubicTo(
                n(i + 1) * scale,
                n(i + 2) * scale,
                n(i + 3) * scale,
                n(i + 4) * scale,
                n(i + 5) * scale,
                n(i + 6) * scale,
              );
              i += 7;
            case 'z':
              path.close();
              i += 1;
            default:
              i += 1;
          }
        }
        if (data['drawPath'] != false) {
          canvas.drawPath(
            path,
            line
              ..color = colour(
                'colour',
                grey,
              ).withValues(alpha: ((data['opacity'] as num?) ?? 1).toDouble().clamp(0.0, 1.0)),
          );
        }
    }
  }

  @override
  bool shouldRepaint(HostWidgetPainter old) =>
      old.kind != kind ||
      old.data != data ||
      old.value != value ||
      old.scale != scale ||
      old.caption != caption;
}
