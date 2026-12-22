// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:path/path.dart' as p;

import 'core/bridge_types.dart';
import 'core/lossless_json.dart';
import 'core/skin_document.dart' as document;
import 'core/skin_files.dart' as files;
import 'core/skin_store.dart';
import 'core/skin_store_io.dart';
import 'device_reference.dart';

part 'desktop_artwork.dart';
part 'desktop_foreign_gpu.dart';

class DesktopRender {
  DesktopRender(this.repoRoot, this.rendererPath, {this.genericReport, this.catalogueDigest});

  final String? repoRoot;
  final String? rendererPath;
  final Future<Json> Function(String source)? genericReport;
  final Future<String> Function(String source)? catalogueDigest;
  final _store = IoSkinStore();

  static const _kinds = [
    'osc',
    'noise',
    'lfo',
    'env',
    'filter',
    'fx-eq',
    'fx-compressor',
    'fx-delay',
    'fx-distortion',
    'fx-reverb',
    'fx-chorus',
    'fx-flanger',
    'fx-phaser',
    'fx-hyperdim',
    'fx-utility',
    'fx-bode',
    'fx-convolve',
  ];
  static const _methods = {
    'gpuPreviewOptions',
    'renderGpuPreview',
    'importGpuCatalogue',
    'editGpuPlacement',
    'assetCatalogue',
    'repairArtworkPlan',
    'repairArtwork',
    'artworkDraft',
    'assembleFilmstrip',
  };

  bool supports(String method) => _methods.contains(method);

  Future<dynamic> call(String method, [Json args = const {}]) async {
    try {
      final generic = args['adapter'] == 'generic';
      switch (method) {
        case 'gpuPreviewOptions':
          if (generic) {
            final report = await _report(args['source'] as String);
            return {
              'revision': report['revision'],
              'views': [
                for (final view in report['gpu'] as List)
                  if (view['screen'] == args['tab']) view,
              ],
            };
          }
          return await _previewOptions(args['tab']);
        case 'renderGpuPreview':
          return await (generic ? _renderForeign(args) : _renderNative(args));
        case 'importGpuCatalogue':
          return await _mutateGpu(args, importing: true);
        case 'editGpuPlacement':
          return await _mutateGpu(args, importing: false);
        case 'assetCatalogue':
        case 'repairArtworkPlan':
          return await _artworkPlan(
            args['source'] as String,
            includeExisting: method == 'assetCatalogue',
          );
        case 'repairArtwork':
        case 'artworkDraft':
          return await _replaceArtwork(args, repairing: method == 'repairArtwork');
        case 'assembleFilmstrip':
          return await _assembleStrip(args);
        default:
          throw BridgeException('Unknown rendering operation: $method');
      }
    } on CoreError catch (error) {
      throw BridgeException(error.message);
    } on BridgeException {
      rethrow;
    } catch (error) {
      throw BridgeException(error.toString());
    }
  }

  Future<Json> _report(String source) async {
    final report = await genericReport?.call(source) ?? await document.inspect(_store, source);
    return report.containsKey('gpu')
        ? report
        : {...report, 'gpu': await gpuCatalogue(source, report)};
  }

  Future<List<Json>> gpuCatalogue(String source, Json report) => _gpuCatalogue(source, report);

  File _reference(List<String> segments) {
    final root = repoRoot;
    if (root == null) throw const BridgeException('The reference data is unavailable.');
    return File(p.joinAll([root, ...segments]));
  }

  static const _overlayKinds = {
    'oscui': 'osc',
    'lfoui': 'lfo',
    'envui': 'env',
    'filterui': 'filter',
  };
  final _geometry = <String, Future<List<int>?>>{};
  late final Future<List<Json>> _overlayViews = _loadOverlayViews();

  Future<List<Json>> _loadOverlayViews() async {
    if (repoRoot == null) return [];
    final file = _reference(['shell-mpc', 'overlay', 'overlay_layout.json']);
    if (!await file.exists()) return [];
    final layout = jsonDecode(await file.readAsString()) as Json;
    return (layout['views'] as List).cast<Json>();
  }

  Future<Json> _previewOptions(Object? tab) async {
    final views = await _overlayViews;
    final preferred = views
        .where((view) => view['tab'] == tab && _overlayKinds.containsKey(view['kind']))
        .firstOrNull;
    return {'kinds': _kinds, 'preferred': _overlayKinds[preferred?['kind']]};
  }

  Future<List<int>?> _fixtureGeometry(String kind) {
    return _geometry.putIfAbsent(kind, () async {
      final renderer = rendererPath;
      if (renderer == null) return null;
      try {
        final result = await Process.run(renderer, [
          '--geometry',
          kind,
        ]).timeout(const Duration(seconds: 5));
        if (result.exitCode != 0) return null;
        final rect = jsonDecode(result.stdout as String);
        if (rect is! List ||
            rect.length != 4 ||
            rect.any((v) => v is! int) ||
            (rect[2] as int) <= 0 ||
            (rect[3] as int) <= 0) {
          return null;
        }
        return rect.cast<int>();
      } on Exception {
        return null;
      }
    });
  }

  Future<List<Json>> fixtureRegions(String tab) async {
    if (rendererPath == null) return [];
    final jobs = <(String, String, String)>[];
    String screenName(String name) => name.replaceFirst(RegExp(r' 1$'), '');
    for (final view in await _overlayViews) {
      final id = view['name'], group = view['kind'], index = view['index'];
      if (id is! String || index is! int) continue;
      if (group == 'play' && tab == 'Play') {
        for (final kind in ['osc', 'env', 'lfo']) {
          jobs.add(('$id-$kind', kind, 'play-$kind'));
        }
        continue;
      }
      if (group == 'fx' && tab == 'FX') {
        jobs.add((id, 'fx-distortion', 'fx-distortion'));
        continue;
      }
      final name = view['tab'];
      final kind = group == 'oscui' && index == 5 ? 'noise' : _overlayKinds[group];
      if (name is! String || screenName(name) != screenName(tab) || kind == null) continue;
      final maximum = const {'env': 6, 'osc': 4, 'lfo': 10, 'filter': 2}[kind];
      if (maximum != null && index > maximum) continue;
      jobs.add((id, kind, kind));
    }
    final regions = await Future.wait(
      jobs.map((job) async {
        final (id, kind, geometry) = job;
        final rect = await _fixtureGeometry(geometry);
        return rect == null ? null : <String, dynamic>{'id': id, 'kind': kind, 'rect': rect};
      }),
    );
    return regions.nonNulls.toList();
  }

  Future<Json> _renderNative(Json args) async {
    final renderer = rendererPath;
    if (renderer == null) {
      throw const BridgeException('The native GPU preview renderer is unavailable.');
    }
    final kind = args['kind'];
    final width = args['width'] ?? 640;
    final height = args['height'] ?? 260;
    final value = args['value'] ?? 0.5;
    final look = args['look'] ?? 1;
    if (!_kinds.contains(kind) ||
        width is! int ||
        width < 120 ||
        width > 1280 ||
        height is! int ||
        height < 100 ||
        height > 800 ||
        value is! num ||
        !value.isFinite ||
        value < 0 ||
        value > 1 ||
        look is! int ||
        look < 1 ||
        look > 3) {
      throw const BridgeException('Invalid preview dimensions, graph kind or state.');
    }
    final source = args['source'] as String?;
    final revision = source == null ? null : await files.revision(_store, source);
    if (source != null && args['revision'] != revision) {
      throw const BridgeException('Stale preview document.');
    }
    final sizes = _reference(['components', 'sizes.json']);
    final colours = _reference(['components', 'colors.json']);
    final staged = await Directory.systemTemp.createTemp('studio-preview-');
    try {
      final custom = source == null ? null : File(p.join(await _assetRoot(source), 'colors.json'));
      final palette = custom != null && await custom.exists() ? custom : colours;
      final command = [
        kind as String,
        '$width',
        '$height',
        '$value',
        palette.path,
        sizes.path,
        '$look',
      ];
      final state = await _engineState(kind, args['screen'] as String?);
      if (state != null) {
        final stateFile = await File(p.join(staged.path, 'state.txt')).writeAsString(state);
        command.add(stateFile.path);
      }
      final process = await Process.start(renderer, command);
      final output =
          await Future.wait<Object>([
            process.exitCode,
            process.stdout.fold<BytesBuilder>(
              BytesBuilder(copy: false),
              (bytes, data) => bytes..add(data),
            ),
            process.stderr.transform(const Utf8Decoder(allowMalformed: true)).join(),
          ]).timeout(
            const Duration(seconds: 15),
            onTimeout: () {
              process.kill();
              throw const BridgeException('Native preview timed out.');
            },
          );
      final rgba = (output[1] as BytesBuilder).takeBytes();
      if (output[0] != 0 || rgba.length != width * height * 4) {
        throw BridgeException('Native preview failed: ${output[2]}');
      }
      if (source != null && await files.revision(_store, source) != revision) {
        throw const BridgeException('Document changed during preview.');
      }
      final image = await _decodePremultiplied(rgba, width, height);
      try {
        return {
          'kind': kind,
          'width': width,
          'height': height,
          'revision': revision,
          'fidelity': 'production-scene-cpu-fixture',
          'view': args['view'],
          'pngBase64': base64Encode(await _encodePng(image)),
        };
      } finally {
        image.dispose();
      }
    } finally {
      await staged.delete(recursive: true);
    }
  }

  Future<String?> _engineState(String kind, String? screen) async {
    if (screen == null) return null;
    final name = screen.trim().toLowerCase();
    final preview = RegExp(r'^(?:osc|env|lfo|filter) ([a-d]|\d+)$').firstMatch(name)?.group(1);
    final fx = kind == 'fx-distortion' && name == 'fx';
    if (!fx) {
      if (!const {'osc', 'noise', 'lfo', 'env', 'filter'}.contains(kind)) return null;
      if (!(await deviceReference('', repoRoot))['available'].contains(name)) return null;
      if (preview == null && kind != 'noise' && name != 'play') return null;
    }
    final preset = _reference(['tools', 'reference', 'reference_state', '808_boom.sbpreset']);
    if (!await preset.exists()) return null;
    final params = (jsonDecode(await preset.readAsString()) as Json)['state']['params'] as Json;
    final instance = fx || preview == null
        ? 1
        : int.tryParse(preview) ?? ('abcd'.indexOf(preview) + 1);
    return [
      '@instance $instance',
      for (final e in params.entries)
        if (e.value is num) '${e.key} ${e.value}',
      '',
    ].join('\n');
  }

  Future<String> _assetRoot(String source) async =>
      await _store.read(storeJoin(source, 'layout.json')) == null
      ? source
      : storeJoin(source, 'resources');
}

Future<Uint8List> _encodePng(ui.Image image) async {
  final png = await image.toByteData(format: ui.ImageByteFormat.png);
  if (png == null) throw const BridgeException('PNG encoding failed.');
  return Uint8List.sublistView(png);
}

Future<ui.Image> _decodePremultiplied(Uint8List rgba, int width, int height) async {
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
