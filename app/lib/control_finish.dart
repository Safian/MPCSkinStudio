// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math';
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'core/control_surfaces.dart';
import 'core/skin_store.dart';
import 'platform/skin_store_default.dart';
import 'tool_bridge.dart';

Future<Uint8List> _encode(Uint8List rgba, int w, int h) async {
  // The decoder returns straight RGBA. Flutter's raw descriptor expects
  // premultiplied channels, otherwise translucent edges acquire bright halos.
  final premultiplied = Uint8List.fromList(rgba);
  for (int i = 0; i < rgba.length; i += 4) {
    final alpha = rgba[i + 3];
    if (alpha == 255) continue;
    for (int c = 0; c < 3; c++) {
      premultiplied[i + c] = (rgba[i + c] * alpha + 127) ~/ 255;
    }
  }
  final buffer = await ui.ImmutableBuffer.fromUint8List(premultiplied);
  final desc = ui.ImageDescriptor.raw(
    buffer,
    width: w,
    height: h,
    pixelFormat: ui.PixelFormat.rgba8888,
  );
  try {
    final codec = await desc.instantiateCodec();
    try {
      final image = (await codec.getNextFrame()).image;
      try {
        return Uint8List.sublistView((await image.toByteData(format: ui.ImageByteFormat.png))!);
      } finally {
        image.dispose();
      }
    } finally {
      codec.dispose();
    }
  } finally {
    desc.dispose();
    buffer.dispose();
  }
}

class ControlFinish {
  ControlFinish(Map<String, int> palette, this.cut, this.flutes) : colours = {...palette} {
    if (palette.isEmpty) return; // Smoothing keeps the original colours.
    final surface = max(
      ui.Color(palette['panel']!).computeLuminance(),
      ui.Color(palette['button']!).computeLuminance(),
    );
    colours['ink'] = _lift(palette['ink']!, surface, 4.5);
    colours['accent'] = _lift(palette['accent']!, surface, 4.5);
    final edge = ui.Color(palette['edge']!);
    final base = ui.Color.lerp(const ui.Color(0xff000000), edge, .54)!;
    _track = _lift(base.toARGB32(), surface, 2.3);
  }

  late final int _track;

  // Preserve the proposed tint when it already reads on both dark surfaces.
  static int _lift(int argb, double surface, double ratio) {
    final original = ui.Color(argb);
    final target = (surface + .05) * ratio - .05;
    if (original.computeLuminance() >= target) return argb;
    var low = 0.0, high = 1.0;
    for (var i = 0; i < 10; i++) {
      final mid = (low + high) / 2;
      final colour = ui.Color.lerp(original, const ui.Color(0xffffffff), mid)!;
      if (colour.computeLuminance() < target) {
        low = mid;
      } else {
        high = mid;
      }
    }
    return ui.Color.lerp(original, const ui.Color(0xffffffff), high)!.toARGB32();
  }

  final Map<String, int> colours;
  final String cut;
  final int flutes;
  final images = <String, Uint8List>{};
  final previews = <String, Uint8List>{};
  final counts = <SurfaceType, int>{};
  Map<String, String> get roles => {
    for (final entry in const {
      'ff746858': 'edge',
      'ff4c4337': 'edge',
      'ffbba384': 'accent',
      'ff302920': 'panel',
      'ff393127': 'button',
      'fff2e3cb': 'ink',
      'ffb6a891': 'ink',
    }.entries)
      entry.key: colours[entry.value]!.toRadixString(16),
  };

  Future<void> prepare(String root, bool Function() cancelled, {bool smoothOnly = false}) async {
    final paths = (await appStore.list(root))
        .where((f) => studioSurface(storeRelative(root, f)) != null);
    await forEachFile(paths, (path) async {
      if (cancelled()) throw const BridgeException('Cancelled.');
      final name = storeRelative(root, path), type = studioSurface(name)!;
      if (smoothOnly && type != SurfaceType.dial && type != SurfaceType.pointer) return;
      final data = await appStore.read(path);
      if (data == null || data.length < 24) {
        throw const BridgeException('Missing control image.');
      }
      final header = ByteData.sublistView(data);
      final w = header.getUint32(16), h = header.getUint32(20);
      if (w * h > 4096 * 1024 || w * h == 0 || type == SurfaceType.dial && (w != 96 || h != 3072)) {
        throw const BridgeException('Unsupported Studio control dimensions.');
      }
      final codec = await ui.instantiateImageCodec(data);
      try {
        if (codec.frameCount != 1) {
          throw const BridgeException('Animated PNG is unsupported.');
        }
        final image = (await codec.getNextFrame()).image;
        try {
          final pixels = Uint8List.sublistView(
            (await image.toByteData(format: ui.ImageByteFormat.rawStraightRgba))!,
          );
          if (smoothOnly) {
            _smoothExisting(pixels, w, h, type);
          } else {
            _shade(name, type, pixels, w, h);
          }
          images[name] = await _encode(pixels, w, h);
          counts[type] = (counts[type] ?? 0) + 1;
          if (name == 'rotary_ring_uni_32f.png') {
            previews['dial'] = await _encode(
              Uint8List.sublistView(pixels, w * w * 4 * 19, w * w * 4 * 20),
              w,
              w,
            );
          }
          if (name == 'selector_face_300x48.png') {
            previews['button'] = images[name]!;
          }
        } finally {
          image.dispose();
        }
      } finally {
        codec.dispose();
      }
    });
    if (!counts.containsKey(SurfaceType.dial)) {
      throw const BridgeException('No supported Studio dial strips found.');
    }
  }

  // Existing finishes have no material recipe. Recover the colour of
  // translucent outlines from opaque neighbours in the same animation frame.
  static void _smoothExisting(Uint8List pixels, int w, int h, SurfaceType type) {
    final source = Uint8List.fromList(pixels);
    final frameHeight = type == SurfaceType.dial ? w : h;
    for (int y = 0; y < h; y++) {
      final row = y % frameHeight;
      for (int x = 0; x < w; x++) {
        final i = (y * w + x) * 4;
        final alpha = source[i + 3];
        if (alpha == 0) continue;
        final dx = x - 47.5, dy = row - 47.5;
        final r2 = dx * dx + dy * dy;
        final rim = type == SurfaceType.dial && r2 >= 23 * 23 && r2 <= 31 * 31;
        if (!rim && alpha == 255) continue;
        int red = 0, green = 0, blue = 0, weight = 0;
        for (int v = -1; v <= 1; v++) {
          if (row + v < 0 || row + v >= frameHeight) continue;
          for (int u = -1; u <= 1; u++) {
            if (x + u < 0 || x + u >= w) continue;
            final j = i + 4 * (v * w + u);
            if (source[j + 3] != 255) continue;
            final k = u == 0 && v == 0
                ? 16
                : u == 0 || v == 0
                ? 2
                : 1;
            red += source[j] * k;
            green += source[j + 1] * k;
            blue += source[j + 2] * k;
            weight += k;
          }
        }
        if (weight > 0) {
          pixels[i] = (red / weight).round();
          pixels[i + 1] = (green / weight).round();
          pixels[i + 2] = (blue / weight).round();
        }
      }
    }
  }

  // Sample the cap once, then reuse it across both polarities and all frames.
  late final Uint8List _cap = _renderCap();
  Uint8List _renderCap() {
    final cap = Uint8List(96 * 96 * 3);
    for (int y = 15; y < 81; y++) {
      for (int x = 15; x < 81; x++) {
        final sums = [0.0, 0.0, 0.0];
        for (int sy = 0; sy < 4; sy++) {
          for (int sx = 0; sx < 4; sx++) {
            final dx = x - 48 + (sx + .5) / 4, dy = y - 48 + (sy + .5) / 4;
            final radius = sqrt(dx * dx + dy * dy);
            final angle = atan2(dy, dx);
            final base = colours[radius > 26 ? 'edge' : 'dial']!;
            double gain, shine;
            if (radius > 26) {
              gain = radius > 30 ? .34 : .78 - .35 * sin(angle) + .26 * cos(flutes * angle);
              shine = radius < 27.5 ? 54 : 0;
            } else if (radius > 24.5) {
              gain = .48;
              shine = 0;
            } else {
              gain = .93 - .22 * sin(angle) + .08 * cos(4 * radius);
              shine =
                  (cut == 'satin' ? 25 : 76) * pow(cos(angle - .84), 8).toDouble() +
                  (cut == 'turned' ? 7 * cos(radius * 3) : 0);
            }
            for (int c = 0; c < 3; c++) {
              sums[c] += (((base >> (16 - c * 8)) & 255) * gain + shine).clamp(0, 255);
            }
          }
        }
        for (int c = 0; c < 3; c++) {
          cap[(y * 96 + x) * 3 + c] = (sums[c] / 16).round();
        }
      }
    }
    return cap;
  }

  // Reuse the source alpha mask and state information, including every arc
  // position. The moving pointer remains a separate native control.
  void _shade(String name, SurfaceType type, Uint8List pixels, int w, int h) {
    final edge = colours['edge']!,
        button = colours['button']!,
        panel = colours['panel']!,
        ink = colours['ink']!,
        accent = colours['accent']!;
    final muted = name.contains('disabled') || name.contains('_dis.');
    for (int i = 0; i < pixels.length; i += 4) {
      if (pixels[i + 3] == 0) continue;
      final x = (i >> 2) % w, y = (i >> 2) ~/ w;
      final r = pixels[i], g = pixels[i + 1], b = pixels[i + 2];
      final light = (r + 2 * g + b) / 4;
      int base;
      double gain = 1, shine = 0;
      if (type == SurfaceType.dial) {
        final dx = x - 47.5, dy = y % 96 - 47.5;
        final radius = sqrt(dx * dx + dy * dy);
        if (radius < 33) {
          final offset = ((y % 96) * 96 + x) * 3;
          for (int c = 0; c < 3; c++) {
            final value = _cap[offset + c];
            pixels[i + c] = muted ? (.4 * value + light * .43).round() : value;
          }
          continue;
        }
        // Blend partial coverage at the end of the coloured arc.
        final coverage = ((light - 75) / 70).clamp(0.0, 1.0);
        for (int c = 0; c < 3; c++) {
          final shift = 16 - c * 8;
          final track = (_track >> shift) & 255;
          final lit = (((accent >> shift) & 255) * (.8 + light / 750)).clamp(0, 255);
          final value = track + (lit - track) * coverage;
          pixels[i + c] = (muted ? .4 * value + light * .43 : value).round();
        }
        continue;
      } else if (type == SurfaceType.pointer) {
        base = ink;
      } else if (type == SurfaceType.frame) {
        final d = min(min(x, w - 1 - x), min(y, h - 1 - y));
        base = d < 3 || light > 35 ? edge : panel;
        gain = d < 3
            ? (d == 1 ? 1.18 : 0.52)
            : light > 35
            ? 0.48
            : 0.75 - 0.2 * y / h;
      } else if (g > r + 10 || r > b + 85 && r > 170) {
        base = accent;
        gain = (light / 184).clamp(0.52, 1.18);
      } else if (light > 100) {
        base = ink;
        gain = (light / 220).clamp(0.48, 1.08);
      } else if (light >= 60) {
        base = edge;
        gain = 0.94 - 0.36 * y / h;
      } else {
        base = button;
        gain = (light / 40).clamp(0.3, 1.34);
        shine = light < 15 ? 0 : 18 * pow(1 - y / h, 4).toDouble() + 1.6 * sin(y * 2.7 + x * 0.042);
      }
      for (int c = 0; c < 3; c++) {
        final value = ((base >> (16 - c * 8)) & 255) * gain + shine;
        pixels[i + c] = (muted ? 0.4 * value + light * 0.43 : value).round().clamp(0, 255);
      }
    }
  }
}
