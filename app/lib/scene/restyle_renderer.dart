// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Repaints the pictures of a skin by the rules of a restyle spec and draws its pages for the model to look at.
// A repaint keeps size, transparency and the baked detail of a picture; only the knob action redraws shapes.
import 'dart:async';
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import '../core/scene/restyle.dart';
import 'scene_elements.dart';
import 'scene_pixels.dart';

/// Materials a picture rule may name.
const restyleMaterials = [
  'wood.walnut',
  'paint.olive-hammer',
  'paint.black',
  'paint.cream',
  'paint.red',
  'metal.champagne',
  'metal.gunmetal',
  'metal.brushed',
  'metal.navy',
  'solid.dark',
];

Future<ui.Image> _decode(Uint8List bytes) async {
  final codec = await ui.instantiateImageCodec(bytes);
  final image = (await codec.getNextFrame()).image;
  codec.dispose();
  return image;
}

Future<Pixels> restylePixels(Uint8List png) async {
  final image = await _decode(png);
  final pixels = Pixels(image.width, image.height, await rgbaOf(image));
  image.dispose();
  return pixels;
}

(int, int, int) _rgb(String hex) => (
  int.parse(hex.substring(1, 3), radix: 16),
  int.parse(hex.substring(3, 5), radix: 16),
  int.parse(hex.substring(5, 7), radix: 16),
);

int _luma(Uint8List data, int i) => (299 * data[i] + 587 * data[i + 1] + 114 * data[i + 2]) ~/ 1000;

int _median(Uint8List data) {
  final counts = List.filled(256, 0);
  var total = 0;
  for (var i = 0; i < data.length; i += 4) {
    if (data[i + 3] < 128) continue;
    counts[_luma(data, i)]++;
    total++;
  }
  for (var v = 0, seen = 0; v < 256; v++) {
    seen += counts[v];
    if (seen * 2 > total) return v;
  }
  return 128;
}

/// Replaces the surface of [pixels] with [base] and keeps what differed from the surface: engraved lines and
/// baked texts. The difference turns over when the surface changes from dark to light or back.
void _resurface(Pixels pixels, (int, int, int) Function(int x, int y) base) {
  final data = pixels.data, median = _median(data);
  final (r, g, b) = base(pixels.width ~/ 2, pixels.height ~/ 2);
  final sign = (median < 128) == ((299 * r + 587 * g + 114 * b) ~/ 1000 < 128) ? 1 : -1;
  for (var y = 0, i = 0; y < pixels.height; y++) {
    for (var x = 0; x < pixels.width; x++, i += 4) {
      if (data[i + 3] == 0) continue;
      final detail = sign * (_luma(data, i) - median);
      final colour = base(x, y);
      data[i] = (colour.$1 + detail).clamp(0, 255);
      data[i + 1] = (colour.$2 + detail).clamp(0, 255);
      data[i + 2] = (colour.$3 + detail).clamp(0, 255);
    }
  }
}

Future<Uint8List> _repaintOne(String name, Uint8List png, PictureRule rule, int frames) async {
  if (rule.action == 'knob') {
    final image = await _decode(png);
    final width = image.width, height = image.height ~/ frames;
    image.dispose();
    // Only a rotating strip of square frames is a knob; anything else stays as it is.
    if (frames < 2 || width != height) return png;
    final painter = await knobPainter(
      width.toDouble(),
      frames,
      ui.Color(int.parse('ff${(rule.to ?? '#ffaa3c').substring(1)}', radix: 16)),
      name,
      rule.look ?? 'knurled-aluminium',
    );
    final rows = <Uint8List>[];
    for (var frame = 0; frame < frames; frame++) {
      final recorder = ui.PictureRecorder();
      painter(
        ui.Canvas(recorder)..clipRect(ui.Rect.fromLTWH(0, 0, width.toDouble(), height.toDouble())),
        frame,
      );
      final picture = recorder.endRecording();
      final drawn = await picture.toImage(width, height);
      picture.dispose();
      rows.add(await rgbaOf(drawn));
      drawn.dispose();
    }
    return encodePng(width, height * frames, rows);
  }
  final pixels = await restylePixels(png);
  final data = pixels.data;
  switch (rule.action) {
    case 'tint':
      final from = _rgb(rule.from ?? '#000000'), to = _rgb(rule.to ?? '#ffffff');
      for (var i = 0; i < data.length; i += 4) {
        final t = _luma(data, i) / 255;
        data[i] = (from.$1 + (to.$1 - from.$1) * t).round();
        data[i + 1] = (from.$2 + (to.$2 - from.$2) * t).round();
        data[i + 2] = (from.$3 + (to.$3 - from.$3) * t).round();
      }
    case 'material':
      final image = await material(
        rule.material ?? 'paint.black',
        pixels.width,
        pixels.height,
        1,
        SceneRandom(name),
      );
      final surface = await rgbaOf(image);
      image.dispose();
      _resurface(pixels, (x, y) {
        final i = (y * pixels.width + x) * 4;
        return (surface[i], surface[i + 1], surface[i + 2]);
      });
    case 'window':
      final glass = _rgb(rule.from ?? '#0b100f');
      final height = pixels.height ~/ frames;
      _resurface(pixels, (x, y) {
        // Darker under the top edge of each frame: the glass sits below the panel.
        final shadow = 1 - .45 * math.max(0, 1 - (y % height) / math.min(10, height / 3));
        return (
          (glass.$1 * shadow).round(),
          (glass.$2 * shadow).round(),
          (glass.$3 * shadow).round(),
        );
      });
  }
  return encodePng(pixels.width, pixels.height, [data]);
}

/// The picture rules of [spec] applied to [files].
Future<SkinFiles> repaintSkin(SkinFiles files, RestyleSpec spec) async {
  final frames = <String, int>{
    for (final e in SkinInventory.read(files).elements)
      if (e.picture != null && e.frames > 1) e.picture!: e.frames,
  };
  final out = {...files};
  for (final (name, path) in skinPictures(files)) {
    final rule = spec.ruleFor(name);
    if (rule != null) out[path] = await _repaintOne(name, files[path]!, rule, frames[name] ?? 1);
  }
  return out;
}

/// Up to [limit] pages as the skin alone shows them. Texts filled at run time appear as `<name>`, `<value>`,
/// and what the plugin draws itself is missing.
Future<List<(String, Uint8List)>> restylePages(SkinFiles files, {int limit = 6}) async {
  final inventory = SkinInventory.read(files);
  final folder = skinFolder(files);
  final images = <String, ui.Image>{};
  final pages = <(String, Uint8List)>[];
  final paint = ui.Paint()..filterQuality = ui.FilterQuality.medium;
  for (final page in inventory.pages.take(limit)) {
    final recorder = ui.PictureRecorder();
    final canvas = ui.Canvas(recorder);
    for (final e in inventory.elements) {
      if (e.page != page || !e.shown) continue;
      final box = ui.Rect.fromLTWH(
        e.x.toDouble(),
        e.y.toDouble(),
        e.width.toDouble(),
        e.height.toDouble(),
      );
      final fill = e.fill;
      if (fill != null) {
        canvas.drawRect(box, ui.Paint()..color = ui.Color(int.parse(fill, radix: 16)));
      }
      final name = e.picture;
      if (name != null && files.containsKey('$folder$name')) {
        final image = images[name] ??= await _decode(files['$folder$name']!);
        final height = image.height / e.frames;
        canvas.drawImageRect(
          image,
          ui.Rect.fromLTWH(0, height * (e.frames ~/ 2), image.width.toDouble(), height),
          box,
          paint,
        );
      }
      if (e.ink != null && e.text.isNotEmpty) {
        sceneText(
          canvas,
          e.text,
          box.center.dx,
          box.center.dy,
          math.min(18, e.height * .6),
          ui.Color(int.parse(e.ink!, radix: 16)),
        );
      }
    }
    final picture = recorder.endRecording();
    final image = await picture.toImage(1280, 628);
    picture.dispose();
    final data = await image.toByteData(format: ui.ImageByteFormat.png);
    image.dispose();
    pages.add((page, data!.buffer.asUint8List(data.offsetInBytes, data.lengthInBytes)));
  }
  for (final image in images.values) {
    image.dispose();
  }
  return pages;
}
