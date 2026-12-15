// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:typed_data';
import 'dart:ui' as ui;
import 'tool_bridge.dart';

Future<({Uint8List bytes,int width,int height})> normalizeArtwork(Uint8List bytes) async {
    final buffer = await ui.ImmutableBuffer.fromUint8List(bytes);
    ui.ImageDescriptor? descriptor;
    try {
      descriptor = await ui.ImageDescriptor.encoded(buffer);
      if (descriptor.width * descriptor.height > 16000000) {
        throw const BridgeException('Image exceeds decoded pixel limit.');
      }
      final codec = await descriptor.instantiateCodec();
      try {
        if (codec.frameCount != 1) throw const BridgeException('Expected a static image.');
        final frame = await codec.getNextFrame();
        try {
          final png = await frame.image.toByteData(format:ui.ImageByteFormat.png);
          if (png == null) throw const BridgeException('Could not encode PNG.');
          return (bytes:png.buffer.asUint8List(png.offsetInBytes,png.lengthInBytes),width:descriptor.width,height:descriptor.height);
        } finally { frame.image.dispose(); }
      } finally { codec.dispose(); }
    } finally { descriptor?.dispose(); buffer.dispose(); }
  }
