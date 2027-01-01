// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';
import 'dart:io';

import 'package:path/path.dart' as p;
import 'package:path_provider/path_provider.dart';

import 'studio_log.dart';

const _maxLogBytes = 512 * 1024;
bool _initialized = false;
File? _logFile;
StudioLogEntry? _lastWritten;
Future<void> _writeChain = Future<void>.value();

/// Attaches a rolling file sink at `<Documents>/studio.log` so diagnostic logs
/// can be retrieved from iOS devices (`devicectl`) or desktop even in release builds.
Future<void> initStudioLogFile() async {
  if (_initialized || Platform.environment.containsKey('FLUTTER_TEST')) return;
  _initialized = true;
  try {
    final docs = await getApplicationDocumentsDirectory();
    final file = File(p.join(docs.path, 'studio.log'));
    _logFile = file;
    if (await file.exists() && await file.length() > _maxLogBytes) {
      final prev = File(p.join(docs.path, 'studio.prev.log'));
      try {
        if (await prev.exists()) await prev.delete();
        await file.rename(prev.path);
      } catch (_) {}
    }
    final header = '--- TUISkinDeck session ${DateTime.now().toIso8601String()} ---\n';
    await file.writeAsString(header, mode: FileMode.append, flush: true);
    StudioLog.addListener(_flushPending);
    _flushPending();
  } catch (_) {
    // Logging must never block app startup.
  }
}

void _flushPending() {
  final file = _logFile;
  if (file == null) return;
  final all = StudioLog.entries;
  if (all.isEmpty) return;
  var start = 0;
  final prev = _lastWritten;
  if (prev != null) {
    for (var i = all.length - 1; i >= 0; i--) {
      if (identical(all[i], prev)) {
        start = i + 1;
        break;
      }
    }
  }
  if (start >= all.length) return;
  final buf = StringBuffer();
  for (var i = start; i < all.length; i++) {
    buf.writeln(all[i].format());
  }
  _lastWritten = all.last;
  final chunk = buf.toString();
  _writeChain = _writeChain.then((_) async {
    try {
      await file.writeAsString(chunk, mode: FileMode.append, flush: true);
    } catch (_) {}
  });
}
