// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui';

/// Render a static image at native artboard resolution, including transparent
/// corners. The same PNG can be used by the editor and an MPC Image control.
Future<Uint8List> shapeArtwork({
  required int width,
  required int height,
  required String fill,
  required String border,
  required double radius,
  required String shape,
}) async {
  if (width <= 0 ||
      height <= 0 ||
      width > 4096 ||
      height > 4096 ||
      !radius.isFinite ||
      radius < 0) {
    throw ArgumentError('Invalid shape dimensions or corner radius.');
  }
  if (!const {'Panel', 'Sine', 'Power', 'Routing'}.contains(shape)) {
    throw ArgumentError.value(shape, 'shape');
  }
  final recorder = PictureRecorder();
  final size = Size(width.toDouble(), height.toDouble());
  final canvas = Canvas(recorder, Offset.zero & size);
  paintShapeArtwork(canvas, size, fill: fill, border: border, radius: radius, shape: shape);
  final picture = recorder.endRecording();
  try {
    final image = await picture.toImage(width, height);
    try {
      final data = await image.toByteData(format: ImageByteFormat.png);
      if (data == null) throw StateError('Unable to encode shape artwork.');
      return data.buffer.asUint8List(data.offsetInBytes, data.lengthInBytes);
    } finally {
      image.dispose();
    }
  } finally {
    picture.dispose();
  }
}

void paintShapeArtwork(
  Canvas canvas,
  Size size, {
  required String fill,
  required String border,
  required double radius,
  required String shape,
}) {
  final background = _colour(fill);
  final outline = _colour(border);
  final w = size.width, h = size.height;
  final rect = Rect.fromLTWH(0, 0, w, h);
  final corner = math.min(radius, rect.shortestSide / 2);
  final surface = RRect.fromRectAndRadius(rect, Radius.circular(corner));
  canvas.drawRRect(surface, Paint()..color = background);
  if (shape != 'Panel') {
    canvas.save();
    canvas.clipRRect(surface);
    if (shape == 'Sine') {
      canvas.scale(w / 684, h / 330);
      _sine(canvas);
    } else {
      final scale = rect.shortestSide / (shape == 'Power' ? 40 : 56);
      canvas.translate(w / 2, h / 2);
      canvas.scale(scale);
      if (shape == 'Power') {
        _power(canvas);
      } else {
        _routing(canvas);
      }
    }
    canvas.restore();
  }
  if (outline.a > 0) {
    if (rect.shortestSide <= 1) {
      canvas.drawRRect(surface, Paint()..color = outline);
    } else {
      canvas.drawRRect(surface.deflate(.5), _stroke(outline, 1));
    }
  }
}

Color _colour(String value) {
  final hex = value.trim().replaceFirst(RegExp('^#'), '');
  if (hex == '0') return const Color(0x00000000);
  if (!RegExp(r'^[0-9a-fA-F]{8}$').hasMatch(hex)) {
    throw const FormatException('Expected an eight-digit ARGB colour.');
  }
  return Color(int.parse(hex, radix: 16));
}

Paint _stroke(Color colour, double width) => Paint()
  ..style = PaintingStyle.stroke
  ..strokeWidth = width
  ..strokeCap = StrokeCap.round
  ..color = colour;

void _sine(Canvas canvas, [String name = 'sine']) {
  const left = 16.0, right = 668.0, mid = 160.0;
  final grid = _stroke(const Color(0xff544b3e), .95);
  for (final x in [179.0, 342.0, 505.0]) {
    canvas.drawLine(Offset(x, 12), Offset(x, 308), grid);
  }
  canvas.drawLine(const Offset(left, mid), const Offset(right, mid), grid);
  final line = Path()..moveTo(left, mid);
  for (var x = left; x <= right; x++) {
    final t = (x - left) / (right - left);
    line.lineTo(x, mid - 131 * _wave(name, t));
  }
  canvas.drawPath(
    Path.from(line)
      ..lineTo(right, mid)
      ..close(),
    Paint()..color = const Color(0x394e986d),
  );
  final shader = Gradient.linear(
    const Offset(left, mid),
    const Offset(right, mid),
    const [Color(0xffdcffed), Color(0xffa0eeb4), Color(0xffffb732)],
    const [0.0, 0.46, 1.0],
  );
  canvas.drawPath(
    line,
    _stroke(const Color(0x80ffffff), 2)
      ..shader = shader
      ..maskFilter = const MaskFilter.blur(BlurStyle.normal, 6),
  );
  canvas.drawPath(line, _stroke(const Color(0xffffffff), 1.3)..shader = shader);
}

void _power(Canvas canvas) {
  final paint = _stroke(const Color(0xff98e9ac), 2.3);
  canvas.drawArc(
    Rect.fromCircle(center: const Offset(0, 1), radius: 10),
    -math.pi / 3,
    5 * math.pi / 3,
    false,
    paint,
  );
  canvas.drawLine(const Offset(0, -11), const Offset(0, 0), paint);
}

void _routing(Canvas canvas) {
  const ink = Color(0xfff8ead1);
  final line = _stroke(ink, 2.3);
  final dot = Paint()..color = ink;
  for (final pair in const [(-14.0, 0.0), (0.0, -14.0), (14.0, 14.0)]) {
    final from = Offset(-15, pair.$1), to = Offset(15, pair.$2);
    canvas.drawLine(from, to, line);
    canvas.drawCircle(from, 3.6, dot);
    canvas.drawCircle(to, 3.6, dot);
  }
}

// Display approximations only. Each choice gets a frame, in parameter order.
double _wave(String name, double t) {
  final a = 2 * math.pi * t;
  final sine = math.sin(a);
  final saw = 2 * t - 1;
  final square = t < .5 ? 1.0 : -1.0;
  return switch (name.trim().toLowerCase()) {
    'sine' || 'sin' => sine,
    'saw' || 'saw up' || 'sawtooth' => saw,
    'saw down' => -saw,
    'square' => square,
    'triangle' || 'tri' => 2 * math.asin(sine) / math.pi,
    'pulse 25%' || 'pulse' => t < .25 ? 1.0 : -1.0,
    'saw to square' => (saw + square) * .5,
    'sine to saw' => (sine + saw) * .5,
    'harmonic series' => .55 * sine + .3 * math.sin(2 * a) + .15 * math.sin(3 * a),
    'odd harmonics' => .65 * sine + .22 * math.sin(3 * a) + .13 * math.sin(5 * a),
    'formant sweep' => math.sin(6 * a) * (.5 - .5 * math.cos(a)),
    'fm sweep' => math.sin(a + 2.5 * math.sin(3 * a)),
    'pwm sweep' => t < .375 ? 1.0 : -1.0,
    'bell partials' => .6 * sine + .25 * math.sin(4 * a) + .15 * math.sin(9 * a),
    'preset table' => .7 * sine + .3 * math.sin(2 * a),
    'sub' => .85 * sine + .15 * square,
    _ => throw FormatException('Unknown waveform: $name'),
  };
}

Future<Uint8List> waveStripArtwork(List<String> choices) async {
  if (choices.length < 2 || choices.length > 64) {
    throw const FormatException('Choose a parameter with 2–64 waveforms.');
  }
  for (final name in choices) {
    _wave(name, 0);
  }
  const width = 684;
  final frameHeight = math.min(330, 4096 ~/ choices.length);
  final height = choices.length * frameHeight;
  final recorder = PictureRecorder();
  final canvas = Canvas(recorder);
  for (final (index, name) in choices.indexed) {
    canvas.save();
    canvas.translate(0, (index * frameHeight).toDouble());
    canvas.scale(1, frameHeight / 330);
    const frame = Rect.fromLTWH(0, 0, 684, 330);
    canvas.clipRect(frame);
    canvas.drawRect(frame, Paint()..color = const Color(0xff191610));
    _sine(canvas, name);
    canvas.drawRect(frame.deflate(.5), _stroke(const Color(0xff79684f), 1));
    canvas.restore();
  }
  final picture = recorder.endRecording();
  try {
    final image = await picture.toImage(width, height);
    try {
      final png = await image.toByteData(format: ImageByteFormat.png);
      if (png == null) throw StateError('Cannot encode waveform graphics.');
      return Uint8List.sublistView(png);
    } finally {
      image.dispose();
    }
  } finally {
    picture.dispose();
  }
}
