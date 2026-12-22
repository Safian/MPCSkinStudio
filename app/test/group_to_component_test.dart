// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/dart_bridge.dart';
import 'package:synthyboy_skin_studio/core/skin_core.dart';

void main() {
  late MemorySkinStore store;
  late DartToolBridge bridge;
  Json read(String folder) => jsonDecode(utf8.decode(store.files['$folder/TUI.json']!)) as Json;
  List controls(Json tui) =>
      tui['pageData']['tabs'][0]['componentDefinition']['componentsData'] as List;

  setUp(() async {
    store = MemorySkinStore();
    bridge = DartToolBridge(store, SdkKit([]));
    await bridge.call('blankSkin', {'output': 'input'});
    final doc = read('input');
    for (var i = 0; i < 2; i++) {
      controls(doc).add({
        'version': 2,
        'componentData': {
          'version': 1,
          'name': 'Button $i',
          'type': 'Button',
          'data': {
            'version': 2,
            'onImage': '',
            'offImage': '',
            'buttonId': 1,
            'numButtonsInGroup': 1,
            'handleName': i == 0 ? 'H1' : 'Parameter 8',
            'gestureBehaviour': 'Instant',
          },
        },
        'handle remapping': {
          'version': 1,
          'map': [
            if (i == 0) {'key': 'H1', 'value': 'Parameter 4'},
          ],
        },
        'bounds': {
          'version': 2,
          'additionalInvalidatingHandles': [],
          'acceptsHWFocus': 'No',
          'showWhenDataModelInvalid': 'Show',
          'whenVisible': 'Always',
          'boundsType': 'Absolute',
          'bounds': '${20 + i * 140} 50 120 56',
        },
      });
    }
    await store.write('input/TUI.json', utf8.encode(jsonEncode(doc)));
  });

  Future<void> edit(String source, String output, Json operation) async {
    await bridge.call('applyEdits', {
      'source': source,
      'output': output,
      'revision': await bridge.core.revision(source),
      'tab': 0,
      'screen': 0,
      'edits': [
        {'index': 0, ...operation},
      ],
    });
  }

  Future<void> group(String name) => edit('input', 'grouped', {
    'op': 'groupToComponent',
    'indices': [0, 1],
    'name': name,
  });

  test('group preserves local and direct bindings through detach', () async {
    await group('FilterPair');
    final instance = controls(read('grouped')).single;
    expect(instance['componentData']['data'], {'version': 1, 'handleName': 'Data'});
    expect(instance['bounds']['showWhenDataModelInvalid'], 'Show');
    expect(instance['bounds']['bounds'], '20 50 260 56');
    expect(instance['handle remapping']['map'], [
      {'key': 'H2', 'value': 'Parameter 4'},
      {'key': 'H3', 'value': 'Parameter 8'},
    ]);
    await edit('grouped', 'detached', {'op': 'detachInstance'});
    final original = controls(read('input')), restored = controls(read('detached'));
    expect(restored, hasLength(2));
    for (var i = 0; i < 2; i++) {
      expect(restored[i]['componentData']['data'], original[i]['componentData']['data']);
      expect(restored[i]['handle remapping'], original[i]['handle remapping']);
      expect(restored[i]['bounds'], original[i]['bounds']);
    }
    expect(store.files['detached/Q-Links.json'], store.files['input/Q-Links.json']);
  });

  test('grouping without a name gives each definition its own internal key', () async {
    await edit('input', 'grouped', {
      'op': 'groupToComponent',
      'indices': [0, 1],
    });
    await edit('grouped', 'nested', {
      'op': 'groupToComponent',
      'indices': [0],
    });

    final inner = controls(read('grouped')).single['componentData'];
    final nested = read('nested');
    final outer = controls(nested).single['componentData'];
    final definitions =
        nested['pageData']['componentDefinitions']['localComponentDefinitions'] as List;
    expect(outer['type'], isNot(inner['type']));
    expect(
      definitions.map((definition) => definition['key']),
      containsAll([inner['type'], outer['type']]),
    );
  });

  test('SDK builtins and templates cannot be shadowed', () async {
    for (final name in ['Button', 'sliderWithFocus', 'PanelMarker']) {
      await expectLater(group(name), throwsA(isA<BridgeException>()));
      expect(await store.exists('grouped'), isFalse);
    }
  });
}
