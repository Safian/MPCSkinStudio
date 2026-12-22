// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:collection';

enum StudioLogLevel { info, warn, error }

class StudioLogEntry {
  const StudioLogEntry({
    required this.time,
    required this.level,
    required this.tag,
    required this.message,
    this.durationMs,
  });

  final DateTime time;
  final StudioLogLevel level;
  final String tag;
  final String message;
  final int? durationMs;

  String get timeLabel {
    final h = time.hour.toString().padLeft(2, '0');
    final m = time.minute.toString().padLeft(2, '0');
    final s = time.second.toString().padLeft(2, '0');
    final ms = time.millisecond.toString().padLeft(3, '0');
    return '$h:$m:$s.$ms';
  }

  String get levelLabel => switch (level) {
    StudioLogLevel.info => 'INFO',
    StudioLogLevel.warn => 'WARN',
    StudioLogLevel.error => 'ERR ',
  };

  String format() {
    final suffix = durationMs == null ? '' : ' (${durationMs}ms)';
    return '$timeLabel [$levelLabel] [$tag] $message$suffix';
  }
}

/// Lightweight in-memory ring buffer for runtime diagnostics and latency timings.
/// Pure Dart so core modules, plugins, and unit tests can all record events.
class StudioLog {
  StudioLog._();

  static const int maxEntries = 500;
  static final ListQueue<StudioLogEntry> _entries = ListQueue<StudioLogEntry>();
  static final Set<void Function()> _listeners = <void Function()>{};

  static List<StudioLogEntry> get entries => List.unmodifiable(_entries);
  static int get length => _entries.length;

  static void addListener(void Function() listener) => _listeners.add(listener);
  static void removeListener(void Function() listener) => _listeners.remove(listener);

  static void record(
    StudioLogLevel level,
    String tag,
    String message, {
    int? durationMs,
  }) {
    if (_entries.length >= maxEntries) _entries.removeFirst();
    _entries.addLast(
      StudioLogEntry(
        time: DateTime.now(),
        level: level,
        tag: tag,
        message: message,
        durationMs: durationMs,
      ),
    );
    for (final listener in List<void Function()>.of(_listeners)) {
      try {
        listener();
      } catch (_) {}
    }
  }

  static void info(String tag, String message, {int? durationMs}) =>
      record(StudioLogLevel.info, tag, message, durationMs: durationMs);

  static void warn(String tag, String message, {int? durationMs}) =>
      record(StudioLogLevel.warn, tag, message, durationMs: durationMs);

  static void error(String tag, String message, {Object? error, int? durationMs}) {
    final full = error == null ? message : '$message: $error';
    record(StudioLogLevel.error, tag, full, durationMs: durationMs);
  }

  static void clear() {
    if (_entries.isEmpty) return;
    _entries.clear();
    for (final listener in List<void Function()>.of(_listeners)) {
      try {
        listener();
      } catch (_) {}
    }
  }

  static List<StudioLogEntry> filtered({
    bool errorsOnly = false,
    Set<String>? tags,
  }) => [
    for (final entry in _entries)
      if ((!errorsOnly || entry.level != StudioLogLevel.info) &&
          (tags == null || tags.contains(entry.tag)))
        entry,
  ];

  static String dump({
    int? limit,
    bool errorsOnly = false,
    Set<String>? tags,
  }) {
    final list = filtered(errorsOnly: errorsOnly, tags: tags);
    final slice = limit != null && list.length > limit
        ? list.sublist(list.length - limit)
        : list;
    return slice.map((e) => e.format()).join('\n');
  }
}
