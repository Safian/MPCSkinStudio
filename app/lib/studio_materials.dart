// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:ffi';
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:ffi/ffi.dart';

@Native<Void Function(Pointer<Uint8>, Pointer<Uint8>, Uint32, Uint32, Int32, Int32, Int32)>(
  symbol: 'studio_dial',
)
external void _dial(
  Pointer<Uint8> out,
  Pointer<Uint8> face,
  int body,
  int accent,
  int ticks,
  int side,
  int frames,
);

@Native<Void Function(Pointer<Uint8>, Int32, Int32, Uint32, Uint32, Int32)>(symbol: 'studio_switch')
external void _switch(Pointer<Uint8> out, int width, int height, int body, int accent, int active);

Future<Uint8List> _png(int width, int height, void Function(Pointer<Uint8>) draw) async {
  final pixels = calloc<Uint8>(width * height * 4);
  try {
    draw(pixels);
    final buffer = await ui.ImmutableBuffer.fromUint8List(pixels.asTypedList(width * height * 4));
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
          final image = (await codec.getNextFrame()).image;
          try {
            final bytes = await image.toByteData(format: ui.ImageByteFormat.png);
            if (bytes == null) throw StateError('Could not encode control artwork.');
            return Uint8List.sublistView(bytes);
          } finally {
            image.dispose();
          }
        } finally {
          codec.dispose();
        }
      } finally {
        descriptor.dispose();
      }
    } finally {
      buffer.dispose();
    }
  } finally {
    calloc.free(pixels);
  }
}

const dialFrames = 41;
const _side = 96;

Future<Uint8List> dialArtwork(int body, int accent, int ticks, Uint8List? face) async {
  Pointer<Uint8> texture = nullptr;
  try {
    if (face != null) {
      final codec = await ui.instantiateImageCodec(face, targetWidth: _side, targetHeight: _side);
      try {
        final image = (await codec.getNextFrame()).image;
        try {
          // Validate decoded image dimensions match expected _side x _side.
          if (image.width != _side || image.height != _side) {
            throw StateError(
              'Dial face decoded to ${image.width}x${image.height}, expected ${_side}x$_side.',
            );
          }
          final data = await image.toByteData(format: ui.ImageByteFormat.rawStraightRgba);
          if (data == null) throw StateError('Could not read the generated dial texture.');
          final expectedBytes = _side * _side * 4;
          // Guard against overflow: _side is const 96, so this always fits,
          // but use int64 arithmetic to future-proof against changes.
          if (expectedBytes <= 0) {
            throw StateError('Dial image dimensions would overflow.');
          }
          if (data.lengthInBytes != expectedBytes) {
            throw StateError(
              'Dial face byte length $expectedBytes differs from decoded length ${data.lengthInBytes}.',
            );
          }
          texture = calloc<Uint8>(data.lengthInBytes);
          texture.asTypedList(data.lengthInBytes).setAll(0, Uint8List.sublistView(data));
        } finally {
          image.dispose();
        }
      } finally {
        codec.dispose();
      }
    }
    return await _png(
      _side,
      _side * dialFrames,
      (out) => _dial(out, texture, body, accent, ticks, _side, dialFrames),
    );
  } finally {
    if (texture != nullptr) calloc.free(texture);
  }
}

Future<Uint8List> switchArtwork(int width, int height, int body, int accent, bool active) =>
    _png(width, height, (out) => _switch(out, width, height, body, accent, active ? 1 : 0));
