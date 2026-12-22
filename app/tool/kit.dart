// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
// Native CLI for the editor's Dart core. No separate parser or widget model.
import 'dart:convert';
import 'dart:io';

import 'package:path/path.dart' as p;
import 'package:synthyboy_skin_studio/core/lossless_json.dart';
import 'package:synthyboy_skin_studio/core/skin_core.dart';
import 'package:synthyboy_skin_studio/core/skin_store_io.dart';

const usage = '''mpcskin roundtrip FILE
mpcskin new OUTPUT
mpcskin revision SOURCE
mpcskin catalogue WIDGETS
mpcskin insert WIDGETS SOURCE OUTPUT ID X Y WIDTH HEIGHT [TAB SCREEN]''';

Future<String> sourceFolder(String path) async {
  final dir = Directory(p.normalize(p.absolute(path)));
  if (await FileSystemEntity.type(dir.path, followLinks: false) != FileSystemEntityType.directory) {
    throw const FormatException('Choose an existing directory, not a link.');
  }
  await for (final entity in dir.list(recursive: true, followLinks: false)) {
    if (entity is Link) throw FormatException('Unsupported link: ${entity.path}');
  }
  return dir.resolveSymbolicLinks();
}

Future<void> publishNew(
  IoSkinStore store,
  String output,
  String? source,
  Future<void> Function(String) build,
) async {
  final destination = Directory(p.normalize(p.absolute(output)));
  if (await FileSystemEntity.type(destination.path, followLinks: false) !=
      FileSystemEntityType.notFound) {
    throw const FormatException('Choose a new output directory.');
  }
  var existing = destination.parent;
  while (!await existing.exists()) {
    if (existing.path == existing.parent.path) {
      throw const FormatException('Missing output volume.');
    }
    existing = existing.parent;
  }
  final real = await existing.resolveSymbolicLinks();
  if (source != null &&
      storeWithin(storePath(source).toLowerCase(), storePath(real).toLowerCase())) {
    throw const FormatException('Output must be outside the source tree.');
  }
  final temp = await Directory.systemTemp.createTemp('mpcskin-kit-');
  try {
    final stage = p.join(temp.path, 'skin');
    await build(stage);
    await store.copyTree(stage, destination.path);
  } finally {
    await temp.delete(recursive: true);
  }
}

Future<void> main(List<String> args) async {
  try {
    final store = IoSkinStore();
    if (args.length == 1 && args.first == '--help') {
      stdout.writeln(usage);
      return;
    }
    if (args.length < 2) throw const FormatException(usage);
    final command = args.first;
    final inserting = command == 'insert';
    if (inserting ? args.length != 9 && args.length != 11 : args.length != 2) {
      throw const FormatException(usage);
    }
    final kit = inserting || command == 'catalogue'
        ? SdkKit.parse(await File(args[1]).readAsString())
        : SdkKit([]);
    final core = SkinCore(store, kit);
    switch (command) {
      case 'roundtrip':
        stdout.add(dumpsBytes(parseLossless(await File(args[1]).readAsString())));
      case 'catalogue':
        stdout.add(utf8.encode('${jsonEncode(await core.call('kitCatalogue'))}\n'));
      case 'new':
        await publishNew(store, args[1], null, (stage) async {
          await core.call('blankSkin', {'output': stage});
        });
      case 'revision':
        stdout.writeln(await core.revision(await sourceFolder(args[1])));
      case 'insert':
        final source = await sourceFolder(args[2]);
        final rect = args.sublist(5, 9).map(int.parse).toList();
        await publishNew(store, args[3], source, (stage) async {
          await core.call('applyEdits', {
            'source': source,
            'output': stage,
            'revision': await core.revision(source),
            'tab': args.length == 11 ? int.parse(args[9]) : 0,
            'screen': args.length == 11 ? int.parse(args[10]) : 0,
            'edits': [
              {
                'op': 'insertInstance',
                'template': {'sdk': args[4]},
                'rect': rect,
              },
            ],
          });
        });
      default:
        throw const FormatException(usage);
    }
  } catch (error) {
    stderr.writeln(error is FormatException ? error.message : error);
    exitCode = 1;
  }
}
