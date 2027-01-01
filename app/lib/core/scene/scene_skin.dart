// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The MPC files of a scene: TUI.json, Q-Links.json and the names of the images a renderer has to provide.
import '../skin_structure.dart' show fontHeightPerEm;
import 'scene.dart';

/// Value text size in canvas pixels (em).
const valueTextSize = 18.0;

String backgroundImage(int page) => 'background_${page + 1}.png';
const needleImage = 'needle_64f.png';
String reelImage(SceneElement e) => '${e.id}_16f.png';

/// Knobs of equal style and size share one strip.
String knobImage(SceneElement e) =>
    '${e.string('style')}_${e.number('size').round()}_${e.number('frames').round()}f.png';
String keyImage(SceneElement e, bool on) => '${e.id}_${on ? 'on' : 'off'}.png';

String _hex(int argb) => argb.toRadixString(16).padLeft(8, '0');

Map<String, Object> _entry(
  String name,
  String type,
  Map<String, Object> data,
  List<num> rect,
  int parameter, [
  String focus = 'No',
]) => {
  'version': 2,
  'componentData': {'version': 1, 'name': name, 'type': type, 'data': data},
  'handle remapping': {
    'version': 1,
    'map': [
      {'key': 'Data', 'value': 'Parameter $parameter'},
    ],
  },
  'bounds': {
    'version': 2,
    'acceptsHWFocus': focus,
    'showWhenDataModelInvalid': 'Show',
    'whenVisible': 'Always',
    'boundsType': 'Absolute',
    'bounds': rect.map((v) => v.truncate()).join(' '),
    'additionalInvalidatingHandles': <String>[],
  },
};

Map<String, Object> _film(
  String name,
  String strip,
  int frames,
  List<num> rect,
  int parameter, {
  String drag = 'None',
  String focus = 'No',
}) => _entry(
  name,
  'Knob',
  {
    'version': 3,
    'knobType': 'FilmStrip',
    'filmStrip': strip,
    'invert': false,
    'dragOrientation': drag,
    'numFrames': frames,
    'handleName': 'Data',
  },
  rect,
  parameter,
  focus,
);

/// The MPC widgets of one element; decoration is part of the background and yields none.
List<Map<String, Object>> sceneEntries(Scene scene, SceneElement e) {
  final parameter = scene.parameters[e.data['param']]?.index;
  switch (e.kind) {
    case 'reel':
      final b = e.bounds;
      return [
        _film(e.id, reelImage(e), reelFrames, [b.x, b.y, b.width, b.height], parameter!),
      ];
    case 'vu':
      final r = e.rect;
      return [
        _film(e.id, needleImage, needleFrames, [
          r.x + (r.width - needleSize.width) / 2,
          r.y + 12,
          needleSize.width,
          needleSize.height,
        ], parameter!),
      ];
    case 'knob':
      final b = e.bounds;
      final (x, y) = e.center;
      return [
        _film(
          e.id,
          knobImage(e),
          e.number('frames').round(),
          [b.x, b.y, b.width, b.height],
          parameter!,
          drag: 'Vertical',
          focus: 'Yes',
        ),
        if (e.data['valueText'] == true)
          _entry(
            '${e.id}-value',
            'Label',
            {
              'version': 1,
              'textStyle': {
                'version': 1,
                'font': {
                  'version': 1,
                  'name': 'Titillium Web',
                  'style': 'Bold',
                  'height': (valueTextSize * fontHeightPerEm).roundToDouble(),
                },
                'colour': _hex(scene.role('accent', 0xffffaa3c)),
                'justification': 'horizontallyCentred verticallyCentred',
                'case': 'Original',
              },
              // The SDK fixes the key order of a label.
              'type': 'Value',
              'handleName': 'Data',
            },
            [x - 55, y + b.height / 2 - 9, 110, 28],
            parameter,
          ),
      ];
    case 'key':
      final r = e.rect;
      final radio = e.data['radio'] as Map?;
      return [
        _entry(
          e.id,
          'Button',
          {
            'version': 2,
            'onImage': keyImage(e, true),
            'offImage': keyImage(e, false),
            'handleName': 'Data',
            'gestureBehaviour': 'Instant',
            'numButtonsInGroup': radio?['count'] as int? ?? 1,
            // A toggle is button 1 of 1; radio buttons count from 0 (SDK ui-reference 6.4).
            'buttonId': radio?['index'] as int? ?? 1,
          },
          [r.x, r.y, r.width, r.height],
          parameter!,
          'Yes',
        ),
      ];
  }
  return const [];
}

/// TUI.json and Q-Links.json of the scene.
({Map<String, Object> tui, Map<String, Object> qlinks}) sceneSkin(Scene scene) {
  const info = {'version': 1, 'type': 'CompleteDescription'};
  final tabs = <Map<String, Object>>[];
  final rows = <Map<String, Object>>[];
  for (final (number, page) in scene.pages.indexed) {
    final slots = {for (var n = 1; n <= 16; n++) 'Q-Link $n': -1};
    for (final e in page.elements) {
      final slot = e.data['qlink'] as int?;
      if (slot != null) slots['Q-Link $slot'] = scene.parameters[e.data['param']]!.index;
    }
    final background = {
      'version': 1,
      'colour': _hex(scene.background),
      'image': backgroundImage(number),
    };
    tabs.add({
      'version': 1,
      'tabName': page.name,
      'fnKeyIndex': number,
      'fnKeySubIndex': 0,
      'componentDefinition': {
        'version': 2,
        'actions': <Object>[],
        'backgroundData': {'version': 1, 'focussed': background, 'unfocussed': background},
        'ignoreMousePresses': false,
        'disableCoarseDataWheel': false,
        'componentsData': [for (final e in page.elements) ...sceneEntries(scene, e)],
      },
      'qlinkBoundsData': <Object>[],
    });
    rows.add({'Tab': number + 1, 'SubTab': 1, 'Bank Direction': 'Row', 'Q-Links': slots});
  }
  return (
    tui: {
      'pageData': {
        'version': 1,
        'componentDefinitions': {
          'version': 2,
          'importFiles': <Object>[],
          'localComponentDefinitions': <Object>[],
        },
        'replacementStrings': <Object>[],
        'info': info,
        'tabs': tabs,
      },
    },
    qlinks: {
      'version': 4,
      'info': info,
      'Screen Mode Q-Links': {'version': 4, 'map': rows},
      'Program Mode Q-Links': rows.first['Q-Links']!,
    },
  );
}
