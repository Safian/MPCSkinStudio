// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:typed_data';
import 'dart:ui' as ui;

import '../core/lossless_json.dart';

/// XL display pixels in upright, opaque BGRA.
class XlScreen {
  XlScreen(this.pixels);
  static const width = 1280, height = 800;
  final Uint8List pixels;

  factory XlScreen.decode(Uint8List raw, {Uint8List? overlay, bool key61Rotation = false}) {
    final (start, stride) = _plane(raw);
    final (overStart, overStride) = overlay == null ? (0, 0) : _plane(overlay, alpha: true);
    final out = Uint8List(width * height * 4);
    for (var y = 0; y < height; y++) {
      final column = (key61Rotation ? y : (height - 1 - y)) * 4;
      for (var x = 0; x < width; x++) {
        final srcX = key61Rotation ? (width - 1 - x) : x;
        final base = start + srcX * stride + column;
        final top = overStart + srcX * overStride + column;
        final dest = (y * width + x) * 4;
        final alpha = overlay?[top + 3] ?? 0;
        for (var c = 0; c < 3; c++) {
          final under = raw[base + c];
          // The DRM plane stores premultiplied BGRA, as in the MPC recorder.
          out[dest + c] = alpha == 0
              ? under
              : (overlay![top + c] + (under * (255 - alpha) + 127) ~/ 255).clamp(0, 255);
        }
        out[dest + 3] = 255;
      }
    }
    return XlScreen(out);
  }

  static (int, int) _plane(Uint8List raw, {bool alpha = false}) {
    final end = raw.indexOf(10);
    if (end < 0 || end > 100) throw const CoreError('No XL frame available.');
    final fields = ascii.decode(raw.sublist(0, end)).split(' ');
    if (fields.length < 4 ||
        fields[0] != '800' ||
        fields[1] != '1280' ||
        !(alpha ? fields[3] == 'AR24' : {'XR24', 'AR24'}.contains(fields[3]))) {
      throw const CoreError('Unsupported XL screen format.');
    }
    final stride = int.tryParse(fields[2]);
    final start = end + 1;
    if (stride == null || stride < 3200 || stride > 16384 || raw.length != start + width * stride) {
      throw const CoreError('Incomplete XL screen.');
    }
    return (start, stride);
  }

  Future<ui.Image> image() async {
    final buffer = await ui.ImmutableBuffer.fromUint8List(pixels);
    try {
      final descriptor = ui.ImageDescriptor.raw(
        buffer,
        width: width,
        height: height,
        pixelFormat: ui.PixelFormat.bgra8888,
      );
      try {
        final codec = await descriptor.instantiateCodec();
        try {
          return (await codec.getNextFrame()).image;
        } finally {
          codec.dispose();
        }
      } finally {
        descriptor.dispose();
      }
    } finally {
      buffer.dispose();
    }
  }

  Future<Uint8List> png() async {
    final frame = await image();
    try {
      return (await frame.toByteData(format: ui.ImageByteFormat.png))!.buffer.asUint8List();
    } finally {
      frame.dispose();
    }
  }

  // Coordinates use the measured XL Track Edit layout, 1280 × 800.
  int light(int x, int y) => pixels[4 * (1280 * y + x) + 1];
  int ink(int x, int y, int w, int h, {bool dark = false, int threshold = 130}) {
    var n = 0;
    for (int j = y; j < y + h; j++) {
      for (int i = x; i < x + w; i++) {
        if (dark ? light(i, j) < 105 : light(i, j) > threshold) n++;
      }
    }
    return n;
  }

  bool band(int y, bool selected) => [460, 565, 890, 1040].every((x) {
    final v = light(x, y);
    return selected ? v > 165 && v < 245 : v > 19 && v < 70;
  });
  bool menu(bool loaded) =>
      band(116, !loaded) &&
      band(537, loaded) &&
      ink(145, 27, 230, 38) > 60 &&
      ink(905, 750, 95, 36) > 35 &&
      ink(1080, loaded ? 515 : 94, 35, 42, dark: true) > 12 &&
      ink(270, 518, 130, 38, dark: loaded) > 90 &&
      light(700, 400) < 85 &&
      light(700, 302) < 85;
  bool get empty => ink(485, 401, 315, 49, threshold: 45) > 30 || _emptyOutline;
  bool get _emptyOutline => [510, 600, 720].every((x) => light(x, 386) > 40 && light(x, 386) < 115);
  bool get blankTrack =>
      empty &&
      ink(370, 50, 100, 42) > 60 &&
      [
        200,
        450,
        630,
        900,
        1100,
      ].every((x) => [150, 350, 620, 760].every((y) => light(x, y) < 40)) &&
      ink(100, 748, 1080, 45) < 5;

  bool get trackLoaded =>
      !blankTrack &&
      ink(20, 50, 260, 40) > 65 &&
      ink(690, 50, 320, 40) > 60 &&
      !menu(false) &&
      !menu(true) &&
      ink(368, 51, 140, 43) > 160 &&
      ink(20, 745, 1200, 48) > 120;

  bool sameArea(XlScreen other, int x, int y, int w, int h) {
    int changed = 0;
    for (int j = y; j < y + h; j++) {
      for (int i = x; i < x + w; i++) {
        if ((light(i, j) - other.light(i, j)).abs() > 12 && ++changed > 10) return false;
      }
    }
    return true;
  }

  bool sameMenu(XlScreen other) => sameArea(other, 125, 12, 1000, 704);
  bool sameRows(XlScreen other) =>
      sameArea(other, 144, 157, 984, 341) && sameArea(other, 145, 580, 980, 110);
}
