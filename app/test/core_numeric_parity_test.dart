// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';

import 'package:crypto/crypto.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/lossless_json.dart';
import 'package:synthyboy_skin_studio/core/skin_edits.dart';
import 'package:synthyboy_skin_studio/core/skin_files.dart';
import 'package:synthyboy_skin_studio/core/skin_kit.dart';
import 'package:synthyboy_skin_studio/core/skin_store.dart';

void main() {
  test('unmodified number tokens survive a sibling edit and deep copy', () {
    final source = loads('{"id":7,"n":[-0,-0.0,1.00,1E+02,9007199254740993]}');
    final edited = deepCopy(source) as Obj;
    replace(edited, 'id', 8);
    expect(
      dumps(edited),
      '{\n "id": 8,\n "n": [\n  -0,\n  -0.0,\n  1.00,\n  1E+02,\n  9007199254740993\n ]\n}\n',
    );
    expect(get(source, 'id'), 7);
  });

  test('explicit floating values keep Python JSON notation on JS and native', () {
    expect(dumps(RawNumber.floating(31.0)), '31.0\n');
    expect(dumps(31), '31\n');
    expect(pythonFloatText(-0.0), '-0.0');
    expect(pythonFloatText(0.0001), '0.0001');
    expect(pythonFloatText(0.00001), '1e-05');
    expect(pythonFloatText(1.25e16), '1.25e+16');
    expect(() => RawNumber.floating(double.infinity), throwsA(isA<CoreError>()));
  });

  test('font height edits respect the UI double type and the integer bridge payload', () async {
    final kit = SdkKit.parse(r'''{
      "textStyle":{"font":{"name":"Roboto","style":"Regular","height":26.0}},
      "widgets":[{"id":"label-text","title":"Text","group":"Text","type":"Label","size":[100,40],
        "note":"Fixed text","section":"6.3","status":"well-trodden",
        "data":{"type":"Text","text":"Text","textStyle":"$textStyle"}}]
    }''');
    final store = MemorySkinStore();
    await newSkin(store, '/blank');
    final inserted = await applyEdits(
      store,
      kit,
      '/blank',
      '/source',
      await revision(store, '/blank'),
      0,
      0,
      [
        {
          'op': 'insertInstance',
          'template': {'sdk': 'label-text'},
          'rect': [0, 0, 100, 40],
        },
      ],
    );
    for (final asDouble in [true, false]) {
      final output = '/edited-$asDouble';
      await applyEdits(store, kit, '/source', output, inserted['revision'] as String, 0, 0, [
        {
          'op': 'setLabelFont',
          'index': 0,
          'name': 'Roboto',
          'style': 'Bold',
          'height': 31,
          if (asDouble) 'heightIsDouble': true,
        },
      ]);
      final text = utf8.decode((await store.read('$output/TUI.json'))!);
      expect(text, contains(asDouble ? '"height": 31.0\n' : '"height": 31\n'));
    }
    expect(await revision(store, '/source'), inserted['revision']);
  });

  test('detached geometry uses ties to even and preserves rounded float type', () {
    expect(detachedCoordinate(1.0625), '1.062');
    expect(detachedCoordinate(-1.0625), '-1.062');
    expect(detachedCoordinate(1.1875), '1.188');
    expect(detachedCoordinate(-1.1875), '-1.188');
    expect(detachedCoordinate(3.9999), '4.0');
    expect(detachedCoordinate(4.0), '4');
    expect(detachedCoordinate(-0.0001), '-0.0');
    expect(detachedCoordinate(-0.0), '0');
    expect(() => detachedCoordinate(double.nan), throwsA(isA<CoreError>()));
  });

  test('revision orders path segments by Unicode scalar and counts UTF-8 bytes', () async {
    final store = MemorySkinStore();
    // Python sorted(Path.rglob("*")), excluding directory entries.
    const expected = [
      'a/b.json',
      'a-b.json',
      'a.json',
      'z/é/q',
      'é.json',
      '\ue000.json',
      '🎛.json',
    ];
    for (final name in expected.reversed) {
      await store.write('/skin/$name', [42, 0, 255]);
    }
    final input = <int>[];
    for (final name in expected) {
      final bytes = utf8.encode(name);
      input.addAll([
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        bytes.length,
        ...bytes,
        ...sha256.convert([42, 0, 255]).bytes,
      ]);
    }
    expect(await revision(store, '/skin'), sha256.convert(input).toString());
  });
}
