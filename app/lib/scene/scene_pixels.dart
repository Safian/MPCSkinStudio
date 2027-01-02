// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Pixel generated materials and PNG output of the scene renderer. Generation is seeded per element, so editing
// one element never changes the pixels of another, on any platform.
import 'dart:async';
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:archive/archive.dart';

/// Xorshift32: shifts and xors only, so native and web builds produce the same sequence.
class SceneRandom {
  SceneRandom(String seed) : _state = getCrc32(seed.codeUnits) | 1;
  int _state;

  double next() {
    _state ^= (_state << 13) & 0xffffffff;
    _state ^= _state >> 17;
    _state ^= (_state << 5) & 0xffffffff;
    return _state / 0x100000000;
  }

  double normal(double sigma) =>
      sigma * math.sqrt(-2 * math.log(next() + 1e-12)) * math.cos(2 * math.pi * next());
}

typedef PixelShader = (double r, double g, double b) Function(int x, int y);

/// An opaque image computed pixel by pixel.
Future<ui.Image> shade(int width, int height, PixelShader shader) {
  final bytes = Uint8List(width * height * 4);
  var i = 0;
  for (var y = 0; y < height; y++) {
    for (var x = 0; x < width; x++) {
      final (r, g, b) = shader(x, y);
      bytes[i] = r.clamp(0, 255).toInt();
      bytes[i + 1] = g.clamp(0, 255).toInt();
      bytes[i + 2] = b.clamp(0, 255).toInt();
      bytes[i + 3] = 255;
      i += 4;
    }
  }
  final done = Completer<ui.Image>();
  ui.decodeImageFromPixels(bytes, width, height, ui.PixelFormat.rgba8888, done.complete);
  return done.future;
}

/// Smooth noise on a coarse grid of [cellX] by [cellY] pixels.
double Function(int x, int y) grain(
  SceneRandom random,
  int width,
  int height,
  double sigma, {
  double cellX = 1,
  double cellY = 1,
}) {
  final columns = (width / cellX).ceil() + 2, rows = (height / cellY).ceil() + 2;
  final grid = Float32List(columns * rows);
  for (var i = 0; i < grid.length; i++) {
    grid[i] = random.normal(sigma);
  }
  return (x, y) {
    final gx = x / cellX, gy = y / cellY;
    final x0 = gx.floor(), y0 = gy.floor();
    final fx = gx - x0, fy = gy - y0;
    final a = grid[y0 * columns + x0], b = grid[y0 * columns + x0 + 1];
    final c = grid[(y0 + 1) * columns + x0], d = grid[(y0 + 1) * columns + x0 + 1];
    return (a + (b - a) * fx) * (1 - fy) + (c + (d - c) * fx) * fy;
  };
}

(double, double, double) _channels(int argb) =>
    (((argb >> 16) & 255).toDouble(), ((argb >> 8) & 255).toDouble(), (argb & 255).toDouble());

/// Textured surface lit from above: the brightness falls from [top] to [bottom].
Future<ui.Image> surface(
  int width,
  int height,
  int argb,
  double Function(int x, int y) texture,
  double top,
  double bottom,
) {
  final (r, g, b) = _channels(argb);
  return shade(width, height, (x, y) {
    final light = top + (bottom - top) * (height < 2 ? 0 : y / (height - 1));
    final n = texture(x, y);
    return ((r + n) * light, (g + n) * light, (b + n) * light);
  });
}

/// The named materials of format version 1, rendered at [scale] pixels per canvas pixel.
Future<ui.Image> material(String name, int width, int height, int scale, SceneRandom random) {
  switch (name) {
    case 'wood.walnut':
      final speck = grain(random, width, height, 5);
      return shade(width, height, (x, y) {
        final px = x / scale, py = y / scale;
        final warp = 5 * math.sin(py / 61) + 2.5 * math.sin(py / 17 + px / 23);
        final rings = .5 + .5 * math.sin((px + warp) / 2.6) * math.sin((px + warp) / 7.1 + 1.7);
        final k = .62 + .75 * rings, n = speck(x, y);
        final light = 1.25 - .55 * y / math.max(1, height - 1);
        return ((72 * k + n) * light, (42 * k + n) * light, (24 * k + n) * light);
      });
    case 'paint.olive-hammer':
      final cell = 2.4 * scale;
      return surface(
        width,
        height,
        0xff3e4636,
        grain(random, width, height, 7.5, cellX: cell, cellY: cell),
        1.2,
        .74,
      );
    case 'paint.black':
      return surface(
        width,
        height,
        0xff262724,
        grain(random, width, height, 7, cellX: 1.0 * scale, cellY: 1.0 * scale),
        1.18,
        .82,
      );
    case 'metal.champagne' || 'metal.gunmetal':
      return surface(
        width,
        height,
        name == 'metal.champagne' ? 0xffb4ac98 : 0xff46443e,
        grain(random, width, height, 16, cellX: 24),
        1.18,
        .82,
      );
    case 'metal.satin':
      return surface(
        width,
        height,
        0xffbcb4a2,
        grain(random, width, height, 3, cellX: 6.0 * scale),
        1.12,
        .86,
      );
    case 'metal.brushed' || 'metal.navy':
      return surface(
        width,
        height,
        name == 'metal.brushed' ? 0xffc2c3c1 : 0xff213a6e,
        grain(random, width, height, name == 'metal.brushed' ? 17 : 8, cellX: 40),
        1.14,
        .76,
      );
    case 'paint.cream' || 'paint.red':
      return surface(
        width,
        height,
        name == 'paint.cream' ? 0xffd9d2bd : 0xff9c3a2d,
        grain(random, width, height, 4, cellX: 1.5 * scale, cellY: 1.5 * scale),
        1.08,
        .86,
      );
    case 'solid.dark':
      return shade(width, height, (_, _) => (40, 36, 30));
  }
  throw ArgumentError.value(name, 'name', 'unknown material');
}

/// A turned aluminium disc: highlights fixed to the light direction.
Future<ui.Image> turnedMetal(
  int size,
  double base,
  double contrast,
  double phase,
  SceneRandom random,
) {
  final rings = [for (var i = 0; i <= size; i++) random.normal(5)];
  final middle = (size - 1) / 2;
  return shade(size, size, (x, y) {
    final dx = x - middle, dy = y - middle;
    final angle = math.atan2(dy, dx), radius = math.sqrt(dx * dx + dy * dy);
    final shine =
        math.pow(math.cos(2 * (angle - phase)), 4) + .35 * math.pow(math.cos(6 * angle + 1.3), 2);
    final v = base + contrast * (shine - .45) + rings[math.min(radius.toInt(), size)];
    return (v, v * .985, v * .95);
  });
}

Future<Uint8List> rgbaOf(ui.Image image) async {
  final data = await image.toByteData(format: ui.ImageByteFormat.rawStraightRgba);
  return data!.buffer.asUint8List(data.offsetInBytes, data.lengthInBytes);
}

/// Encodes straight RGBA rows. Film strips are assembled as bytes, so no GPU texture limit applies to them.
Uint8List encodePng(int width, int height, List<Uint8List> frames) {
  final row = width * 4;
  final filtered = Uint8List(height * (row + 1));
  var line = 0;
  for (final frame in frames) {
    for (var offset = 0; offset < frame.length; offset += row) {
      filtered.setRange(line * (row + 1) + 1, (line + 1) * (row + 1), frame, offset);
      line++;
    }
  }
  assert(line == height);
  final out = BytesBuilder()..add(const [137, 80, 78, 71, 13, 10, 26, 10]);
  void chunk(String type, List<int> body) {
    final head = ByteData(4)..setUint32(0, body.length);
    final tagged = Uint8List.fromList([...type.codeUnits, ...body]);
    final crc = ByteData(4)..setUint32(0, getCrc32(tagged));
    out
      ..add(head.buffer.asUint8List())
      ..add(tagged)
      ..add(crc.buffer.asUint8List());
  }

  final header = ByteData(13)
    ..setUint32(0, width)
    ..setUint32(4, height)
    ..setUint8(8, 8)
    ..setUint8(9, 6);
  chunk('IHDR', header.buffer.asUint8List());
  chunk('IDAT', const ZLibEncoder().encode(filtered));
  chunk('IEND', const []);
  return out.takeBytes();
}
