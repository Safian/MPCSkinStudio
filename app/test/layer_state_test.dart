// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';

import 'package:flutter_test/flutter_test.dart';
import 'package:tuiskindeck/core/dart_bridge.dart';
import 'package:tuiskindeck/core/skin_core.dart';
import 'package:tuiskindeck/document.dart';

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
    for (var i = 0; i < 4; i++) {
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
    await store.write('input/Thumbs.db', [0]);
    await store.write('input/README.md', utf8.encode('Notes'));
  });

  test('files that are not part of a skin do not block editing', () async {
    final revision = await bridge.core.revision('input');
    await store.delete('input/Thumbs.db');
    expect(await bridge.core.revision('input'), revision);
    await bridge.call('applyEdits', {
      'source': 'input',
      'output': 'edited',
      'revision': revision,
      'tab': 0,
      'screen': 0,
      'edits': [
        {'op': 'removeInstance', 'index': 0},
      ],
    });
    expect(controls(read('edited')), hasLength(3));
    expect(store.files.keys, isNot(contains('edited/README.md')));
  });

  test('locked layers follow their control through edits and undo', () async {
    final document = StudioDocument(bridge);
    addTearDown(document.dispose);
    await document.open('input');
    expect(document.error, isNull);

    document.setLayersLocked(['root/2'], true);
    document.selectNode('root/0');
    await document.removeSelected();
    expect(document.error, isNull);
    expect(document.lockedLayers, {'root/1'});

    await document.undo();
    expect(document.lockedLayers, {'root/2'});
    await document.redo();
    expect(document.lockedLayers, {'root/1'});
  });

  test('removing or duplicating several controls is one undo step', () async {
    final document = StudioDocument(bridge);
    addTearDown(document.dispose);
    await document.open('input');

    document.setLayersLocked(['root/3'], true);
    document.selectNode('root/0');
    document.selectNode('root/1', toggle: true);
    await document.removeSelected();
    expect(document.error, isNull);
    expect(document.nodes, hasLength(2));
    expect(document.historyCursor, 1);
    expect(document.historyEntries, hasLength(2));
    expect(document.lockedLayers, {'root/1'});

    await document.undo();
    expect(document.nodes, hasLength(4));
    expect(document.lockedLayers, {'root/3'});
    await document.redo();
    expect(document.nodes, hasLength(2));
    expect(document.lockedLayers, {'root/1'});

    document.selectNode('root/0');
    document.selectNode('root/1', toggle: true);
    await document.duplicateSelected();
    expect(document.error, isNull);
    expect(document.nodes, hasLength(4));
    expect(document.historyCursor, 2);
    await document.undo();
    expect(document.nodes, hasLength(2));
  });

  test('the oldest steps beyond the limit are forgotten', () async {
    final document = StudioDocument(bridge);
    addTearDown(document.dispose);
    await document.open('input');
    for (var i = 0; i < 3; i++) {
      document.selectNode('root/0');
      await document.removeSelected();
    }
    await document.limitHistory(2);
    expect(document.historyEntries, hasLength(2));
    expect(document.historyCursor, 1);
    await document.undo();
    expect(document.error, isNull);
    expect(document.nodes, hasLength(2));
    expect(document.canUndo, isFalse);
    await document.redo();
    expect(document.nodes, hasLength(1));
  });

  test('locked layers above an inserted control keep their lock', () async {
    final doc = read('input');
    (controls(doc)[3]['componentData'] as Map)['name'] = 'Touch marker';
    await store.write('input/TUI.json', utf8.encode(jsonEncode(doc)));
    final inserted = await bridge.call('applyEdits', {
      'source': 'input',
      'output': 'edited',
      'revision': await bridge.core.revision('input'),
      'tab': 0,
      'screen': 0,
      'edits': [
        {
          'op': 'insertInstance',
          'template': {'tab': 0, 'screen': 0, 'index': 0},
          'rect': [20, 200, 120, 56],
        },
      ],
    }) as Json;
    // The new control goes below the protected layer, which moves up by one.
    expect(inserted['layersInsertedAt'], 3);
    expect((controls(read('edited')).last['componentData'] as Map)['name'], 'Touch marker');
  });
}
