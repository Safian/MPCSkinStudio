// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Adding an element of the kit to a scene by hand (docs/studio/scene-format.md).
import 'dart:math' as math;

import 'scene.dart';

const sceneKinds = [
  'knob',
  'key',
  'text',
  'section',
  'plate',
  'screw',
  'roller',
  'slots',
  'tape',
  'vu',
  'reel',
];

const sceneMaterials = [
  'wood.walnut',
  'paint.olive-hammer',
  'paint.black',
  'metal.champagne',
  'metal.gunmetal',
  'solid.dark',
];

/// Kinds the schema only accepts with a plugin parameter.
bool sceneKindNeedsParameter(String kind) => const {'knob', 'key', 'vu', 'reel'}.contains(kind);

/// The shared style of [kind] elements, added to the scene when it has none yet.
String? _style(SceneJson source, String kind) {
  final look = switch (kind) {
    'knob' => 'knurled-aluminium',
    'key' => 'lamp-key',
    _ => null,
  };
  if (look == null) return null;
  final styles = source['styles'] as Map;
  for (final entry in styles.entries) {
    if ((entry.value as Map)['look'] == look) return entry.key as String;
  }
  final name = kind == 'knob' ? 'knob.main' : 'key.lamp';
  styles[name] = <String, dynamic>{
    'look': look,
    if (kind == 'knob') ...{'size': 104, 'frames': 64, 'valueText': true},
  };
  return name;
}

/// An id no element of any page uses. Ids name the generated images, so the case is ignored.
String _freeId(SceneJson source, String kind) {
  final used = {
    for (final page in source['pages'] as List)
      for (final e in page['elements'] as List) (e['id'] as String).toLowerCase(),
  };
  var number = 1;
  while (used.contains('$kind-$number')) {
    number++;
  }
  return '$kind-$number';
}

/// The element as it looks with its centre at ([x], [y]).
SceneJson _shape(String kind, double x, double y, String material) {
  List<int> rect(int w, int h) => [(x - w / 2).round(), (y - h / 2).round(), w, h];
  final center = [x.round(), y.round()];
  return switch (kind) {
    'knob' => {'center': center},
    'key' => {'rect': rect(112, 64)},
    'text' => {'center': center, 'text': 'TEXT', 'size': 24},
    'section' => {'rect': rect(240, 24), 'text': 'SECTION'},
    'plate' => {'rect': rect(320, 200), 'material': material, 'radius': 10},
    'screw' => {'center': center, 'radius': 8},
    'roller' => {'center': center, 'radius': 24},
    'slots' => {'rect': rect(120, 60), 'count': 5},
    'tape' => {
      'points': [
        [center[0] - 80, center[1]],
        [center[0] + 80, center[1]],
      ],
      'width': 4,
    },
    'vu' => {'rect': rect(vuSize.width, vuSize.height)},
    'reel' => {'center': center, 'radius': 134, 'tapeRadius': 100},
    _ => throw ArgumentError.value(kind, 'kind'),
  };
}

/// A place near the middle of the screen where a new control covers no other one.
(double, double) _freeSpot(SceneJson source, int page, SceneJson Function(double, double) build) {
  final canvas = source['canvas'] as Map;
  final width = (canvas['width'] as num).toDouble(), height = (canvas['height'] as num).toDouble();
  final styles = source['styles'] as Map;
  SceneElement element(Map data) => SceneElement({
    ...?(styles[data['style']] as Map?)?.cast<String, dynamic>(),
    ...data.cast<String, dynamic>(),
  });
  final taken = [
    for (final raw in (source['pages'] as List)[page]['elements'] as List)
      if (element(raw as Map) case final e when e.isControl || e.kind == 'vu' || e.kind == 'reel')
        e.bounds,
  ];
  (double, double)? best;
  var distance = double.infinity;
  for (var y = 40.0; y <= height - 40; y += 24) {
    for (var x = 40.0; x <= width - 40; x += 24) {
      final d = math.sqrt(math.pow(x - width / 2, 2) + math.pow(y - height / 2, 2));
      if (d >= distance) continue;
      final b = element(build(x, y)).bounds;
      // Room for the label above a knob and the value below it.
      final grown = SceneRect(b.x - 8, b.y - 28, b.width + 16, b.height + 56);
      if (b.x < 0 || b.y < 0 || b.right > width || b.bottom > height) continue;
      if (taken.any(grown.overlaps)) continue;
      best = (x, y);
      distance = d;
    }
  }
  return best ?? (width / 2, height / 2);
}

/// Adds a [kind] element to page [page] of the scene [source] and returns its id. Controls are bound to
/// [parameter]. A plate goes under the parts that are already there, everything else on top.
String insertElement(
  SceneJson source,
  int page,
  String kind, {
  SceneParameter? parameter,
  String material = 'paint.black',
}) {
  if (sceneKindNeedsParameter(kind) && parameter == null) {
    throw ArgumentError('A $kind needs a parameter.');
  }
  final id = _freeId(source, kind);
  final style = _style(source, kind);
  final name = parameter?.name ?? '';
  SceneJson build(double x, double y) => {
    'id': id,
    'kind': kind,
    ..._shape(kind, x, y, material),
    if (style != null) 'style': style,
    if (parameter != null) 'param': parameter.id,
    if (const {'knob', 'key', 'vu'}.contains(kind))
      'label': name.substring(0, math.min(name.length, 80)).toUpperCase(),
  };
  final (x, y) = _freeSpot(source, page, build);
  final elements = (source['pages'] as List)[page]['elements'] as List;
  final added = build(x, y);
  if (kind == 'plate') {
    final index = elements.indexWhere((e) => (e as Map)['kind'] != 'plate');
    elements.insert(index < 0 ? elements.length : index, added);
  } else {
    elements.add(added);
  }
  return id;
}
