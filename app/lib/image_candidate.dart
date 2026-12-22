// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:typed_data';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'tool_bridge.dart';

Future<({Uint8List bytes, int width, int height})> normalizeArtwork(
  Uint8List bytes, {
  (int width, int height)? cover,
}) async {
  if (cover != null && (cover.$1 <= 0 || cover.$2 <= 0 || cover.$1 * cover.$2 > 16000000)) {
    throw const BridgeException('The requested artwork dimensions are invalid.');
  }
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
        final cropped = cover == null ? null : await _cropToCover(frame.image, cover);
        final result = cropped ?? frame.image;
        try {
          final png = await result.toByteData(format: ui.ImageByteFormat.png);
          if (png == null) throw const BridgeException('Could not encode PNG.');
          return (bytes: Uint8List.sublistView(png), width: result.width, height: result.height);
        } finally {
          cropped?.dispose();
        }
      } finally {
        frame.image.dispose();
      }
    } finally {
      codec.dispose();
    }
  } finally {
    descriptor?.dispose();
    buffer.dispose();
  }
}

Future<ui.Image> _cropToCover(ui.Image source, (int, int) dimensions) async {
  final (width, height) = dimensions;
  final sourceWidth = source.width.toDouble(), sourceHeight = source.height.toDouble();
  final scale = math.max(width / sourceWidth, height / sourceHeight);
  final cropWidth = width / scale, cropHeight = height / scale;
  final crop = ui.Rect.fromLTWH(
    (sourceWidth - cropWidth) / 2,
    (sourceHeight - cropHeight) / 2,
    cropWidth,
    cropHeight,
  );
  final destination = ui.Rect.fromLTWH(0, 0, width.toDouble(), height.toDouble());
  final recorder = ui.PictureRecorder();
  ui.Canvas(
    recorder,
    destination,
  ).drawImageRect(source, crop, destination, ui.Paint()..filterQuality = ui.FilterQuality.medium);
  final picture = recorder.endRecording();
  try {
    return await picture.toImage(width, height);
  } finally {
    picture.dispose();
  }
}

/// A separate recessed bezel behind the native display.
Future<Uint8List> displayBezel(int width, int height) async {
  final recorder = ui.PictureRecorder();
  final canvas = ui.Canvas(recorder);
  final bounds = ui.Rect.fromLTWH(0, 0, width.toDouble(), height.toDouble());
  final radius = math.min(width, height) * .06;
  void bevel(double inset, List<ui.Color> colours) {
    final rect = bounds.deflate(inset);
    canvas.drawRRect(
      ui.RRect.fromRectAndRadius(rect, ui.Radius.circular(radius)),
      ui.Paint()
        ..shader = ui.Gradient.linear(
          rect.topCenter,
          rect.bottomCenter,
          colours,
          colours.length == 3 ? const [0.0, 0.5, 1.0] : null,
        ),
    );
  }

  bevel(0, const [ui.Color(0xff070809), ui.Color(0xff998574)]);
  bevel(2, const [ui.Color(0xff101216), ui.Color(0xff34383d), ui.Color(0xff1d2024)]);
  bevel(radius, const [ui.Color(0xff070709), ui.Color(0xff252424), ui.Color(0xff53504b)]);
  final picture = recorder.endRecording();
  try {
    final image = await picture.toImage(width, height);
    try {
      final png = await image.toByteData(format: ui.ImageByteFormat.png);
      if (png == null) throw const BridgeException('Could not render display frame.');
      return Uint8List.sublistView(png);
    } finally {
      image.dispose();
    }
  } finally {
    picture.dispose();
  }
}
