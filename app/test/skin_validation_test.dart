// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';

import 'package:flutter/services.dart' show rootBundle;
import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/lossless_json.dart' show dumpsBytes, fromPlain;
import 'package:synthyboy_skin_studio/core/dart_bridge.dart';
import 'package:synthyboy_skin_studio/core/skin_core.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  late MemorySkinStore store;
  late DartToolBridge bridge;
  const tui = 'skin/TUI.json', qlinks = 'skin/Q-Links.json';

  setUp(() async {
    store = MemorySkinStore();
    bridge = DartToolBridge(store, SdkKit([]));
    await bridge.call('blankSkin', {'output': 'skin'});
  });

  Json read(String path) => jsonDecode(utf8.decode(store.files[path]!)) as Json;
  Future<void> save(String path, Json value) => store.write(path, utf8.encode(jsonEncode(value)));
  Future<Json> report() async => await bridge.call('validate', {'source': 'skin'}) as Json;
  Future<List<String>> paths() async {
    final result = await report();
    expect(result['valid'], isFalse);
    return [for (final d in result['diagnostics'] as List) d['path'] as String];
  }

  Json entry(String type, [Json? data]) => {
    'version': 2,
    'componentData': {
      'version': 1,
      'name': 'Control',
      'type': type,
      if (data != null) 'data': data,
    },
    'bounds': {
      'version': 1,
      'boundsType': 'Absolute',
      'bounds': '20 40 100 50',
      'acceptsHWFocus': 'No',
      'showWhenDataModelInvalid': 'Show',
      'whenVisible': 'Always',
    },
    'handle remapping': {'version': 1, 'map': []},
  };

  test('validation is revision-bound and never claims installation readiness', () async {
    expect(bridge.supports('validate'), isTrue);
    final before = await bridge.core.revision('skin');
    expect(await report(), {
      'valid': true,
      'diagnostics': isEmpty,
      'revision': before,
      'installable': false,
      'scope': 'native-structure',
    });
    expect(await bridge.core.revision('skin'), before);
  });

  test('a schema request cannot silently receive a structural check', () async {
    await expectLater(
      bridge.call('validate', {'source': 'skin', 'requireSchema': true}),
      throwsA(isA<BridgeException>()),
    );
  });

  test('duplicate positions, missing rows, bad directions and out-of-range Q-Links', () async {
    final q = read(qlinks);
    final rows = q['Screen Mode Q-Links']['map'] as List;
    rows[1]['Tab'] = 1;
    rows[1]['Bank Direction'] = 'Diagonal';
    rows[1]['Q-Links']['Q-Link 1'] = 4096;
    q['Program Mode Q-Links'].remove('Q-Link 16');
    await save(qlinks, q);
    expect(
      await paths(),
      containsAll([
        'Q-Links.json.Screen Mode Q-Links.map[1]',
        'Q-Links.json.Screen Mode Q-Links.map[1].Bank Direction',
        'Q-Links.json.Screen Mode Q-Links.map[1].Q-Links.Q-Link 1',
        'Q-Links.json.Program Mode Q-Links.Q-Link 16',
        'TUI.json.pageData.tabs[1]',
      ]),
    );
  });

  test('float tokens and invalid toggle and radio values are rejected even on web', () async {
    final doc = read(tui);
    doc['pageData']['tabs'][0]['componentDefinition']['componentsData'] = [
      entry('Button', {'buttonId': 'decimal', 'numButtonsInGroup': 3}),
      entry('Button', {'buttonId': 0, 'numButtonsInGroup': 1}),
      entry('Button', {'buttonId': 3, 'numButtonsInGroup': 3}),
      entry('EnvelopeOverlay', {'lineWidth': 'decimal'}),
      entry('Plotter', {'version': 1, 'dataHandle': 'Data', 'lineWidth': 'decimal'}),
    ];
    await store.write(tui, utf8.encode(jsonEncode(doc).replaceAll('"decimal"', '1.0')));
    final errors = await paths();
    expect(errors.where((p) => p.endsWith('.buttonId')), hasLength(3));
    expect(errors.where((p) => p.endsWith('.lineWidth')), hasLength(1));
  });

  test('imported definitions resolve, cycles and missing pictures are diagnosed', () async {
    final doc = read(tui);
    final page = doc['pageData'];
    final child = read(tui)['pageData']['tabs'][0]['componentDefinition'];
    page['componentDefinitions']['importFiles'] = ['defs_custom.json'];
    page['tabs'][0]['componentDefinition']['componentsData'] = [entry('Group')];
    await save(tui, doc);
    expect((await report())['valid'], isFalse);
    final imported = {
      'componentDefinitions': {
        'version': 2,
        'importFiles': [],
        'localComponentDefinitions': [
          {'key': 'Group', 'value': child},
        ],
      },
    };
    await save('skin/defs_custom.json', imported);
    expect((await report())['valid'], isTrue);
    child['componentsData'] = [
      entry('Group'),
      entry('Image', {'image': 'missing.png'}),
    ];
    await save('skin/defs_custom.json', imported);
    final errors = await paths();
    expect(errors.any((p) => p.endsWith('[Group]')), isTrue);
    expect(errors.any((p) => p.endsWith('.image')), isTrue);
  });

  test(
    'every SDK kit entry survives native validation including radio and multi-handle controls',
    () async {
      final kit = SdkKit.parse(await rootBundle.loadString('assets/sdk_widgets.json'));
      final doc = read(tui);
      expect(kit.widgets, isNotEmpty);
      doc['pageData']['tabs'][0]['componentDefinition']['componentsData'] = [
        for (final item in kit.widgets)
          ...kit.sdkEntries(item.id, [0, 0, item.width, item.height], <String>{}),
      ];
      await store.write(tui, dumpsBytes(fromPlain(doc)));
      final result = await report();
      expect(result['diagnostics'], isEmpty);
      expect(result['valid'], isTrue);
    },
  );

  test('direct, named, repeated and local handles survive validation', () async {
    final doc = read(tui);
    final widget = entry('Slider', {'version': 1, 'handleName': 'Data'});
    widget['bounds'].addAll({
      'version': 2,
      'additionalInvalidatingHandles': [
        'IndexedEnabling/2/3/Local/3/layer',
        'RangedEnabling/1/2/3/Parameter 4095',
      ],
    });
    widget['handle remapping']['map'] = [
      {'key': 'Data', 'value': 'WithName[Gain]/Parameter 0'},
      {'key': 'Offset', 'value': 'Parameter {Increment:Base=2,Step=-1,Offset=1}'},
      {'key': 'Named', 'value': 'Parameter/Named/Filter'},
      {'key': 'Slot *', 'value': 'Parameter *'},
    ];
    doc['pageData']['tabs'][0]['componentDefinition']['componentsData'] = [widget];
    await save(tui, doc);
    expect((await report())['diagnostics'], isEmpty);
  });

  test('invalid gates, aliases and unresolvable parameter indices identify the field', () async {
    final doc = read(tui);
    final widget = entry('Slider', {'version': 1, 'handleName': 'Parameter -1'});
    widget['bounds'].addAll({
      'version': 2,
      'additionalInvalidatingHandles': [
        'IndexedEnabling/3/3/Parameter 0',
        'RangedEnabling/1/1/3/Parameter 0',
        'IndexedEnabling/1/3/Local/2/layer',
        'NonZero/Parameter 0',
      ],
    });
    widget['handle remapping']['map'] = [
      {'key': 'Data', 'value': 'AsDB/Parameter 4096'},
      {'key': 'Data', 'value': 'FromGesture/Alias'},
    ];
    doc['pageData']['tabs'][0]['componentDefinition']['componentsData'] = [widget];
    await save(tui, doc);
    final errors = await paths();
    expect(errors.where((p) => p.contains('additionalInvalidatingHandles')), hasLength(4));
    expect(errors.where((p) => p.endsWith('.value')), hasLength(2));
    expect(errors.any((p) => p.endsWith('[1].key')), isTrue);
    expect(errors.any((p) => p.endsWith('.handleName')), isTrue);
  });

  test('unresolved overlay, malformed choices, hidden group and invalid rectangles', () async {
    final doc = read(tui);
    final page = doc['pageData'], tab = page['tabs'][0];
    final child = read(tui)['pageData']['tabs'][0]['componentDefinition'];
    page['componentDefinitions']['localComponentDefinitions'] = [
      {'key': 'Group', 'value': child},
      {'key': 'Label', 'value': child},
    ];
    page['replacementStrings'] = [
      {'key': 'Parameter 4096', 'value': []},
    ];
    tab['qlinkBoundsData'] = ['1 2 3 4e0'];
    tab['componentDefinition']['actions'] = [
      {
        'version': 1,
        'handler': 'Show Overlay',
        'additionalData': 'Missing',
        'onAction': 'Double Click',
        'handleName': 'Data',
      },
    ];
    final group = entry('Group', {'version': 1, 'handleName': 'Data'});
    group['bounds']['showWhenDataModelInvalid'] = 'Hide';
    group['handle remapping']['map'] = [
      {'key': 'H1', 'value': 'Parameter 1'},
    ];
    tab['componentDefinition']['componentsData'] = [group];
    await save(tui, doc);
    final errors = await paths();
    for (final suffix in [
      '[1].key',
      'replacementStrings[0].key',
      'replacementStrings[0].value',
      'qlinkBoundsData[0]',
      'actions[0].additionalData',
      'handle remapping.map',
    ]) {
      expect(errors.any((p) => p.endsWith(suffix)), isTrue, reason: suffix);
    }
  });

  test('Q-Link rows reject unknown fields and float tokens but accept unassigned slots', () async {
    final q = read(qlinks);
    final row = q['Screen Mode Q-Links']['map'][0];
    row['Q-Links']['Q-Link 1'] = 'decimal';
    row['Other'] = true;
    await store.write(qlinks, utf8.encode(jsonEncode(q).replaceAll('"decimal"', '0.0')));
    expect(
      await paths(),
      unorderedEquals([
        'Q-Links.json.Screen Mode Q-Links.map[0].Other',
        'Q-Links.json.Screen Mode Q-Links.map[0].Q-Links.Q-Link 1',
      ]),
    );
  });

  test('invalid JSON reports the path relative to the skin root', () async {
    await store.write(qlinks, utf8.encode('{'));
    expect(await paths(), contains('Q-Links.json'));
  });

  test('version 1 component definitions from third-party MPC skins pass validation', () async {
    final doc = read(tui);
    doc['pageData']['componentDefinitions']['localComponentDefinitions'] = [
      {
        'key': 'qLinkFrameOff',
        'value': {
          'version': 1,
          'actions': [],
          'backgroundData': {
            'version': 1,
            'focussed': {'version': 1, 'colour': '0', 'image': ''},
            'unfocussed': {'version': 1, 'colour': '0', 'image': ''},
          },
          'ignoreMousePresses': false,
          'componentsData': [
            {
              'version': 1,
              'componentData': {
                'version': 1,
                'name': 'bg',
                'type': 'Image',
                'data': {'version': 2, 'imageType': 'Regular', 'colour': 'ff000000', 'image': ''},
              },
              'bounds': {
                'version': 1,
                'acceptsHWFocus': 'No',
                'showWhenDataModelInvalid': 'Show',
                'whenVisible': 'Always',
                'boundsType': 'Absolute',
                'bounds': '0 0 100 100',
              },
            },
          ],
        },
      },
    ];
    await save(tui, doc);
    expect((await report())['diagnostics'], isEmpty);
  });

  test('version 4 component definitions with hideQLinkBounds pass validation', () async {
    final doc = read(tui);
    doc['pageData']['componentDefinitions']['localComponentDefinitions'] = [
      {
        'key': 'qLinkFrameOff',
        'value': {
          'version': 4,
          'actions': [],
          'backgroundData': {
            'version': 1,
            'focussed': {'version': 1, 'colour': '0', 'image': ''},
            'unfocussed': {'version': 1, 'colour': '0', 'image': ''},
          },
          'ignoreMousePresses': false,
          'disableCoarseDataWheel': false,
          'hideQLinkBounds': true,
          'componentsData': [],
        },
      },
    ];
    await save(tui, doc);
    expect((await report())['diagnostics'], isEmpty);
  });
}
