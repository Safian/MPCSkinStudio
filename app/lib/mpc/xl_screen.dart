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

  factory XlScreen.decode(
    Uint8List raw, {
    Uint8List? overlay,
    bool key61Rotation = false,
    int overlayX = 0,
    int overlayY = 0,
  }) {
    final host = _plane(raw);
    final over = overlay == null ? null : _plane(overlay, alpha: true);
    final out = Uint8List(width * height * 4);
    for (var y = 0; y < height; y++) {
      for (var x = 0; x < width; x++) {
        final px = host.landscape ? x : (key61Rotation ? y : (height - 1 - y));
        final py = host.landscape ? y : (key61Rotation ? (width - 1 - x) : x);
        final base = host.start + py * host.stride + px * 4;
        final dest = (y * width + x) * 4;

        var alpha = 0;
        var top = 0;
        if (over != null &&
            overlay != null &&
            px >= overlayX &&
            px < overlayX + over.w &&
            py >= overlayY &&
            py < overlayY + over.h) {
          top = over.start + (py - overlayY) * over.stride + (px - overlayX) * 4;
          alpha = overlay[top + 3];
        }

        for (var c = 0; c < 3; c++) {
          final hostC = host.swapRb ? (2 - c) : c;
          final under = raw[base + hostC];
          if (alpha == 0 || over == null || overlay == null) {
            out[dest + c] = under;
          } else {
            final overC = over.swapRb ? (2 - c) : c;
            // The DRM plane stores premultiplied BGRA, as in the MPC recorder.
            out[dest + c] = (overlay[top + overC] + (under * (255 - alpha) + 127) ~/ 255).clamp(
              0,
              255,
            );
          }
        }
        out[dest + 3] = 255;
      }
    }
    return XlScreen(out);
  }

  /// This picture with a plugin plane on it. [x] and [y] place the plane on the panel, which is
  /// mounted upright ([panelLandscape]) or turned, as in [XlScreen.decode].
  XlScreen withOverlay(
    Uint8List overlay, {
    required int x,
    required int y,
    required bool panelLandscape,
    bool key61Rotation = false,
  }) {
    final over = _plane(overlay, alpha: true);
    final out = Uint8List.fromList(pixels);
    for (var row = 0; row < over.h; row++) {
      for (var column = 0; column < over.w; column++) {
        final top = over.start + row * over.stride + column * 4;
        final alpha = overlay[top + 3];
        if (alpha == 0) continue;
        final px = x + column, py = y + row;
        final sx = panelLandscape ? px : (key61Rotation ? width - 1 - py : py);
        final sy = panelLandscape ? py : (key61Rotation ? px : height - 1 - px);
        if (sx < 0 || sx >= width || sy < 0 || sy >= height) continue;
        final dest = (sy * width + sx) * 4;
        for (var c = 0; c < 3; c++) {
          final overC = over.swapRb ? 2 - c : c;
          out[dest + c] = (overlay[top + overC] + (out[dest + c] * (255 - alpha) + 127) ~/ 255)
              .clamp(0, 255);
        }
      }
    }
    return XlScreen(out);
  }

  static ({int start, int stride, int w, int h, bool landscape, bool swapRb}) _plane(
    Uint8List raw, {
    bool alpha = false,
  }) {
    final end = raw.indexOf(10);
    if (end < 0 || end > 100) throw const CoreError('No XL frame available.');
    final fields = ascii.decode(raw.sublist(0, end)).split(' ');
    if (fields.length < 4) {
      throw CoreError('Unsupported MPC screen format (${fields.join(' ')}).');
    }
    final w = int.tryParse(fields[0]);
    final h = int.tryParse(fields[1]);
    final stride = int.tryParse(fields[2]);
    final fmt = fields[3];
    final validFmt = alpha
        ? const {'AR24', 'AB24'}.contains(fmt)
        : const {'XR24', 'AR24', 'XB24', 'AB24'}.contains(fmt);
    if (w == null || h == null || stride == null || !validFmt) {
      throw CoreError('Unsupported MPC screen format (${fields.take(4).join(' ')}).');
    }
    final isPortraitPanel = w == 800 && h == 1280;
    final isLandscapePanel = w == 1280 && h == 800;
    if (!alpha && !isPortraitPanel && !isLandscapePanel) {
      throw CoreError('Unsupported MPC screen format (${fields.take(4).join(' ')}).');
    }
    if (alpha && (w < 1 || w > 1280 || h < 1 || h > 1280)) {
      throw CoreError('Unsupported MPC overlay size (${fields.take(4).join(' ')}).');
    }
    final start = end + 1;
    final minStride = w * 4;
    if (stride < minStride || stride > 16384 || raw.length != start + h * stride) {
      throw const CoreError('Incomplete XL screen.');
    }
    return (
      start: start,
      stride: stride,
      w: w,
      h: h,
      landscape: isLandscapePanel,
      swapRb: fmt == 'AB24' || fmt == 'XB24',
    );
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
