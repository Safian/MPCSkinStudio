// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
part of 'desktop_render.dart';

const _imageFields = {
  'image',
  'onImage',
  'offImage',
  'filmStrip',
  'foregroundImage',
  'backgroundImage',
  'thumbImage',
  'revealedImage',
  'inactiveImage',
  'peakImage',
  'rmsImage',
};

extension _DesktopArtwork on DesktopRender {
  Future<Json> _artworkPlan(String source, {required bool includeExisting}) async {
    final report = await document.inspect(_store, source);
    final root = await skinAssetRoot(_store, source);
    final usages = <String, List<Json>>{};
    void record(Object? node, List rect, String role, Object? page, [Object? control]) {
      if (node is List) {
        for (final item in node) {
          record(item, rect, role, page, control);
        }
      } else if (node is Map) {
        for (final entry in node.entries) {
          final name = entry.value;
          final field = entry.key;
          if (!_imageFields.contains(field) || name is! String || !_safeRelative(name)) {
            record(name, rect, role, page, control);
            continue;
          }
          final width = (rect[2] as num).round();
          final height = (rect[3] as num).round();
          final isStrip = node['imageType'] == 'FilmStrip' || field == 'filmStrip';
          final isStatic =
              (const {'screen background', 'definition background', 'Image'}.contains(role) &&
                  field == 'image' &&
                  !isStrip) ||
              (role == 'Button' && (field == 'onImage' || field == 'offImage'));
          usages.putIfAbsent(name, () => []).add({
            'page': page,
            'control': control,
            'role': role,
            'field': field,
            'width': width,
            'height': height,
            'automatic': isStatic && width > 0 && height > 0,
            'frames': isStrip ? node['numFrames'] : null,
          });
        }
      }
    }

    for (final page in report['screens'] as List) {
      final view = await document.project(
        _store,
        source,
        page['tab'] as int,
        page['screen'] as int,
      );
      record(view['background'], view['rect'] as List, 'screen background', page['name']);
      for (final node in view['nodes'] as List) {
        record(
          node['data'],
          node['rect'] as List,
          node['type'] as String,
          page['name'],
          node['name'],
        );
        record(
          node['definitionBackground'],
          node['rect'] as List,
          'definition background',
          page['name'],
          node['name'],
        );
      }
    }
    final slots = <Json>[];
    for (final name in usages.keys.toList()..sort()) {
      final found = await _safeFile(root, name);
      if (found != null && !includeExisting) continue;
      final uses = usages[name]!;
      final raster = p.extension(name).toLowerCase() == '.png';
      final sizes = {for (final use in uses) (use['width'] as int, use['height'] as int)};
      final (width, height) = sizes.first;
      final automatic =
          raster &&
          sizes.length == 1 &&
          _pictureSize(width, height) &&
          uses.every((use) => use['automatic'] == true);
      final frames = {
        for (final use in uses)
          if (use['frames'] is int) use['frames'] as int,
      };
      final original = found == null ? null : await _pngFileSize(found);
      slots.add({
        'path': name,
        'width': original?.$1 ?? (automatic ? width : null),
        'height': original?.$2 ?? (automatic ? height : null),
        'automatic': automatic,
        'usages': uses,
        'raster': raster,
        if (includeExisting) 'available': found != null,
        if (includeExisting) 'frames': frames.length == 1 ? frames.single : null,
      });
    }
    if (!includeExisting && slots.length > 64) {
      throw const BridgeException(
        'Repair exceeds the 64-slot budget; supply some original assets first.',
      );
    }
    await _checkRevision(source, report['revision'], 'Source changed during repair planning.');
    return {'revision': report['revision'], 'slots': slots};
  }

  Future<void> _checkRevision(String source, Object? revision, String error) async {
    if (await backgroundRevision(_store, source) != revision) throw BridgeException(error);
  }

  Future<Json> _replaceArtwork(Json args, {required bool repairing}) async {
    final source = args['source'] as String;
    final output = args['output'] as String;
    final revision = args['revision'];
    final plan = await _artworkPlan(source, includeExisting: !repairing);
    if (plan['revision'] != revision) throw const BridgeException('Stale artwork source.');
    final slots = <String, Json>{
      for (final slot in (plan['slots'] as List).cast<Json>())
        if (repairing || slot['available'] == true) slot['path'] as String: slot,
    };
    final replacements = args['replacements'];
    if (replacements is! List ||
        replacements.isEmpty ||
        (repairing ? replacements.length != slots.length : replacements.length > 8)) {
      throw const BridgeException(
        'Select all missing slots for repair or 1–8 PNG assets for a draft.',
      );
    }
    final prefix = await skinAssetRoot(_store, source) == source ? '' : 'resources';
    final seen = <String>{};
    final changes = <Json>[];
    var budget = 0;
    await files.publish(_store, output, source, (stage) async {
      await files.copyResources(_store, source, stage);
      await _checkRevision(stage, revision, 'Source changed during artwork staging.');
      for (final item in replacements) {
        final expectedKeys = repairing
            ? {'path', 'png', 'manual', 'width', 'height'}
            : {'path', 'png'};
        if (item is! Json ||
            item.length != expectedKeys.length ||
            !expectedKeys.every(item.containsKey)) {
          throw const BridgeException('Invalid artwork replacement.');
        }
        final name = item['path'];
        final png = item['png'];
        final slot = slots[name];
        if (name is! String ||
            slot == null ||
            !seen.add(name) ||
            slot['raster'] != true ||
            png is! String ||
            png.length > 24 * 1024 * 1024 ||
            (budget += png.length) > 64 * 1024 * 1024) {
          throw const BridgeException(
            'Unknown or duplicate PNG slot, or artwork exceeds its size budget.',
          );
        }
        final target = storeJoin(storeJoin(stage, prefix), name);
        final width = repairing ? item['width'] : slot['width'];
        final height = repairing ? item['height'] : slot['height'];
        final manual = item['manual'];
        if (width is! int ||
            height is! int ||
            !_pictureSize(width, height) ||
            repairing && manual is! bool) {
          throw const BridgeException('Invalid artwork dimensions.');
        }
        if (repairing &&
            manual == false &&
            (slot['automatic'] != true || width != slot['width'] || height != slot['height'])) {
          throw const BridgeException(
            'Automatic repair requires a static slot with a declared size.',
          );
        }
        final uses = (slot['usages'] as List).cast<Json>();
        for (final use in uses) {
          final frames = use['frames'];
          if (repairing &&
              frames is int &&
              (frames < 1 ||
                  height % frames != 0 ||
                  height > (use['role'] == 'Knob' ? 16128 : 12288))) {
            throw const BridgeException('Manual filmstrip has invalid geometry.');
          }
        }
        final raw = base64Decode(png);
        if (repairing && manual == true && _pngSize(raw) != (width, height)) {
          throw const BridgeException('Manual artwork size must match the submitted dimensions.');
        }
        final candidate = await _decodePng(raw);
        ui.Image? original, result;
        try {
          if (!repairing) {
            original = await _decodePng((await _store.read(target))!);
          }
          result = await _composite(width, height, (canvas) {
            _drawScaled(canvas, candidate, width, height);
          });
          if (original != null) {
            final masked = await _applyAlpha(result, original);
            result.dispose();
            result = masked;
          }
          if (repairing && uses.any((use) => use['role'] == 'Button')) {
            final rgba = (await result.toByteData())!.buffer.asUint8List();
            var visible = false;
            for (var i = 3; i < rgba.length && !visible; i += 4) {
              visible = rgba[i] != 0;
            }
            if (!visible) {
              throw const BridgeException('Button artwork needs a nontransparent touch area.');
            }
          }
          final bytes = await encodePng(result);
          if (repairing) {
            await _store.writeNew(target, bytes);
          } else {
            await _store.write(target, bytes);
          }
        } finally {
          result?.dispose();
          original?.dispose();
          candidate.dispose();
        }
        changes.add({
          'path': name,
          'width': width,
          'height': height,
          if (repairing) 'manual': manual,
        });
      }
      await _checkRevision(source, revision, 'Source changed during artwork staging.');
    });
    final result = {
      'output': output,
      'revision': await files.revision(_store, output),
      'baseRevision': revision,
      'assets': changes,
      'installable': false,
      if (repairing) 'assetRoot': prefix.isEmpty ? output : storeJoin(output, prefix),
    };
    if (!repairing) {
      final report = await _report(source);
      result['diagnostics'] = report['diagnostics'] ?? <dynamic>[];
      result['catalogueDigest'] = await catalogueDigest?.call(source);
    }
    return result;
  }

  Future<Json> _assembleStrip(Json args) async {
    final source = args['source'] as String;
    final plan = await _artworkPlan(source, includeExisting: true);
    final revision = args['revision'];
    if (plan['revision'] != revision) throw const BridgeException('Stale filmstrip source.');
    final slot = (plan['slots'] as List)
        .cast<Json>()
        .where((s) => s['path'] == args['path'] && s['available'] == true)
        .firstOrNull;
    final frames = args['frames'];
    if (slot == null ||
        frames is! List ||
        frames.isEmpty ||
        frames.length > 1024 ||
        slot['frames'] != frames.length ||
        frames.any((frame) => frame is! String)) {
      throw const BridgeException('Supply exactly the declared ordered frames.');
    }
    if (frames.cast<String>().fold(0, (size, frame) => size + frame.length) > 64 * 1024 * 1024) {
      throw const BridgeException('Filmstrip input exceeds its size budget.');
    }
    final width = slot['width'] as int;
    final height = slot['height'] as int;
    if (!_pictureSize(width, height) ||
        height % frames.length != 0 ||
        height > 12288 && (slot['usages'] as List).any((use) => use['role'] != 'Knob')) {
      throw const BridgeException('Invalid target filmstrip geometry.');
    }
    final images = <ui.Image>[];
    final frameHeight = height ~/ frames.length;
    try {
      for (final frame in frames.cast<String>()) {
        final raw = base64Decode(frame);
        final image = await _decodePng(raw, width: width, height: frameHeight);
        images.add(image);
      }
      final image = await _composite(width, height, (canvas) {
        for (var index = 0; index < images.length; index++) {
          _drawScaled(
            canvas,
            images[index],
            width,
            frameHeight,
            top: (index * frameHeight).toDouble(),
          );
        }
      });
      try {
        await _checkRevision(source, revision, 'Source changed during strip assembly.');
        return {
          'pngBase64': base64Encode(await encodePng(image)),
          'revision': revision,
          'width': width,
          'height': height,
        };
      } finally {
        image.dispose();
      }
    } finally {
      for (final image in images) {
        image.dispose();
      }
    }
  }
}

bool _pictureSize(int width, int height) =>
    width > 0 && height > 0 && width <= 16384 && height <= 16384 && width * height <= 16000000;

bool _safeRelative(String name) =>
    name.isNotEmpty &&
    !p.isAbsolute(name) &&
    !name.contains('\\') &&
    !name.contains(':') &&
    name.split('/').every((part) => part.isNotEmpty && part != '.' && part != '..');

Future<File?> _safeFile(String root, String name) async {
  if (!_safeRelative(name)) throw const BridgeException('Unsafe image path.');
  final file = File(p.join(root, name));
  if (await FileSystemEntity.type(file.path, followLinks: false) != FileSystemEntityType.file) {
    return null;
  }
  final base = await Directory(root).resolveSymbolicLinks();
  if (!p.isWithin(base, await file.resolveSymbolicLinks())) {
    throw const BridgeException('Unsafe image path.');
  }
  return file;
}

(int, int) _pngSize(Uint8List bytes) {
  const magic = [137, 80, 78, 71, 13, 10, 26, 10];
  if (bytes.length < 24 ||
      !List.generate(8, (i) => bytes[i] == magic[i]).every((valid) => valid) ||
      ascii.decode(bytes.sublist(12, 16), allowInvalid: true) != 'IHDR') {
    throw const BridgeException('Expected a PNG image.');
  }
  final header = ByteData.sublistView(bytes);
  final width = header.getUint32(16);
  final height = header.getUint32(20);
  if (!_pictureSize(width, height)) {
    throw const BridgeException('PNG image exceeds its size budget.');
  }
  return (width, height);
}

Future<(int, int)> _pngFileSize(File file) async {
  final reader = await file.open();
  try {
    return _pngSize(await reader.read(24));
  } finally {
    await reader.close();
  }
}

Future<ui.Image> _decodePng(Uint8List bytes, {int? width, int? height}) async {
  _pngSize(bytes);
  final codec = await ui.instantiateImageCodec(bytes, targetWidth: width, targetHeight: height);
  try {
    if (codec.frameCount != 1) throw const BridgeException('Expected a static PNG image.');
    return (await codec.getNextFrame()).image;
  } finally {
    codec.dispose();
  }
}

Future<ui.Image> _composite(int width, int height, void Function(ui.Canvas) draw) async {
  final recorder = ui.PictureRecorder();
  draw(ui.Canvas(recorder));
  final picture = recorder.endRecording();
  try {
    return await picture.toImage(width, height);
  } finally {
    picture.dispose();
  }
}

void _drawScaled(ui.Canvas canvas, ui.Image source, int width, int height, {double top = 0}) {
  canvas.drawImageRect(
    source,
    ui.Rect.fromLTWH(0, 0, source.width.toDouble(), source.height.toDouble()),
    ui.Rect.fromLTWH(0, top, width.toDouble(), height.toDouble()),
    ui.Paint()..filterQuality = ui.FilterQuality.high,
  );
}

// The original slot defines the opacity of every pixel, including partially
// transparent pixels. Multiplying by the candidate alpha would change it.
Future<ui.Image> _applyAlpha(ui.Image candidate, ui.Image original) async {
  final candidateData = (await candidate.toByteData(format: ui.ImageByteFormat.rawStraightRgba))!;
  final originalData = (await original.toByteData(format: ui.ImageByteFormat.rawRgba))!;
  final pixels = Uint8List.sublistView(candidateData);
  final mask = Uint8List.sublistView(originalData);
  for (var alpha = 3; alpha < pixels.length; alpha += 4) {
    final opacity = mask[alpha];
    for (var offset = 1; offset <= 3; offset++) {
      final index = alpha - offset;
      pixels[index] = (pixels[index] * opacity + 127) ~/ 255;
    }
    pixels[alpha] = opacity;
  }
  return decodePremultiplied(pixels, candidate.width, candidate.height);
}
