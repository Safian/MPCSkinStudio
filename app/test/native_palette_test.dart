// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:path/path.dart' as p;
import 'package:synthyboy_skin_studio/core/bridge_types.dart';
import 'package:synthyboy_skin_studio/core/native_palette.dart';
import 'package:synthyboy_skin_studio/core/skin_files.dart';
import 'package:synthyboy_skin_studio/core/skin_store_io.dart';

void main() {
  late Directory root;
  late String source;
  late Json args;
  const links = '{"colour":"ff112233"}';
  const skin = '{"pageData":{"colour":"70112233","text":"70112233","fillColour":"80abcdef"}}';
  const palette = {
    'version': 1,
    'colors': {'a': '#000102', 'b': '#ffffff', 'c': '#121212'},
    'extra': {'opacity': 0.8},
  };

  setUp(() async {
    root = await Directory.systemTemp.createTemp('studio-palette-');
    source = (await Directory(p.join(root.path, 'skin')).create()).path;
    final components = await Directory(p.join(root.path, 'components')).create();
    await File(p.join(components.path, 'colors.json')).writeAsString(
      jsonEncode({
        'version': 1,
        'colors': {'a': '#112233', 'b': '#abcdef', 'c': '#ABCDEF'},
        'variants': {'dark': {}},
      }),
    );
    await File(p.join(source, 'TUI.json')).writeAsString(skin);
    await File(p.join(source, 'Q-Links.json')).writeAsString(links);
    await File(p.join(source, 'colors.json')).writeAsString(jsonEncode(palette));
    await File(p.join(source, 'marker.png')).writeAsBytes([1, 2, 3]);
    args = {
      'source': source,
      'output': p.join(root.path, 'output'),
      'revision': await revision(IoSkinStore(), source),
    };
  });

  tearDown(() => root.delete(recursive: true));

  test('reference roles and authored palettes stay separate and output is exclusive', () async {
    expect((await nativePalette('colourRoles', {}, root.path))['a'], '#112233');
    final result = await nativePalette('exportPalette', args, root.path);
    expect(jsonDecode(await File(result['output'] as String).readAsString()), palette);
    await expectLater(
      nativePalette('exportPalette', args, root.path),
      throwsA(isA<BridgeException>()),
    );
  });

  test(
    'draft changes only unambiguous colour fields and retains alpha, artwork and bindings',
    () async {
      final result = await nativePalette('renderPaletteDraft', args, root.path);
      final report = result['report'] as Json;
      expect(report['ambiguousReferenceColours'], ['abcdef']);
      expect(report['installable'], false);
      File file(String name) => File(p.join(result['output'] as String, 'Plugin Skins', name));
      final page = jsonDecode(await file('TUI.json').readAsString())['pageData'];
      expect(page, {'colour': '70000102', 'text': '70112233', 'fillColour': '80abcdef'});
      expect(await file('Q-Links.json').readAsString(), links);
      expect(await file('marker.png').readAsBytes(), [1, 2, 3]);
      expect(await revision(IoSkinStore(), source), args['revision']);
    },
  );

  test('a palette cannot be exported inside its source or from a stale revision', () async {
    await expectLater(
      nativePalette('exportPalette', {...args, 'output': p.join(source, 'copy.json')}, root.path),
      throwsA(isA<BridgeException>()),
    );
    await File(p.join(source, 'colors.json')).delete();
    await expectLater(
      nativePalette('renderPaletteDraft', args, root.path),
      throwsA(isA<BridgeException>()),
    );
    expect(await Directory(args['output'] as String).exists(), false);
  });
}
