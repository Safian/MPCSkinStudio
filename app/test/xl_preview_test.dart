// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/lossless_json.dart';

import '../tool/reference_xl/xl_device.dart';

import 'package:synthyboy_skin_studio/mpc/xl_plan.dart';
import 'package:synthyboy_skin_studio/mpc/xl_screen.dart';

import '../tool/reference_xl/xl_session.dart';

Uint8List bytes(String v) => Uint8List.fromList(utf8.encode(v));

void main() {
  test(
    'XL lock excludes concurrent owners and survives an interrupted client until timeout',
    () async {
      final tools = await Directory.systemTemp.createTemp('studio xl ');
      addTearDown(() => tools.delete(recursive: true));
      final folder = Directory('${tools.path}/DEVICE-LOCK-XL');
      final first = await acquireXlLock(tools);
      await expectLater(acquireXlLock(tools), throwsA(isA<CoreError>()));
      expect(folder.existsSync(), isTrue);
      await releaseXlLock(first);
      expect(folder.existsSync(), isFalse);
      final second = await acquireXlLock(tools);
      await second.stdin.close();
      expect(folder.existsSync(), isTrue);
      expect(await second.exitCode, 0);
      expect(folder.existsSync(), isFalse);
    },
    skip: !(Platform.isMacOS || Platform.isLinux),
    timeout: const Timeout(Duration(seconds: 90)),
  );

  test('a preview never replaces the initial snapshot and ordering is irrelevant', () {
    final before = {'A.png': bytes('original'), 'TUI.json': bytes('layout')};
    final hash = treeId(hashes(before));
    expect(treeId(hashes({'TUI.json': before['TUI.json']!, 'A.png': before['A.png']!})), hash);
    final after = treeId(hashes({...before, 'A.png': bytes('new')}));
    final session = XlSession('test', before, after, {'preview': true});
    expect(session.preview, isTrue);
    expect(session.changed, isTrue);
    expect(treeId(hashes(session.original)), hash);
  });
  test('absolute geometry changes exclude screen markers', () {
    Uint8List entry(String name, String rect) => bytes(
      jsonEncode({
        'componentData': {'name': name},
        'bounds': {'boundsType': 'Absolute', 'bounds': rect},
      }),
    );
    expect(
      visualContract(entry('level', '0 0 20 20')),
      visualContract(entry('level', '10 20 20 20')),
    );
    expect(
      visualContract(entry('marker', '0 0 20 20')),
      isNot(visualContract(entry('marker', '10 20 20 20'))),
    );
  });
  final original = {
    'TUI.json': bytes('{"colour":"fff2e3cb","handle":"Parameter 1"}'),
    'Q-Links.json': bytes('{"map":[]}'),
    'overlay_marker.png': bytes('protected'),
    'background.png': bytes('blue'),
  };
  final installed = original.map((name, data) => MapEntry(name, digest(data)));
  test('only visual changes and same-name PNG replacements are transferred', () {
    expect(delta(original, installed, original), isEmpty);
    final files = delta(
      {
        ...original,
        'TUI.json': bytes('{"colour":"ff00ffff","handle":"Parameter 1"}'),
        'background.png': bytes('red'),
      },
      installed,
      original,
    );
    expect(files.keys, unorderedEquals(['TUI.json', 'background.png']));
  });
  test('bindings, protected artwork, Q-Links and paths are guarded', () {
    for (final item in {
      'TUI.json': '{"handle":"Parameter 2"}',
      'overlay_marker.png': 'new',
      'Q-Links.json': '{"map":[1]}',
      '../file.png': 'x',
      'A;B.png': 'x',
    }.entries) {
      expect(
        () => delta({...original, item.key: bytes(item.value)}, installed, original),
        throwsA(isA<CoreError>()),
      );
    }
  });
  test('only a root background reference may be changed', () {
    Uint8List page(String name) => bytes(
      jsonEncode({
        'pageData': {
          'tabs': [
            {
              'componentDefinition': {
                'backgroundData': {
                  'focussed': {'image': name},
                  'unfocussed': {'image': ''},
                },
              },
            },
          ],
        },
      }),
    );
    expect(visualContract(page('')), visualContract(page('blue.png')));
    expect(visualContract(page('')), isNot(visualContract(page('sentinel.png'))));
  });
  test('incorrect or incomplete device screen cannot trigger a tap', () {
    expect(() => XlScreen.decode(bytes('800 1280 3200 XR24 0\n')), throwsA(isA<CoreError>()));
    final blank = XlScreen(Uint8List(1280 * 800 * 4));
    expect(blank.menu(true), isFalse);
    expect(blank.menu(false), isFalse);
    expect(blank.blankTrack, isFalse);
  });
}
