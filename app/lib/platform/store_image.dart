// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A picture of the open skin, read as bytes from the skin store (a file on desktop and iPhone, IndexedDB in the browser).
import 'dart:typed_data';

import 'package:flutter/widgets.dart';

import '../core/skin_store.dart';
import '../runtime/lru_cache.dart';
import 'skin_store_default.dart';

/// The revision of the open document; cached pictures are valid for one revision only.
String assetRevision = '';
final LruCache<String, MemoryImage?> _cache = LruCache<String, MemoryImage?>(
  maxEntries: 256,
  maxBytes: 64 * 1024 * 1024, // 64 MB cap prevents unbounded memory growth.
  sizeOf: (img) => img?.bytes.lengthInBytes ?? 64,
);
final Map<String, Future<MemoryImage?>> _inFlight = <String, Future<MemoryImage?>>{};
String _cachedRevision = '';

void _syncRevision() {
  if (_cachedRevision != assetRevision) {
    _cache.clear();
    _inFlight.clear();
    _cachedRevision = assetRevision;
  }
}

Future<MemoryImage?> _load(String path) {
  _syncRevision();
  if (_cache.containsKey(path)) return Future<MemoryImage?>.value(_cache.get(path));
  final revision = _cachedRevision;
  return _inFlight.putIfAbsent(path, () {
    return appStore.read(path).then((bytes) {
      _inFlight.remove(path);
      final provider = bytes == null ? null : MemoryImage(bytes);
      if (_cachedRevision == revision) {
        _cache.put(path, provider);
      }
      return provider;
    }, onError: (Object error, StackTrace stack) {
      _inFlight.remove(path);
      return Future<MemoryImage?>.error(error, stack);
    });
  });
}

/// Grid tiles release their pictures when scrolled away. They must not
/// populate the open editor's revision cache with other projects' artwork.
class ThumbnailImages extends InheritedWidget {
  ThumbnailImages({super.key, required super.child});
  final _images = <String, Future<MemoryImage?>>{};

  Future<MemoryImage?> load(String path) => _images.putIfAbsent(
    path,
    () => appStore.read(path).then((b) => b == null ? null : MemoryImage(b)),
  );

  @override
  bool updateShouldNotify(ThumbnailImages oldWidget) => false;
}

class StoreImage extends StatelessWidget {
  const StoreImage(this.path, {super.key, this.fit = BoxFit.fill, this.height});
  final String path;
  final BoxFit fit;
  final double? height;

  @override
  Widget build(BuildContext context) {
    final thumbnail = context.dependOnInheritedWidgetOfExactType<ThumbnailImages>();
    if (thumbnail != null) {
      return FutureBuilder<MemoryImage?>(
        key: ObjectKey(thumbnail),
        future: thumbnail.load(path),
        builder: (_, snapshot) =>
            snapshot.data == null ? const SizedBox.shrink() : _image(snapshot.data!),
      );
    }
    _syncRevision();
    final cached = _cache.containsKey(path) ? _cache.get(path) : null;
    if (cached != null) return _image(cached);
    return FutureBuilder<MemoryImage?>(
      key: ValueKey((assetRevision, path)),
      future: _load(path),
      builder: (_, snapshot) =>
          snapshot.data == null ? const SizedBox.shrink() : _image(snapshot.data!),
    );
  }

  Widget _image(MemoryImage provider) => Image(
    image: provider,
    fit: fit,
    height: height,
    filterQuality: path.contains('/rotary_') ? FilterQuality.high : FilterQuality.medium,
    gaplessPlayback: true,
    errorBuilder: (_, __, ___) => const SizedBox.shrink(),
  );
}

/// The store path of [name] inside [root], or null when it would leave the folder.
String? assetPath(String root, Object? name) {
  if (name is! String || name.isEmpty || name.startsWith('/')) return null;
  final target = storePath('$root/$name');
  return storeWithin(storePath(root), target) && target != storePath(root) ? target : null;
}
