// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:path/path.dart' as p;

import 'core/bridge_types.dart';

// Resolve only these known photos, never a path supplied by a skin.
final _stems = <String, List<String>>{
  for (final name in [
    'play',
    'macros',
    'noise',
    'fx',
    'note',
    'velo',
    'mod',
    'master',
    'tuning',
    'voice',
  ])
    name: [name],
  'mix': ['mixer'],
  for (final letter in ['a', 'b', 'c', 'd'])
    'osc $letter': ['osc_$letter', 'osc', if (letter != 'a') 'osc_a'],
  for (final entry in {'env': 6, 'lfo': 10, 'rnd': 4, 'filter': 2}.entries)
    for (var i = 1; i <= entry.value; i++)
      '${entry.key} $i': ['${entry.key}_$i', entry.key, if (i != 1) '${entry.key}_1'],
};

/// Read the optional, locally configured device reference library. The XL
/// capture includes 110 rows of host UI. A cropped artboard is also valid.
Future<Json> deviceReference(String name, String? referenceRoot) async {
  final configured = Platform.environment['SYNTHYBOY_SCREEN_LIBRARY'];
  final root = configured != null && configured.isNotEmpty
      ? configured
      : referenceRoot == null
      ? null
      : p.join(referenceRoot, 'docs', 'screens');
  final photos = <String, File>{};
  if (root != null && await Directory(root).exists()) {
    final files = <String, File>{};
    await for (final item in Directory(root).list(followLinks: false)) {
      if (item is File) files[p.basename(item.path).toLowerCase()] = item;
    }
    for (final entry in _stems.entries) {
      for (final stem in entry.value) {
        final file = files['$stem.jpg'] ?? files['$stem.png'];
        if (file != null) {
          photos[entry.key] = file;
          break;
        }
      }
    }
  }
  final key = name.trim().toLowerCase().replaceAll(RegExp(r'\s+'), ' ');
  final photo = photos[key];
  return {
    'available': photos.keys.toList()..sort(),
    'image': photo == null ? null : await _crop(photo, name),
  };
}

Future<Json> _crop(File file, String name) async {
  if (await file.length() > 16 * 1024 * 1024) {
    throw const BridgeException('Device photo is too large.');
  }
  final buffer = await ui.ImmutableBuffer.fromUint8List(await file.readAsBytes());
  ui.ImageDescriptor? descriptor;
  ui.Codec? codec;
  ui.Image? frame, output;
  ui.Picture? picture;
  try {
    descriptor = await ui.ImageDescriptor.encoded(buffer);
    final height = descriptor.height;
    if (descriptor.width != 1280 || (height != 800 && height != 628)) {
      throw const BridgeException('Use a 1280 × 800 XL capture or a 1280 × 628 artboard.');
    }
    codec = await descriptor.instantiateCodec();
    frame = (await codec.getNextFrame()).image;
    final recorder = ui.PictureRecorder();
    ui.Canvas(recorder).drawImage(frame, ui.Offset(0, height == 800 ? -110 : 0), ui.Paint());
    picture = recorder.endRecording();
    output = await picture.toImage(1280, 628);
    final png = await output.toByteData(format: ui.ImageByteFormat.png);
    if (png == null) throw const BridgeException('Could not decode the device photo.');
    return {
      'name': name,
      'width': 1280,
      'height': 628,
      'pngBase64': base64Encode(png.buffer.asUint8List(png.offsetInBytes, png.lengthInBytes)),
    };
  } finally {
    output?.dispose();
    picture?.dispose();
    frame?.dispose();
    codec?.dispose();
    descriptor?.dispose();
    buffer.dispose();
  }
}
