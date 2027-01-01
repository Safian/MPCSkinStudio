// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
@TestOn('posix')
library;

import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:path/path.dart' as p;
import 'package:tuiskindeck/core/lossless_json.dart';
import 'package:tuiskindeck/features/deck_agent/deck_local_paths_io.dart';

void main() {
  late Directory home;

  setUp(() async {
    home = await Directory.systemTemp.createTemp('deck_paths_');
    for (final dir in ['.ssh', 'Samples', 'Library/LaunchAgents', 'Library/CloudStorage/Drive']) {
      await Directory(p.join(home.path, dir)).create(recursive: true);
    }
  });
  tearDown(() => home.delete(recursive: true));

  Future<void> check(String path) =>
      requireAgentLocalPath(path, environment: {'HOME': home.path});

  test('ordinary folders are allowed, existing or not', () async {
    await check(p.join(home.path, 'Samples'));
    await check(p.join(home.path, 'Samples', 'new', 'kick.wav'));
    await check(p.join(home.path, 'Library', 'CloudStorage', 'Drive'));
    await check('/Volumes/Card/Samples');
  });

  test('hidden, library and home folders are refused', () async {
    await Link(p.join(home.path, 'Samples', 'keys')).create(p.join(home.path, '.ssh'));
    for (final path in [
      home.path,
      p.dirname(home.path),
      p.join(home.path, '.ssh', 'id_rsa'),
      p.join(home.path, 'Library', 'LaunchAgents'),
      p.join(home.path, 'Samples', '..', '.ssh'),
      p.join(home.path, 'Samples', 'keys', 'id_rsa'),
      '/etc/hosts',
      '/usr/local/bin/tool',
    ]) {
      await expectLater(check(path), throwsA(isA<CoreError>()), reason: path);
    }
  });

  test('a link inside the destination cannot carry a download out of it', () async {
    final samples = p.join(home.path, 'Samples');
    await Link(p.join(samples, 'agents')).create(p.join(home.path, 'Library', 'LaunchAgents'));
    await requireInsideLocalFolder(samples, p.join(samples, 'drums', 'kick.wav'));
    await expectLater(
      requireInsideLocalFolder(samples, p.join(samples, 'agents', 'run.plist')),
      throwsA(isA<CoreError>()),
    );
  });

  test('a link to a missing target is refused', () async {
    final samples = p.join(home.path, 'Samples');
    await Directory(samples).create(recursive: true);
    await Link(p.join(samples, 'gone')).create(p.join(home.path, 'elsewhere', 'missing'));
    await expectLater(
      requireInsideLocalFolder(samples, p.join(samples, 'gone', 'kick.wav')),
      throwsA(anything),
    );
  });
}
