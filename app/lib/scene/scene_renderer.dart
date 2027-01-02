// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Turns a scene into the files of an MPC skin. Runs on every Flutter platform.
import 'dart:convert';
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import '../core/scene/scene.dart';
import '../core/scene/scene_skin.dart';
import 'scene_elements.dart';
import 'scene_pixels.dart';

const _scale = sceneSupersampling;

/// Draws [paint] in canvas pixels, supersampled, and returns an image of [width] by [height].
Future<ui.Image> sceneRaster(
  int width,
  int height,
  Future<void> Function(ui.Canvas canvas) paint,
) async {
  final recorder = ui.PictureRecorder();
  final canvas = ui.Canvas(recorder)..scale(_scale.toDouble());
  await paint(canvas);
  final picture = recorder.endRecording();
  final large = await picture.toImage(width * _scale, height * _scale);
  picture.dispose();
  final down = ui.PictureRecorder();
  ui.Canvas(down).drawImageRect(
    large,
    ui.Rect.fromLTWH(0, 0, large.width.toDouble(), large.height.toDouble()),
    ui.Rect.fromLTWH(0, 0, width.toDouble(), height.toDouble()),
    ui.Paint()..filterQuality = ui.FilterQuality.medium,
  );
  final small = down.endRecording();
  final image = await small.toImage(width, height);
  small.dispose();
  large.dispose();
  return image;
}

Future<Uint8List> _strip(int width, int height, int frames, FramePainter painter) async {
  final rows = <Uint8List>[];
  for (var frame = 0; frame < frames; frame++) {
    final image = await sceneRaster(width, height, (canvas) async {
      canvas.clipRect(ui.Rect.fromLTWH(0, 0, width.toDouble(), height.toDouble()));
      painter(canvas, frame);
    });
    rows.add(await rgbaOf(image));
    image.dispose();
  }
  return encodePng(width, height * frames, rows);
}

Future<Uint8List> _background(Scene scene, ScenePage page) async {
  final full = ui.Rect.fromLTWH(0, 0, scene.width.toDouble(), scene.height.toDouble());
  final image = await sceneRaster(scene.width, scene.height, (canvas) async {
    canvas.clipRect(full);
    canvas.drawRect(full, ui.Paint()..color = ui.Color(scene.background));
    for (final element in page.elements) {
      await drawDecoration(canvas, scene, element);
    }
    final edge = (255 * (1 - scene.vignette)).round();
    // An elliptical falloff that follows the screen's aspect ratio: x is stretched around the centre.
    final stretch = scene.width / scene.height;
    final matrix = Float64List(16)
      ..[0] = stretch
      ..[5] = 1
      ..[10] = 1
      ..[12] = full.center.dx * (1 - stretch)
      ..[15] = 1;
    canvas.drawRect(
      full,
      ui.Paint()
        ..blendMode = ui.BlendMode.multiply
        ..shader = ui.Gradient.radial(
          full.center,
          scene.height * 2 / 3,
          [const ui.Color(0xffffffff), ui.Color.fromARGB(255, edge, edge, edge)],
          null,
          ui.TileMode.clamp,
          matrix,
        ),
    );
  });
  final png = encodePng(scene.width, scene.height, [await rgbaOf(image)]);
  image.dispose();
  return png;
}

/// Every file of the skin, by name: TUI.json, Q-Links.json and the images they reference.
Future<Map<String, Uint8List>> renderScene(Scene scene) async {
  final skin = sceneSkin(scene);
  const json = JsonEncoder.withIndent(' ');
  final files = <String, Uint8List>{
    'TUI.json': utf8.encode(json.convert(skin.tui)),
    'Q-Links.json': utf8.encode(json.convert(skin.qlinks)),
  };
  final accent = ui.Color(scene.role('accent', 0xffffaa3c));
  for (final (number, page) in scene.pages.indexed) {
    files[backgroundImage(number)] = await _background(scene, page);
    for (final e in page.elements) {
      switch (e.kind) {
        case 'knob':
          final name = knobImage(e);
          if (files.containsKey(name)) continue;
          final size = e.number('size').round(), frames = e.number('frames').round();
          final painter = await knobPainter(
            size.toDouble(),
            frames,
            e.data['color'] == null ? accent : ui.Color(scene.colour(e.string('color'))),
            name,
            e.string('look'),
          );
          files[name] = await _strip(size, size, frames, painter);
        case 'reel':
          final radius = e.number('radius').round();
          final painter = await reelPainter(radius.toDouble(), e.number('tapeRadius'), e.id);
          files[reelImage(e)] = await _strip(2 * radius, 2 * radius, reelFrames, painter);
        case 'vu':
          files[needleImage] ??= await _strip(
            needleSize.width,
            needleSize.height,
            needleFrames,
            needlePainter,
          );
        case 'key':
          final painter = await keyPainter(e, accent, ui.Color(scene.role('ink', 0xffe9e0c8)));
          final width = e.rect.width.round(), height = e.rect.height.round();
          for (final on in [false, true]) {
            files[keyImage(e, on)] = await _strip(
              width,
              height,
              1,
              (ui.Canvas canvas, int _) => painter(canvas, on ? 1 : 0),
            );
          }
      }
    }
  }
  return files;
}

Future<ui.Image> _decode(Uint8List bytes) async {
  final codec = await ui.instantiateImageCodec(bytes);
  final image = (await codec.getNextFrame()).image;
  codec.dispose();
  return image;
}

/// Value boxes are display elements too; only areas this large hold a graph.
bool _holdsGraph(SceneRect area) => area.width >= 160 && area.height >= 100;

const _curves = ['wave', 'envelope', 'lfo', 'spectrum'];

/// One period of each sample, -1..1 at [t] 0..1.
double _sample(String kind, double t) => switch (kind) {
  'envelope' =>
    t < .08
        ? t / .08 * 1.8 - .9
        : t < .3
        ? .9 - (t - .08) / .22 * .7
        : t < .7
        ? .2
        : .2 - (t - .7) / .3 * 1.1,
  'lfo' => .8 * math.sin(2 * math.pi * 3 * t),
  'spectrum' => -.85 + 1.7 * math.exp(-3 * t) * math.pow(math.sin(math.pi * 9 * t), 2),
  _ => .62 * math.sin(2 * math.pi * 2 * t) + .22 * math.sin(2 * math.pi * 6 * t),
};

void _sampleCurve(ui.Canvas canvas, SceneRect area, String kind, ui.Color color) {
  final box = ui.Rect.fromLTWH(area.x, area.y, area.width, area.height).deflate(18);
  final path = ui.Path();
  for (var i = 0; i <= 96; i++) {
    final t = i / 96;
    final y = _sample(kind, t);
    final x = box.left + box.width * t, at = box.center.dy - y * box.height / 2;
    i == 0 ? path.moveTo(x, at) : path.lineTo(x, at);
  }
  canvas.drawPath(
    path,
    ui.Paint()
      ..style = ui.PaintingStyle.stroke
      ..strokeWidth = 2.5
      ..color = color,
  );
  sceneText(canvas, 'SAMPLE', box.right - 24, box.bottom, 11, color.withAlpha(150));
}

/// The page as the MPC lays it out, drawn from the rendered [files] and the parameters' preview values.
/// [values] overrides preview values by parameter id.
Future<ui.Image> composePreview(
  Scene scene,
  Map<String, Uint8List> files, {
  int page = 0,
  Map<String, double> values = const {},
}) async {
  final images = <String, ui.Image>{};
  Future<ui.Image> load(String name) async => images[name] ??= await _decode(files[name]!);
  final recorder = ui.PictureRecorder();
  final canvas = ui.Canvas(recorder);
  final paint = ui.Paint()..filterQuality = ui.FilterQuality.medium;
  canvas.drawImage(await load(backgroundImage(page)), ui.Offset.zero, paint);
  // What the plugin draws is not part of the skin; a sample stands in for it, so no window looks empty.
  var graphs = 0;
  for (final element in scene.pages[page].elements) {
    if (element.kind == 'display' && element.data['text'] == null && _holdsGraph(element.bounds)) {
      final kind = element.data['curve'] as String? ?? _curves[graphs % _curves.length];
      graphs++;
      _sampleCurve(canvas, element.bounds, kind, ui.Color(scene.role('accent', 0xffffaa3c)));
    }
  }
  final parameters = {for (final p in scene.parameters.values) p.index: p};
  for (final element in scene.pages[page].elements) {
    for (final entry in sceneEntries(scene, element)) {
      final [x, y, w, h] = ((entry['bounds'] as Map)['bounds'] as String)
          .split(' ')
          .map(double.parse)
          .toList();
      final widget = entry['componentData'] as Map;
      final data = widget['data'] as Map;
      final handle = (((entry['handle remapping'] as Map)['map'] as List).single as Map)['value'];
      final parameter = parameters[int.parse((handle as String).split(' ').last)]!;
      final value = values[parameter.id] ?? parameter.preview;
      final target = ui.Rect.fromLTWH(x, y, w, h);
      switch (widget['type'] as String) {
        case 'Knob':
          final strip = await load(data['filmStrip'] as String);
          final count = data['numFrames'] as int;
          final height = strip.height / count;
          final frame = (value * (count - 1)).round();
          canvas.drawImageRect(
            strip,
            ui.Rect.fromLTWH(0, frame * height, strip.width.toDouble(), height),
            target,
            paint,
          );
        case 'Button':
          final count = data['numButtonsInGroup'] as int;
          final on = count > 1 ? (value * (count - 1)).round() == data['buttonId'] : value >= .5;
          canvas.drawImage(
            await load(data[on ? 'onImage' : 'offImage'] as String),
            target.topLeft,
            paint,
          );
        case 'Label':
          sceneText(
            canvas,
            parameter.previewText,
            target.center.dx,
            target.center.dy,
            valueTextSize,
            ui.Color(scene.role('accent', 0xffffaa3c)),
          );
      }
    }
  }
  final picture = recorder.endRecording();
  final result = await picture.toImage(scene.width, scene.height);
  picture.dispose();
  for (final image in images.values) {
    image.dispose();
  }
  return result;
}
