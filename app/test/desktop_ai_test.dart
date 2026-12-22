// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/dart_bridge.dart';
import 'package:synthyboy_skin_studio/core/desktop_ai.dart';
import 'package:synthyboy_skin_studio/core/skin_core.dart';
import 'package:synthyboy_skin_studio/core/skin_edit_palette.dart';
import 'package:synthyboy_skin_studio/core/skin_document.dart' show instanceFactory;

void main() {
  test('draft keeps the base snapshot and accepts only its catalogue digest', () async {
    final store = MemorySkinStore();
    final bridge = DartToolBridge(store, SdkKit([]));
    final ai = DesktopAi(store, bridge.call);
    await bridge.call('blankSkin', {'output': 'skin'});
    final base = await bridge.core.revision('skin');
    final context = await ai.call('aiContext', {'query': 'new screen', 'source': 'skin'});
    final args = <String, dynamic>{
      'source': 'skin',
      'output': 'draft',
      'revision': base,
      'catalogueDigest': context['digest'],
      'screens': [
        {'name': 'AI draft', 'tab': 2, 'placements': [], 'qlinks': []},
      ],
    };
    await expectLater(
      ai.call('aiNewScreens', {...args, 'catalogueDigest': 'wrong'}),
      throwsA(isA<BridgeException>()),
    );
    expect(await store.exists('draft'), isFalse);
    final draft = await ai.call('aiNewScreens', args);
    expect(draft['baseRevision'], base);
    expect(draft['revision'], isNot(base));
    expect((draft['screens'] as List).single['name'], 'AI draft');
    expect(await bridge.core.revision('skin'), base);
    expect(await bridge.core.revision('draft'), draft['revision']);
  });

  test('fractional draft geometry rounds to the same positive pixel bounds', () {
    expect(aiPixelRect([-2.5, 3.5, 22.8, 41.5]), [-2, 4, 23, 42]);
    expect(() => aiPixelRect([0, 0, .5, 4]), throwsA(isA<BridgeException>()));
    expect(() => aiPixelRect([0, double.infinity, 3, 4]), throwsA(isA<BridgeException>()));
  });

  test('fractional model proposal moves a real native control', () async {
    final store = MemorySkinStore();
    final kit = SdkKit.parse(await File('assets/sdk_widgets.json').readAsString());
    final bridge = DartToolBridge(store, kit);
    final ai = DesktopAi(store, bridge.call);
    await bridge.call('blankSkin', {'output': 'blank'});
    final blank = await bridge.core.revision('blank');
    final base = await bridge.call('applyEdits', {
      'source': 'blank',
      'output': 'skin',
      'revision': blank,
      'tab': 0,
      'screen': 0,
      'edits': [
        {
          'op': 'placeElements',
          'parts': [
            {
              'sdk': 'label-text',
              'rect': [24, 24, 100, 40],
              'height': 18,
              'colour': 'ffffffff',
              'text': 'Label',
            },
            {
              'sdk': 'label-text',
              'rect': [24, 88, 100, 40],
              'height': 18,
              'colour': 'ffffffff',
              'text': 'Second label',
            },
          ],
        },
      ],
    }) as Json;
    final factory = await instanceFactory(store, 'skin', generic: true);
    final variants = (factory['variants'] as List).cast<Json>();
    expect(variants.map((variant) => variant['index']), [0, 1]);
    expect(variants.first, contains('bindings'));
    final context = await ai.call('aiContext', {'query': 'move label', 'source': 'skin'});
    final draft = await ai.call('aiDraft', {
      'source': 'skin',
      'output': 'draft',
      'revision': base['revision'],
      'catalogueDigest': context['digest'],
      'batches': [
        {
          'tab': 0,
          'screen': 0,
          'edits': [
            {
              'op': 'setBounds',
              'index': 0,
              'rect': [12.5, 27.5, 104.1, 41.9],
            },
          ],
        },
      ],
    });
    final applied = (draft['batches'] as List).single['edits'] as List;
    expect(applied.single['rect'], [12, 28, 104, 42]);
    final projection =
        await bridge.call('renderProjection', {'source': 'draft', 'tab': 0, 'screen': 0}) as Json;
    final node = (projection['nodes'] as List).first as Json;
    expect(node['localRect'], [12, 28, 104, 42]);
    expect(await bridge.core.revision('skin'), base['revision']);
  });

  test('desktop palette edits preserve inheritance and source revision', () async {
    final store = MemorySkinStore();
    final bridge = DartToolBridge(store, SdkKit([]));
    await bridge.call('blankSkin', {'output': 'skin'});
    final base = await bridge.core.revision('skin');
    final palette = <String, dynamic>{
      'version': 1,
      'colors': <String, dynamic>{'background': '#111111', 'text': '#eeeeee'},
      'variants': <String, dynamic>{
        'base': <String, dynamic>{'background': '#000000'},
        'alternate': <String, dynamic>{'extends': 'base', 'text': '#ffcc00'},
      },
    };
    final result = await applyDocumentPalette(store, 'skin', palette, [
      {'op': 'setPalettePreset', 'preset': 'alternate'},
    ]);
    expect(result, {'background': '#000000', 'text': '#ffcc00'});
    expect(await bridge.core.revision('skin'), isNot(base));
    final info = await documentPaletteInfo(store, 'skin', palette);
    expect(info['authored'], isTrue);
    expect(info['mapping'], {'111111': '000000', 'eeeeee': 'ffcc00'});
    expect(palette['colors'], {'background': '#111111', 'text': '#eeeeee'});
  });
}
