// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:path/path.dart' as p;
import 'package:synthyboy_skin_studio/core/dart_bridge.dart';
import 'package:synthyboy_skin_studio/core/skin_kit.dart';
import 'package:synthyboy_skin_studio/core/skin_store.dart';
import 'package:synthyboy_skin_studio/document.dart';
import 'package:synthyboy_skin_studio/mpc/xl_touch_route.dart';

void main() {
  test('XL Cutoff resolves only to the native Filter 1 knob in the shipped geometry', () async {
    final store = MemorySkinStore();
    final skin = Directory('../skin');
    await for (final entity in skin.list(recursive: true)) {
      if (entity is File && entity.path.endsWith('.json')) {
        await store.writeNew(
          'skin/${p.relative(entity.path, from: skin.path)}',
          await entity.readAsBytes(),
        );
      }
    }
    final kit = SdkKit.parse(await File('assets/sdk_widgets.json').readAsString());
    final doc = StudioDocument(DartToolBridge(store, kit));
    addTearDown(doc.dispose);
    await doc.open('skin');
    expect(doc.error, isNull);
    final filter = doc.screens.singleWhere((screen) => screen['name'] == 'Filter 1');
    await doc.selectScreen(filter);
    expect(isXlFilterScreen(doc), isFalse);
    doc.projection!['touchControls'] = {
      'cutoff': [33, 304],
    };
    expect(isXlFilterScreen(doc), isTrue);
    final anchors = doc.nodes.map((node) => xlFilterCutoffAnchor(doc, node)).nonNulls.toSet();
    expect(anchors, {(63, 638)});
    final dial = doc.nodes.firstWhere((node) => xlFilterCutoffAnchor(doc, node) != null);
    expect(xlFilterCutoffAnchor(doc, {...dial, 'previewParameter': 304}), (63, 638));
    expect(xlFilterCutoffAnchor(doc, {...dial, 'previewParameter': 305}), isNull);
    await doc.selectScreen(doc.screens.singleWhere((screen) => screen['name'] == 'Filter 2'));
    expect(doc.nodes.map((node) => xlFilterCutoffAnchor(doc, node)).nonNulls, isEmpty);
  });
}
