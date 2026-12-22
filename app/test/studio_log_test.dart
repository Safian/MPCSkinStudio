// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/studio_log.dart';

void main() {
  setUp(StudioLog.clear);

  test('ring buffer caps at maxEntries and preserves newest entries', () {
    for (var i = 0; i < StudioLog.maxEntries + 25; i++) {
      StudioLog.info('play', 'event $i', durationMs: i);
    }
    expect(StudioLog.length, StudioLog.maxEntries);
    expect(StudioLog.entries.first.message, 'event 25');
    expect(StudioLog.entries.last.message, 'event ${StudioLog.maxEntries + 24}');
    expect(StudioLog.entries.last.format(), contains('(${StudioLog.maxEntries + 24}ms)'));
  });

  test('filtering and listeners work for errors and tags', () {
    var notifications = 0;
    void listener() => notifications++;
    StudioLog.addListener(listener);
    addTearDown(() => StudioLog.removeListener(listener));

    StudioLog.info('import', 'started');
    StudioLog.warn('catalogue', 'skipped P641');
    StudioLog.error('ssh', 'timeout', error: 'deadline exceeded', durationMs: 3000);

    expect(notifications, 3);
    expect(StudioLog.filtered(errorsOnly: true).map((e) => e.tag), ['catalogue', 'ssh']);
    expect(StudioLog.filtered(tags: const {'import', 'catalogue'}).length, 2);
    expect(StudioLog.dump(limit: 1), contains('[ERR ] [ssh] timeout: deadline exceeded (3000ms)'));

    StudioLog.clear();
    expect(StudioLog.length, 0);
    expect(notifications, 4);
  });
}
