// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Repaints the pictures of a skin by the rules of a restyle spec and draws its pages for the model to look at.
// A repaint keeps size, transparency and the baked detail of a picture; only the knob action redraws shapes.
import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:crypto/crypto.dart';

import '../core/lossless_json.dart';
import '../core/scene/restyle.dart';
import '../core/scene/scene.dart';
import 'scene_elements.dart';
import 'scene_pixels.dart';
import 'scene_renderer.dart' show sceneRaster;

/// Materials a picture rule may name.
const restyleMaterials = [
  'wood.walnut',
  'paint.olive-hammer',
  'paint.black',
  'paint.cream',
  'paint.red',
  'metal.champagne',
  'metal.satin',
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
  if (rule.action == 'key') return _key(pixels, rule, frames);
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

/// A key body under what the picture shows, which is taken to be its label.
Future<Uint8List> _key(Pixels label, PictureRule rule, int frames) async {
  final (r, g, b) = _rgb(rule.from ?? '#e8e2d2');
  final ink = rule.to == null ? null : _rgb(rule.to!);
  final width = label.width, height = label.height ~/ frames;
  final recorder = ui.PictureRecorder();
  final canvas = ui.Canvas(recorder);
  for (var frame = 0; frame < frames; frame++) {
    final face = ui.Rect.fromLTWH(3, frame * height + 2, width - 6, height - 6);
    final shape = ui.RRect.fromRectAndRadius(face, const ui.Radius.circular(5));
    sceneShadow(canvas, face, 5, offset: const ui.Offset(0, 3), blur: 3);
    canvas.drawRRect(
      shape,
      ui.Paint()
        ..shader = ui.Gradient.linear(face.topCenter, face.bottomCenter, [
          ui.Color.lerp(ui.Color.fromARGB(255, r, g, b), const ui.Color(0xffffffff), .18)!,
          ui.Color.lerp(ui.Color.fromARGB(255, r, g, b), const ui.Color(0xff000000), .14)!,
        ]),
    );
  }
  final picture = recorder.endRecording();
  final image = await picture.toImage(width, label.height);
  picture.dispose();
  final body = Pixels(width, label.height, Uint8List.fromList(await rgbaOf(image)));
  image.dispose();
  if (ink != null) {
    for (var i = 0; i < label.data.length; i += 4) {
      label.data[i] = ink.$1;
      label.data[i + 1] = ink.$2;
      label.data[i + 2] = ink.$3;
    }
  }
  composite(body, label, 0, 0, width, label.height);
  return encodePng(width, label.height, [body.data]);
}

/// The scene the decoration of a backdrop is drawn from.
/// A wrong id or a size outside the schema is not worth a lost round.
Map<String, Object?> _bounded(Map<String, Object?> element, int index) {
  num within(Object? value, num low, num high) => (value as num).clamp(low, high);
  final kind = element['kind'];
  return {
    ...element,
    'id': 'b$index',
    if (kind == 'text' && element['size'] is num) 'size': within(element['size'], 11, 96),
    if (kind != 'screw' && element['radius'] is num) 'radius': within(element['radius'], 0, 64),
  };
}

Scene _backdropScene(Backdrop backdrop, String schema) => Scene.parse(
  jsonEncode({
    'format': 'tuiskindeck-scene',
    'version': 1,
    'name': 'backdrop',
    'canvas': {'width': 1280, 'height': 628, 'background': '#000000'},
    'palette': {'ink': '#2a2722', 'inkDim': '#5a554a', 'accent': '#5a554a'},
    'styles': <String, Object?>{},
    'parameters': <Object?>[],
    'pages': [
      {
        'name': 'page',
        'elements': [for (final (i, e) in backdrop.elements.indexed) _bounded(e, i)],
      },
    ],
  }),
  schema,
);

Future<Uint8List> _decorate(
  Backdrop backdrop,
  String schema,
  Uint8List? under,
  Map<String, Uint8List> surfaces,
) async {
  final copies = backdrop.elements.where((e) => e['kind'] == 'surface').toList();
  final scene = _backdropScene(
    Backdrop(backdrop.pages, [
      for (final e in backdrop.elements)
        if (e['kind'] != 'surface') e,
    ]),
    schema,
  );
  final sources = <String, ui.Image>{};
  for (final copy in copies) {
    final from = '${copy['from']}', bytes = surfaces[from];
    if (bytes == null) {
      throw CoreError('A surface element names "$from", which is no page with a picture');
    }
    sources[from] ??= await _decode(bytes);
  }
  final base = under == null ? null : await _decode(under);
  final image = await sceneRaster(1280, 628, (canvas) async {
    if (base != null) {
      canvas.drawImageRect(
        base,
        ui.Rect.fromLTWH(0, 0, base.width.toDouble(), base.height.toDouble()),
        const ui.Rect.fromLTWH(0, 0, 1280, 628),
        ui.Paint(),
      );
    }
    // Surfaces are repairs of the ground, so they lie under the decoration.
    for (final copy in copies) {
      final source = sources['${copy['from']}']!;
      final r = [for (final v in copy['rect'] as List) (v as num).toDouble()];
      final box = ui.Rect.fromLTWH(r[0], r[1], r[2], r[3]);
      canvas.drawImageRect(source, box, box, ui.Paint());
    }
    for (final element in scene.pages.single.elements) {
      await drawDecoration(canvas, scene, element);
    }
  });
  base?.dispose();
  for (final source in sources.values) {
    source.dispose();
  }
  final rows = await rgbaOf(image);
  image.dispose();
  return encodePng(1280, 628, [rows]);
}

/// Gives every page with a matching backdrop a background picture with the decoration in it.
Future<SkinFiles> _backdrops(SkinFiles files, RestyleSpec spec, String schema) async {
  if (spec.backdrops.isEmpty) return files;
  final folder = skinFolder(files), out = {...files};
  final tree = parseLossless(utf8.decode(files['${folder}TUI.json']!));
  final painted = <String, String>{};
  // The background picture of each page as it was before any backdrop.
  final surfaces = <String, Uint8List>{
    for (final e in SkinInventory.read(files).elements)
      if (e.background && e.picture != null && e.component.isEmpty)
        e.page: ?files['$folder${e.picture}'],
  };
  var changed = false;
  for (final tab in get(get(tree, 'pageData'), 'tabs') as List) {
    final page = get(tab, 'tabName') as String;
    final backdrop = spec.backdrops.where((b) => b.matches(page)).firstOrNull;
    final definition = get(tab, 'componentDefinition');
    if (backdrop == null || !has(definition, 'backgroundData')) continue;
    final background = get(definition, 'backgroundData');
    final states = [
      for (final s in const ['focussed', 'unfocussed'])
        if (has(background, s)) get(background, s) as Obj,
    ];
    final current = states.isEmpty || !has(states.last, 'image')
        ? ''
        : '${get(states.last, 'image')}';
    if (states.isEmpty) continue;
    final key = '${spec.backdrops.indexOf(backdrop)} $current';
    var name = painted[key];
    if (name == null) {
      final png = await _decorate(backdrop, schema, files['$folder$current'], surfaces);
      name = '$backdropPrefix${sha256.convert(png).toString().substring(0, 12)}.png';
      painted[key] = name;
      out['$folder$name'] = png;
    }
    for (final state in states) {
      if (has(state, 'image')) replace(state, 'image', name);
    }
    changed = true;
  }
  if (changed) out['${folder}TUI.json'] = Uint8List.fromList(dumpsBytes(tree));
  return out;
}

/// The picture rules and backdrops of [spec] applied to [files]. [schema] is scene.schema.json.
Future<SkinFiles> repaintSkin(SkinFiles files, RestyleSpec spec, String schema) async {
  final frames = <String, int>{
    for (final e in SkinInventory.read(files).elements)
      if (e.picture != null && e.frames > 1) e.picture!: e.frames,
  };
  final out = {...files};
  final veils = <String>[];
  for (final (name, path) in skinPictures(files)) {
    final rule = spec.ruleFor(name);
    if (rule == null) continue;
    if (rule.action == 'veil') {
      veils.add(name);
    } else {
      out[path] = await _repaintOne(name, files[path]!, rule, frames[name] ?? 1);
    }
  }
  // Veils take the colour of the ground, so they come after it is painted.
  final done = await _backdrops(out, spec, schema);
  return veils.isEmpty ? done : _veils(done, veils);
}

/// Opacity of a veil: enough that a switched off control is plainly faded.
const _veilAlpha = 128;

/// One place a veil stands: the map that names it and where on which page it is.
class _Veil {
  _Veil(this.data, this.picture, this.page, this.box, {this.definition});
  final Obj data;
  final String picture, page;
  final List<int> box;

  /// The veil definition [data] places, when the picture is not named on the place itself.
  final String? definition;
}

/// Gives every place of the veils in [names] its own picture of the bare ground there, so that a veil cannot be
/// seen on it and only fades the controls. A placed veil definition gets a copy of itself for that picture.
Future<SkinFiles> _veils(SkinFiles files, List<String> names) async {
  final out = {...files};
  final folder = skinFolder(files);
  final pictures = <String, Pixels>{
    for (final (name, path) in skinPictures(files)) name: await restylePixels(files[path]!),
  };
  final grounds = pageGrounds(SkinInventory.read(files), pictures);

  final trees = <String, Object?>{
    for (final path in files.keys)
      if (path.startsWith(folder) && path.endsWith('.json') && !path.endsWith('Q-Links.json'))
        path: parseLossless(utf8.decode(files[path]!)),
  };
  final read = {for (final e in trees.entries) e.key: dumps(e.value)};
  Object? at(Object? node, String key) => has(node, key) ? get(node, key) : null;
  final definitions = <String, Obj>{};
  final holders = <String, List>{};
  void collect(String path) {
    final list = at(at(trees[path], 'componentDefinitions'), 'localComponentDefinitions');
    final page = at(
      at(at(trees[path], 'pageData'), 'componentDefinitions'),
      'localComponentDefinitions',
    );
    final items = list is List ? list : page;
    if (items is! List) return;
    for (final item in items) {
      final key = '${get(item, 'key')}';
      definitions[key] = get(item, 'value') as Obj;
      holders[key] = items;
    }
  }

  trees.keys.forEach(collect);

  /// The picture of a definition that is nothing but one veil.
  String? veilOf(String type) {
    final parts = at(definitions[type], 'componentsData');
    if (parts is! List || parts.length != 1) return null;
    final image = at(at(at(parts.single, 'componentData'), 'data'), 'image');
    return image is String && names.contains(image) ? image : null;
  }

  final places = <Obj, _Veil>{};
  void walk(String page, Object? definition, List<int> box, int depth) {
    if (depth > 12) throw const CoreError('Components nest too deeply');
    for (final part in (at(definition, 'componentsData') as List? ?? const [])) {
      final data = get(part, 'componentData') as Obj, bounds = get(part, 'bounds');
      final own = '${get(bounds, 'bounds')}'
          .trim()
          .split(RegExp(r'\s+'))
          .map(double.parse)
          .toList();
      if (get(bounds, 'boundsType') == 'Proportional') {
        for (var i = 0; i < 4; i++) {
          own[i] *= box[2 + i % 2];
        }
      }
      final place = [
        box[0] + own[0].round(),
        box[1] + own[1].round(),
        own[2].round(),
        own[3].round(),
      ];
      final type = '${get(data, 'type')}';
      final image = at(at(data, 'data'), 'image');
      final placed = veilOf(type);
      if (placed != null) {
        places.putIfAbsent(data, () => _Veil(data, placed, page, place, definition: type));
      } else if (definitions.containsKey(type)) {
        walk(page, definitions[type], place, depth + 1);
      } else if (image is String && names.contains(image)) {
        places.putIfAbsent(data, () => _Veil(get(data, 'data') as Obj, image, page, place));
      }
    }
  }

  final tabs = get(get(trees['${folder}TUI.json'], 'pageData'), 'tabs') as List;
  for (final tab in tabs) {
    walk('${get(tab, 'tabName')}', get(tab, 'componentDefinition'), const [0, 0, 1280, 628], 0);
  }

  final copies = <String>{};
  for (final veil in places.values) {
    final ground = grounds[veil.page];
    final [x, y, width, height] = veil.box;
    if (ground == null || width <= 0 || height <= 0) continue;
    final data = Uint8List(width * height * 4);
    for (var j = math.max(0, -y); j < height && y + j < 628; j++) {
      for (var i = math.max(0, -x); i < width && x + i < 1280; i++) {
        final to = (j * width + i) * 4, from = ((y + j) * 1280 + x + i) * 4;
        data.setRange(to, to + 3, ground.data, from);
        data[to + 3] = _veilAlpha;
      }
    }
    final png = encodePng(width, height, [data]);
    final hash = sha256.convert(png).toString().substring(0, 12);
    final picture = '$veilPrefix$hash.png';
    out['$folder$picture'] = png;
    final base = veil.definition;
    if (base == null) {
      replace(veil.data, 'image', picture);
    } else {
      final key = '$base@$hash';
      final items = holders[base]!;
      if (copies.add(key)) {
        final copy = deepCopy(definitions[base]) as Obj;
        replace(
          get(get((get(copy, 'componentsData') as List).single, 'componentData'), 'data') as Obj,
          'image',
          picture,
        );
        items.add(Obj([Pair('key', key), Pair('value', copy)]));
      }
      replace(veil.data, 'type', key);
    }
  }
  for (final MapEntry(key: path, value: tree) in trees.entries) {
    final now = dumps(tree);
    if (now != read[path]) out[path] = Uint8List.fromList(utf8.encode(now));
  }
  return out;
}

/// Up to [limit] pages as the skin alone shows them. Texts filled at run time appear as `<name>`, `<value>`,
/// and what the plugin draws itself is missing.
Future<List<(String, Uint8List)>> restylePages(
  SkinFiles files, {
  int limit = 6,
  List<String>? only,
}) async {
  final inventory = SkinInventory.read(files);
  final folder = skinFolder(files);
  final images = <String, ui.Image>{};
  final pages = <(String, Uint8List)>[];
  final paint = ui.Paint()..filterQuality = ui.FilterQuality.medium;
  final chosen = only == null ? inventory.pages : inventory.pages.where(only.contains);
  // Pages asked for by name are all rendered.
  for (final page in only == null ? chosen.take(limit) : chosen) {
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
