// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:collection';

/// Bounded least-recently-used cache enforcing both entry count and byte budget.
class LruCache<K, V> {
  LruCache({
    required this.maxEntries,
    this.maxBytes,
    this.sizeOf,
    this.onEvict,
  }) : assert(maxEntries > 0),
       assert(maxBytes == null || sizeOf != null, 'Provide sizeOf when maxBytes is set.');

  final int maxEntries;
  final int? maxBytes;
  final int Function(V value)? sizeOf;
  final void Function(K key, V value)? onEvict;

  final LinkedHashMap<K, _CacheEntry<V>> _entries = LinkedHashMap<K, _CacheEntry<V>>();
  int _totalBytes = 0;

  int get length => _entries.length;
  int get totalBytes => _totalBytes;
  bool containsKey(K key) => _entries.containsKey(key);

  /// Returns the cached value and marks [key] as most recently used.
  V? get(K key) {
    final entry = _entries.remove(key);
    if (entry == null) return null;
    _entries[key] = entry;
    return entry.value;
  }

  /// Inserts or updates [key], evicting least-recently-used entries if needed.
  void put(K key, V value) {
    final bytes = sizeOf?.call(value) ?? 0;
    final previous = _entries.remove(key);
    if (previous != null) {
      _totalBytes -= previous.bytes;
    }

    // If a single item exceeds the entire byte budget, do not retain it.
    if (maxBytes != null && bytes > maxBytes!) {
      onEvict?.call(key, value);
      return;
    }

    _entries[key] = _CacheEntry<V>(value, bytes);
    _totalBytes += bytes;
    _evictIfNeeded();
  }

  /// Removes [key] and returns its value if present.
  V? remove(K key) {
    final entry = _entries.remove(key);
    if (entry == null) return null;
    _totalBytes -= entry.bytes;
    onEvict?.call(key, entry.value);
    return entry.value;
  }

  /// Clears all entries and invokes [onEvict] for each removed item.
  void clear() {
    if (_entries.isEmpty) return;
    final callback = onEvict;
    if (callback != null) {
      for (final entry in _entries.entries.toList()) {
        callback(entry.key, entry.value.value);
      }
    }
    _entries.clear();
    _totalBytes = 0;
  }

  void _evictIfNeeded() {
    while (_entries.length > maxEntries || (maxBytes != null && _totalBytes > maxBytes!)) {
      if (_entries.isEmpty) break;
      final oldestKey = _entries.keys.first;
      final oldest = _entries.remove(oldestKey)!;
      _totalBytes -= oldest.bytes;
      onEvict?.call(oldestKey, oldest.value);
    }
  }
}

class _CacheEntry<V> {
  const _CacheEntry(this.value, this.bytes);
  final V value;
  final int bytes;
}
