// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

// Helpers shared by the desktop renderer and the plugin preview provider.

import 'dart:isolate';
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'core/bridge_types.dart';
import 'core/skin_files.dart' as files;
import 'core/skin_store.dart';
import 'core/skin_store_io.dart';

/// [files.revision] reads and hashes every file of a skin, so a skin on disk is
/// hashed beside the UI isolate.
Future<String> backgroundRevision(SkinStore store, String source) {
  if (store is! IoSkinStore) return files.revision(store, source);
  final root = store.root;
  return Isolate.run(() => files.revision(IoSkinStore(root), source));
}

/// The folder holding a project's assets: `resources/` in the modular layout.
Future<String> skinAssetRoot(SkinStore store, String source) async =>
    await store.read(storeJoin(source, 'layout.json')) == null
    ? source
    : storeJoin(source, 'resources');

/// PNG bytes of [image].
Future<Uint8List> encodePng(ui.Image image) async {
  final png = await image.toByteData(format: ui.ImageByteFormat.png);
  if (png == null) throw const BridgeException('PNG encoding failed.');
  return Uint8List.sublistView(png);
}

/// Decodes premultiplied RGBA8888 pixels.
Future<ui.Image> decodePremultiplied(Uint8List rgba, int width, int height) async {
  final buffer = await ui.ImmutableBuffer.fromUint8List(rgba);
  try {
    final descriptor = ui.ImageDescriptor.raw(
      buffer,
      width: width,
      height: height,
      pixelFormat: ui.PixelFormat.rgba8888,
    );
    try {
      final codec = await descriptor.instantiateCodec();
      try {
        return (await codec.getNextFrame()).image;
      } finally {
        codec.dispose();
      }
    } finally {
      descriptor.dispose();
    }
  } finally {
    buffer.dispose();
  }
}
