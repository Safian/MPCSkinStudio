// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:path/path.dart' as p;
import 'package:tuiskindeck/core/dart_bridge.dart';
import 'package:tuiskindeck/core/skin_core.dart';
import 'package:tuiskindeck/document.dart';
import 'package:tuiskindeck/parameter_settings.dart';
import 'package:tuiskindeck/platform/skin_store_default.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test('undo after taking the MPC skin brings the parameter settings back', () async {
    final root = await Directory.systemTemp.createTemp('studio-take-');
    addTearDown(() => root.delete(recursive: true));
    final skin = p.join(root.path, 'skin');
    final bridge = DartToolBridge(appStore, SdkKit([]));
    await bridge.call('blankSkin', {'output': skin});
    const level = ParameterSettings(
      name: 'Level', unit: '%', min: 0, max: 100, step: 1, value: 50, defaultValue: 50, choices: [],
    );
    final stored = ParameterSettings.encode({3: level});
    final manifest = File(p.join(root.path, 'project.json'));
    await manifest.writeAsString(jsonEncode({'id': 'x', 'format': 'native', 'parameterSettings': stored}));

    final doc = StudioDocument(bridge);
    addTearDown(doc.dispose);
    await doc.openSkinProject({
      'id': 'x',
      'name': 'Take',
      'format': 'native',
      'path': skin,
      'parameterSettings': stored,
    });
    expect(doc.error, isNull);
    final before = ParameterSettings.encode(doc.preview.settings);

    final tui = jsonDecode(await File(p.join(skin, 'TUI.json')).readAsString()) as Json;
    tui['pageData']['tabs'][0]['componentDefinition']['componentsData'] = <Object>[];
    await doc.takeMpcSkin(
      {'TUI.json': utf8.encode('${jsonEncode(tui)}\n ')},
      expectedRevision: doc.inspection!['revision'] as String,
    );
    expect(doc.error, isNull);
    expect(doc.preview.settings, isEmpty);
    expect(jsonDecode(await manifest.readAsString())['parameterSettings'], isEmpty);

    await doc.undo();
    expect(doc.error, isNull);
    expect(ParameterSettings.encode(doc.preview.settings), before);
  });
}
