// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The `tuiskindeck-scene` description: the editable source of a generated skin (docs/studio/scene-format.md).
// Structure and resource limits live in assets/scene/scene.schema.json; only cross references are checked here.
import 'dart:convert';
import 'dart:math' as math;

import 'package:json_schema/json_schema.dart';

import '../lossless_json.dart' show CoreError;

typedef SceneJson = Map<String, dynamic>;

/// A rectangle in canvas pixels, independent of dart:ui so the command line tools can use it.
class SceneRect {
  const SceneRect(this.x, this.y, this.width, this.height);
  final double x, y, width, height;
  double get right => x + width;
  double get bottom => y + height;
  bool overlaps(SceneRect other) =>
      x < other.right && other.x < right && y < other.bottom && other.y < bottom;
}

/// The VU element has one design size in format version 1.
const vuSize = (width: 234, height: 156);
const needleSize = (width: 210, height: 132);
const needleFrames = 64, reelFrames = 16;

/// Pixels of all film strips together: about 100 MB decoded, five times the example scene. It bounds render
/// time and memory in the editor and on the device.
const maxStripPixels = 24000000;

/// Textured decoration of all pages together, as canvas pixels: twelve full screens.
const maxDecorationPixels = 12 * 1280 * 628;

const _looks = {
  'knob': {'knurled-aluminium', 'black-skirt', 'arc-collar', 'white-pot'},
  'key': {'lamp-key', 'lamp-square', 'toggle'},
};

double _num(Object? value) => (value as num).toDouble();

class SceneElement {
  SceneElement(this.data);

  /// The element with its shared style merged in; fields on the element win.
  final SceneJson data;

  String get id => data['id'] as String;
  String get kind => data['kind'] as String;
  bool get isControl => kind == 'knob' || kind == 'key';

  double number(String key, [double? fallback]) => data[key] == null ? fallback! : _num(data[key]);
  String string(String key) => data[key] as String;

  (double, double) get center {
    final c = data['center'] as List;
    return (_num(c[0]), _num(c[1]));
  }

  SceneRect get rect {
    final r = data['rect'] as List;
    return SceneRect(_num(r[0]), _num(r[1]), _num(r[2]), _num(r[3]));
  }

  /// Where a knob's caption is printed, above the knob.
  SceneRect get labelBounds {
    final (x, y) = center;
    final k = number('size') / 104;
    final width = string('label').length * 11.0;
    return SceneRect(x - width / 2, y - 59 * k - 8, width, 16);
  }

  /// The area the element occupies, for selection, pointing and overlap review.
  SceneRect get bounds {
    switch (kind) {
      case 'plate' || 'slots' || 'section' || 'display' || 'grille' || 'vu' || 'key':
        return rect;
      case 'screw' || 'roller' || 'reel' || 'led':
        final (x, y) = center;
        final r = number('radius', 6);
        return SceneRect(x - r, y - r, 2 * r, 2 * r);
      case 'knob':
        final (x, y) = center;
        final size = number('size');
        return SceneRect(x - size / 2, y - size / 2, size, size);
      case 'text':
        final (x, y) = center;
        final size = number('size');
        final width = string('text').length * (size * .62 + number('tracking', 0));
        return SceneRect(x - width / 2, y - size * .75, width, size * 1.5);
      case 'tape':
        final points = [for (final p in data['points'] as List) (_num(p[0]), _num(p[1]))];
        final xs = points.map((p) => p.$1), ys = points.map((p) => p.$2);
        final left = xs.reduce(math.min), top = ys.reduce(math.min);
        return SceneRect(left, top, xs.reduce(math.max) - left, ys.reduce(math.max) - top);
    }
    throw CoreError('Unknown element kind: $kind');
  }
}

class SceneParameter {
  const SceneParameter(this.id, this.index, this.name, this.preview, this.previewText);
  final String id, name;
  final int index;
  final double preview;
  final String previewText;
}

class ScenePage {
  const ScenePage(this.name, this.elements);
  final String name;

  /// In paint order.
  final List<SceneElement> elements;
}

class Scene {
  Scene._(this.source, this.parameters, this.pages);

  /// The description as authored; editors change this map and parse it again.
  final SceneJson source;
  final Map<String, SceneParameter> parameters;
  final List<ScenePage> pages;

  int get width => source['canvas']['width'] as int;
  int get height => source['canvas']['height'] as int;
  double get vignette => _num(source['canvas']['vignette'] ?? 0);
  int get background => colour(source['canvas']['background'] as String);

  /// `#rrggbb` or `$paletteName` as opaque ARGB.
  int colour(String value) {
    final text = value.startsWith(r'$')
        ? (source['palette'] as Map)[value.substring(1)] as String?
        : value;
    if (text == null || !RegExp(r'^#[0-9a-fA-F]{6}$').hasMatch(text)) {
      throw CoreError('Unknown colour: $value');
    }
    return 0xff000000 | int.parse(text.substring(1), radix: 16);
  }

  /// A palette role, with a fallback for scenes that do not define it.
  int role(String name, int fallback) =>
      (source['palette'] as Map).containsKey(name) ? colour('\$$name') : fallback;

  /// Parses and validates [text] against [schema] (the content of scene.schema.json).
  static Scene parse(String text, String schema) {
    final Object? decoded;
    try {
      decoded = jsonDecode(text);
    } on FormatException catch (error) {
      throw CoreError('Scene is not valid JSON: ${error.message}');
    }
    _checkShape(decoded, jsonDecode(schema) as SceneJson);
    final source = decoded as SceneJson;
    final styles = source['styles'] as SceneJson;
    final parameters = <String, SceneParameter>{};
    final indices = <int>{};
    for (final p in source['parameters'] as List) {
      final parameter = SceneParameter(
        p['id'] as String,
        p['index'] as int,
        p['name'] as String,
        _num(p['preview']),
        p['previewText'] as String? ?? '',
      );
      if (parameters.containsKey(parameter.id) || !indices.add(parameter.index)) {
        throw CoreError('Duplicate parameter: ${parameter.id}');
      }
      parameters[parameter.id] = parameter;
    }
    final ids = <String>{};
    final pages = <ScenePage>[];
    for (final page in source['pages'] as List) {
      final elements = <SceneElement>[];
      final slots = <int>{};
      for (final raw in page['elements'] as List) {
        final own = raw as SceneJson;
        final styleName = own['style'] as String?;
        if (styleName != null && styles[styleName] == null) {
          throw CoreError('${own['id']}: unknown style $styleName');
        }
        final element = SceneElement({...?(styles[styleName] as SceneJson?), ...own});
        // Ids name the generated images, so they are unique across pages and ignoring case.
        if (!ids.add(element.id.toLowerCase()) || element.id.endsWith('-value')) {
          throw CoreError('Duplicate or reserved element id: ${element.id}');
        }
        final look = _looks[element.kind];
        if (look != null && !look.contains(element.data['look'])) {
          throw CoreError('${element.id}: style $styleName is not a ${element.kind} style');
        }
        final parameter = element.data['param'] as String?;
        if (parameter != null && !parameters.containsKey(parameter)) {
          throw CoreError('${element.id}: unknown parameter $parameter');
        }
        if (element.kind == 'knob' &&
            (element.data['size'] == null || element.data['frames'] == null)) {
          throw CoreError('${element.id}: a knob needs size and frames');
        }
        if (element.kind == 'vu' &&
            (element.rect.width != vuSize.width || element.rect.height != vuSize.height)) {
          throw CoreError('${element.id}: a vu is ${vuSize.width} x ${vuSize.height}');
        }
        final radio = element.data['radio'] as Map?;
        if (radio != null && (radio['index'] as int) >= (radio['count'] as int)) {
          throw CoreError('${element.id}: radio index outside its group');
        }
        final slot = element.data['qlink'] as int?;
        if (slot != null && !slots.add(slot)) {
          throw CoreError('${element.id}: Q-Link $slot is already used on this page');
        }
        // Moving parts are MPC widgets above the background, so later decoration cannot cover them.
        if (!const {'knob', 'key', 'reel'}.contains(element.kind)) {
          final covered = elements.where(
            (e) =>
                const {'knob', 'key', 'reel', 'vu'}.contains(e.kind) &&
                e.bounds.overlaps(element.bounds),
          );
          if (covered.isNotEmpty) {
            throw CoreError(
              '${element.id}: decoration cannot cover ${covered.first.id}; list it before that element',
            );
          }
        }
        elements.add(element);
      }
      pages.add(ScenePage(page['name'] as String, elements));
    }
    final scene = Scene._(source, parameters, pages);
    // Resolve every colour now, so rendering cannot fail halfway.
    scene.background;
    for (final name in (source['palette'] as Map).keys) {
      scene.colour('\$$name');
    }
    for (final page in pages) {
      for (final element in page.elements) {
        if (element.data['color'] != null) scene.colour(element.string('color'));
      }
    }
    final pixels = scene.stripPixels;
    if (pixels > maxStripPixels) {
      throw CoreError(
        'Film strips need $pixels pixels, over the limit of $maxStripPixels. '
        'Share knob styles, or use fewer or smaller knobs and reels.',
      );
    }
    final decoration = scene.decorationPixels;
    if (decoration > maxDecorationPixels) {
      throw CoreError(
        'Textured parts cover $decoration pixels, over the limit of $maxDecorationPixels. '
        'Use fewer or smaller plates, meters and rollers.',
      );
    }
    return scene;
  }

  /// What the renderer textures pixel by pixel for the backgrounds, clipped parts included.
  int get decorationPixels {
    var pixels = 0.0;
    for (final page in pages) {
      for (final e in page.elements) {
        if (const {'plate', 'display', 'grille', 'vu', 'roller'}.contains(e.kind)) {
          pixels += e.bounds.width * e.bounds.height;
        }
      }
    }
    return pixels.ceil();
  }

  /// What the renderer will draw for moving parts. Knobs of one style and size share a strip.
  int get stripPixels {
    final strips = <String, int>{};
    for (final page in pages) {
      for (final e in page.elements) {
        switch (e.kind) {
          case 'knob':
            final size = e.number('size').round(), frames = e.number('frames').round();
            strips['knob ${e.data['style']} $size $frames'] = size * size * frames;
          case 'reel':
            final side = 2 * e.number('radius').round();
            strips['reel ${e.id}'] = side * side * reelFrames;
          case 'vu':
            strips['needle'] = needleSize.width * needleSize.height * needleFrames;
          case 'key':
            strips['key ${e.id}'] = 2 * (e.rect.width * e.rect.height).round();
        }
      }
    }
    return strips.values.fold(0, (sum, pixels) => sum + pixels);
  }

  /// A failed `oneOf` only says that nothing matched, so a bad element is checked again against the schema
  /// of its own kind. The agent needs the field that is wrong.
  static void _checkShape(Object? decoded, SceneJson schema) {
    final result = JsonSchema.create(schema).validate(decoded);
    if (result.isValid) return;
    var path = result.errors.first.instancePath;
    var message = result.errors.first.message;
    final match = RegExp(r'^/pages/(\d+)/elements/(\d+)').firstMatch(path);
    if (match != null) {
      final element =
          (decoded as Map)['pages'][int.parse(match[1]!)]['elements'][int.parse(match[2]!)];
      final kinds =
          schema['properties']['pages']['items']['properties']['elements']['items']['oneOf']
              as List;
      final own = kinds.where(
        (k) => element is Map && k['properties']['kind']['const'] == element['kind'],
      );
      if (own.isEmpty) {
        message = 'unknown kind';
      } else {
        final detail = JsonSchema.create(own.single as Object).validate(element).errors;
        if (detail.isNotEmpty) {
          path = '$path${detail.first.instancePath}';
          message = detail.first.message;
        }
      }
    }
    throw CoreError('Invalid scene at $path: $message');
  }

  /// Advisory findings the agent reports to the user or fixes before showing a variant.
  /// [required] are the parameter ids the skin has to offer: the inventory of the plugin or of the skin
  /// being replaced.
  List<String> review({Set<String> required = const {}}) {
    final findings = <String>[];
    final driven = {
      for (final page in pages)
        for (final e in page.elements) e.data['param'],
    };
    for (final id in required.difference(driven)) {
      findings.add('parameter $id has no control');
    }
    for (final page in pages) {
      final controls = page.elements.where((e) => e.isControl).toList();
      for (final element in page.elements) {
        final b = element.bounds;
        if (b.x < 0 || b.y < 0 || b.right > width || b.bottom > height) {
          findings.add('${element.id} reaches outside the screen');
        }
        if (element.isControl && element.string('label').trim().isEmpty) {
          findings.add('${element.id} has no label');
        }
        if (element.isControl && math.min(b.width, b.height) < 44) {
          findings.add('${element.id} is too small to touch reliably');
        }
        if (element.data['look'] == 'toggle' && (b.width < 56 || b.height < 70)) {
          findings.add('${element.id} draws a tiny switch: a toggle needs 56 x 70');
        }
        if (element.isControl &&
            (b.x < 6 || b.y < 6 || b.right > width - 6 || b.bottom > height - 6)) {
          findings.add('${element.id} touches the screen edge');
        }
      }
      for (final knob in controls.where((e) => e.kind == 'knob')) {
        final label = knob.labelBounds;
        for (final e in page.elements) {
          if (const {'screw', 'led', 'text'}.contains(e.kind) && e.bounds.overlaps(label)) {
            findings.add('${e.id} covers the label of ${knob.id}');
          }
        }
      }
      for (var i = 0; i < controls.length; i++) {
        for (final other in controls.skip(i + 1)) {
          if (controls[i].bounds.overlaps(other.bounds)) {
            findings.add('${controls[i].id} overlaps ${other.id}');
          }
        }
      }
    }
    return findings;
  }
}
