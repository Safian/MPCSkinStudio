// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/skin_store_io.dart';
import 'package:synthyboy_skin_studio/core/skin_validation.dart' as structure;
import 'package:path/path.dart' as p;
import 'package:synthyboy_skin_studio/core/bridge_types.dart';
import 'package:synthyboy_skin_studio/native_reference.dart';

void main() {
  late Directory root;
  setUp(() async {
    root = await Directory.systemTemp.createTemp('desktop-reference-');
  });
  tearDown(() async {
    await root.delete(recursive: true);
  });

  Future<void> put(String path, Json value) async {
    final file = File(p.join(root.path, path));
    await file.parent.create(recursive: true);
    await file.writeAsString(jsonEncode(value));
  }

  test('the complete native skin passes the installed reference schemas', () async {
    final store = IoSkinStore(Directory('..').absolute.path);
    final report = await structure.validate(store, '/skin');
    final result = await validateReferenceSchemas('..', store, '/skin', report);
    expect(result['scope'], 'reference-schema');
    expect(result['valid'], true, reason: (result['diagnostics'] as List).take(2).toString());
  });

  test('a schema violation rejects an otherwise valid layout', () async {
    final store = IoSkinStore(Directory('..').absolute.path);
    final report = await structure.validate(store, '/skin');
    expect(report['valid'], true);
    await put('schemas/skin-tui.schema.json', {
      'required': ['missingField'],
    });
    await put('schemas/skin-qlinks.schema.json', {'type': 'object'});
    final rejected = await validateReferenceSchemas(root.path, store, '/skin', report);
    expect(rejected['valid'], false);
    expect((rejected['diagnostics'] as List).first['path'], startsWith('TUI.json'));
  });

  test('catalogue respects pinned groups, rank, id and approval', () async {
    await put('components/native/catalog-order.json', {
      'first': ['z'],
      'last': ['a'],
    });
    for (final id in ['x', 'y', 'a', 'z', 'hidden', 'b']) {
      await put('components/native/$id/catalog.json', {
        'approved': id != 'hidden',
        'order': id == 'b' ? 8 : 1,
      });
    }
    final rows = await nativeCatalogue(root.path);
    expect(rows.map((item) => item['id']), ['z', 'x', 'y', 'b', 'a']);
    expect(rows.first['imageDirectory'], p.join(root.path, 'components', 'native', 'z', 'img'));
    expect(await nativeCatalogue(root.path, plain: true), isEmpty);
    expect(await nativeCatalogue(null), isEmpty);
  });

  test('a desktop release reads its bundled Studio skin', () async {
    const source = 'studio-reference';
    await expectLater(
      studioReference(root.path, temporaryRoot: root),
      throwsA(isA<BridgeException>()),
    );
    for (final file in ['TUI.json', 'Q-Links.json', 'colors.json']) {
      await put('$source/$file', {});
    }
    await expectLater(
      studioReference(root.path, temporaryRoot: root),
      throwsA(isA<BridgeException>()),
    );
    await put('$source/studio-package.json', {'id': 'studio'});
    final result = await studioReference(root.path, temporaryRoot: root);
    expect(result['source'], p.join(root.path, source));
  });
}
