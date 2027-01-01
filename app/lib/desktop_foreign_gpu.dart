// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
part of 'desktop_render.dart';

const _gpuManifest = 'studio-gpu.json';
const _gpuMaxPng = 8 * 1024 * 1024;

extension _ForeignGpu on DesktopRender {
  Future<List<Json>> _gpuCatalogue(String source, Json report) async {
    return _loadGpu(await skinAssetRoot(_store, source), report, source);
  }

  Future<List<Json>> _loadGpu(String root, Json report, String source) async {
    final path = p.join(root, _gpuManifest);
    final type = await FileSystemEntity.type(path, followLinks: false);
    if (type == FileSystemEntityType.notFound) return [];
    final file = File(path);
    if (type != FileSystemEntityType.file || await file.length() > 1024 * 1024) {
      throw const BridgeException('Invalid GPU manifest.');
    }
    final manifest = _manifestObject(loads(await file.readAsString()));
    if (manifest is! Json ||
        manifest.length != 2 ||
        manifest['version'] is! int ||
        manifest['version'] != 1 ||
        manifest['views'] is! List ||
        manifest['views'].length > 64) {
      throw const BridgeException('Expected GPU manifest version 1 with up to 64 views.');
    }
    final pages = (report['screens'] as List).cast<Json>();
    final parameters = {for (final row in report['parameters'] as List? ?? const []) row['index']};
    final ids = <String>{};
    final result = <Json>[];
    var sampleCount = 0;
    for (final value in manifest['views'] as List) {
      const expected = {'id', 'screen', 'rect', 'parameters', 'frames'};
      if (value is! Json ||
          !expected.every(value.containsKey) ||
          value.keys.any(
            (key) => !expected.contains(key) && key != 'placement' && key != 'sampleSize',
          )) {
        throw const BridgeException('Invalid GPU view fields.');
      }
      final id = value['id'];
      final screen = value['screen'];
      final matching = pages.where((page) => page['name'] == screen).toList();
      if (id is! String ||
          id.isEmpty ||
          id.length > 128 ||
          !ids.add(id) ||
          screen is! String ||
          matching.length != 1) {
        throw const BridgeException('GPU view ID or screen identity is invalid.');
      }
      final rect = _gpuRect(value['rect']);
      var art = matching.single['rect'] as List?;
      if (art == null) {
        final page = matching.single;
        art =
            (await document.project(
                  _store,
                  source,
                  page['tab'] as int,
                  page['screen'] as int,
                ))['rect']
                as List;
      }
      final artboard = [0, 0, (art[2] as num).floor(), (art[3] as num).floor()];
      if (!_inside(artboard, rect)) {
        throw const BridgeException('GPU region exceeds native artboard.');
      }
      final placement = value['placement'];
      if (value.containsKey('placement')) {
        if (placement is! Json ||
            placement.length != 5 ||
            placement['mode'] != 'runtime-manifest' ||
            placement['move'] is! bool ||
            placement['resize'] is! bool ||
            (placement['move'] != true && placement['resize'] != true) ||
            !_inside(artboard, _gpuRect(placement['bounds']))) {
          throw const BridgeException('Invalid GPU runtime placement capability.');
        }
        _checkPlacement(value, rect);
      }
      final size = _gpuSize(value['sampleSize'] ?? rect.sublist(2));
      if (value.containsKey('sampleSize') && (placement is! Json || placement['resize'] != true)) {
        throw const BridgeException('Invalid GPU captured sample dimensions.');
      }
      final controls = value['parameters'];
      if (controls is! List ||
          controls.length > 64 ||
          controls.toSet().length != controls.length ||
          controls.any((key) => key is! int || !parameters.contains(key))) {
        throw const BridgeException('GPU view references unknown parameter IDs.');
      }
      final frames = value['frames'];
      if (frames is! List || frames.length > 64 || (sampleCount += frames.length) > 128) {
        throw const BridgeException('GPU catalogue exceeds its sample budget.');
      }
      final samples = <String>{};
      for (final frame in frames) {
        if (frame is! Json || frame.length != 2 || frame['image'] is! String) {
          throw const BridgeException('Invalid GPU sample.');
        }
        final state = _gpuValues(frame['values'], controls);
        if (!samples.add(
          jsonEncode([for (final key in controls) (state['$key'] as num).toDouble()]),
        )) {
          throw const BridgeException('Duplicate GPU sample state.');
        }
        final sample = await _gpuFile(root, frame['image'] as String);
        if (await _pngFileSize(sample) != (size[0], size[1])) {
          throw const BridgeException('GPU frame dimensions differ from the declared size.');
        }
      }
      result.add(value);
    }
    return result;
  }

  Future<Json> _renderForeign(Json args) async {
    final source = args['source'] as String;
    final report = await _backgroundReport(source);
    if (report['revision'] != args['revision']) throw const BridgeException('Stale GPU document.');
    final views = (report['gpu'] as List).cast<Json>();
    final view = views
        .where((v) => v['id'] == args['view'] && v['screen'] == args['screen'])
        .firstOrNull;
    if (view == null) throw const BridgeException('Unknown GPU view.');
    final rect = _gpuRect(view['rect']);
    final width = rect[2], height = rect[3];
    final state = _gpuValues(args['values'], view['parameters'] as List);
    final endpoint = args['endpoint'];
    var fidelity = 'external-renderer-output';
    Uint8List raw;
    if (endpoint != null && endpoint != '') {
      raw = await _localGpu(endpoint, {
        'version': 1,
        'view': view['id'],
        'screen': view['screen'],
        'width': width,
        'height': height,
        'values': state,
        if (view.containsKey('placement')) 'rect': rect,
      });
    } else {
      final frames = (view['frames'] as List).cast<Json>();
      if (frames.isEmpty) {
        throw const BridgeException('No captured samples; configure a trusted local renderer.');
      }
      double distance(Json frame) => state.entries.fold(0.0, (sum, e) {
        final delta = (e.value as num) - (frame['values'][e.key] as num);
        return sum + delta * delta;
      });
      final frame = frames.reduce((best, next) => distance(next) < distance(best) ? next : best);
      final file = await _gpuFile(await skinAssetRoot(_store, source), frame['image'] as String);
      raw = await file.readAsBytes();
      fidelity = 'external-captured-sample';
      final sampleSize = _gpuSize(view['sampleSize'] ?? rect.sublist(2));
      if (_pngSize(raw) != (sampleSize[0], sampleSize[1])) {
        throw const BridgeException('GPU frame dimensions differ from the declared size.');
      }
      if ((sampleSize[0], sampleSize[1]) != (width, height)) {
        final image = await _decodePng(raw, width: width, height: height);
        try {
          raw = await encodePng(image);
        } finally {
          image.dispose();
        }
        fidelity = 'external-scaled-captured-sample';
      }
    }
    if (raw.length > _gpuMaxPng || _pngSize(raw) != (width, height)) {
      throw const BridgeException(
        'GPU frame must be a static PNG at the declared region dimensions.',
      );
    }
    (await _decodePng(raw)).dispose();
    await _checkRevision(source, report['revision'], 'GPU source changed during render.');
    return {
      'revision': report['revision'],
      'view': view['id'],
      'width': width,
      'height': height,
      'pngBase64': base64Encode(raw),
      'fidelity': fidelity,
    };
  }

  Future<Json> _mutateGpu(Json args, {required bool importing}) async {
    final source = args['source'] as String, output = args['output'] as String;
    final revision = args['revision'];
    final report = await _report(source);
    if (report['revision'] != revision) throw const BridgeException('Stale GPU source.');
    final supplied = importing ? args['directory'] as String : null;
    final views = supplied == null
        ? (report['gpu'] as List).cast<Json>()
        : await _loadGpu(supplied, report, source);
    if (views.isEmpty) throw const BridgeException('No GPU views to edit or import.');
    if (!importing) {
      final view = views
          .where((v) => v['id'] == args['view'] && v['screen'] == args['screen'])
          .firstOrNull;
      if (view == null) throw const BridgeException('Unknown GPU view.');
      final rect = _gpuRect(args['rect']);
      _checkPlacement(view, rect);
      final old = _gpuRect(view['rect']);
      if (jsonEncode(old) == jsonEncode(rect)) {
        throw const BridgeException('GPU rectangle is unchanged.');
      }
      if ((view['frames'] as List).isNotEmpty && (old[2], old[3]) != (rect[2], rect[3])) {
        view.putIfAbsent('sampleSize', () => old.sublist(2));
      }
      view['rect'] = rect;
    }
    await files.publish(_store, output, source, (stage) async {
      await files.copyResources(_store, source, stage);
      await _checkRevision(stage, revision, 'Source changed during GPU staging.');
      final target = await skinAssetRoot(_store, stage);
      if (supplied != null) {
        for (final view in views) {
          for (final frame in view['frames'] as List) {
            final name = frame['image'] as String;
            final raw = await (await _gpuFile(supplied, name)).readAsBytes();
            (await _decodePng(raw)).dispose();
            final path = storeJoin(target, name);
            final existing = await _store.read(path);
            if (existing == null) {
              await _store.writeNew(path, raw);
            } else if (base64Encode(existing) != base64Encode(raw)) {
              throw const BridgeException('GPU frame collides with existing resource.');
            }
          }
        }
      }
      await _store.write(
        storeJoin(target, _gpuManifest),
        utf8.encode(
          '${const JsonEncoder.withIndent('  ').convert({'version': 1, 'views': views})}\n',
        ),
      );
      await _loadGpu(target, report, stage);
      await _checkRevision(source, revision, 'Source changed during GPU staging.');
    });
    return {
      'output': output,
      'revision': await files.revision(_store, output),
      'baseRevision': revision,
      'installable': false,
    };
  }
}

Object? _manifestObject(Object? value) {
  if (value is Obj) {
    final fields = <String, dynamic>{};
    for (final pair in value.pairs) {
      if (fields.containsKey(pair.key)) {
        throw const BridgeException('Duplicate GPU manifest field.');
      }
      fields[pair.key] = _manifestObject(pair.value);
    }
    return fields;
  }
  if (value is List) return value.map(_manifestObject).toList();
  return unraw(value);
}

Json _gpuValues(Object? raw, List parameters) {
  if (raw is! Map ||
      raw.length != parameters.length ||
      !parameters.every((id) => raw.containsKey('$id')) ||
      raw.values.any((v) => v is! num || !v.isFinite || v < 0 || v > 1)) {
    throw const BridgeException('GPU values must be normalized and match declared parameter IDs.');
  }
  return Json.from(raw);
}

List<int> _gpuSize(Object? value) {
  if (value is! List ||
      value.length != 2 ||
      value.any((i) => i is! int || i <= 0) ||
      !_pictureSize(value[0] as int, value[1] as int)) {
    throw const BridgeException('Invalid GPU size.');
  }
  return value.cast<int>();
}

List<int> _gpuRect(Object? value) {
  if (value is! List || value.length != 4 || value.take(2).any((i) => i is! int || i < 0)) {
    throw const BridgeException('Invalid GPU rectangle.');
  }
  _gpuSize(value.sublist(2));
  return value.cast<int>();
}

bool _inside(List<int> outer, List<int> inner) =>
    inner[0] >= outer[0] &&
    inner[1] >= outer[1] &&
    inner[0] + inner[2] <= outer[0] + outer[2] &&
    inner[1] + inner[3] <= outer[1] + outer[3];

void _checkPlacement(Json view, List<int> rect) {
  final placement = view['placement'];
  if (placement is! Json) throw const BridgeException('GPU region is fixed by the plugin runtime.');
  final old = _gpuRect(view['rect']);
  final minimum = _gpuSize(placement['minSize']);
  if (!_inside(_gpuRect(placement['bounds']), rect)) {
    throw const BridgeException('GPU rectangle exceeds declared placement bounds.');
  }
  if (rect[2] < minimum[0] || rect[3] < minimum[1]) {
    throw const BridgeException('GPU rectangle is smaller than its declared minimum.');
  }
  if (placement['move'] != true && (old[0], old[1]) != (rect[0], rect[1])) {
    throw const BridgeException('Plugin runtime does not permit GPU movement.');
  }
  if (placement['resize'] != true && (old[2], old[3]) != (rect[2], rect[3])) {
    throw const BridgeException('Plugin runtime does not permit GPU resizing.');
  }
}

Future<File> _gpuFile(String root, String name) async {
  final file = p.extension(name).toLowerCase() == '.png' ? await _safeFile(root, name) : null;
  if (file == null || await file.length() > _gpuMaxPng) {
    throw const BridgeException('Missing or oversized GPU frame.');
  }
  return file;
}

Future<Uint8List> _localGpu(Object endpoint, Json payload) async {
  final uri = endpoint is String ? Uri.tryParse(endpoint) : null;
  if (uri == null ||
      uri.scheme != 'http' ||
      (uri.host != '127.0.0.1' && uri.host != '::1') ||
      !uri.hasPort ||
      uri.port < 1 ||
      uri.port > 65535 ||
      uri.authority.contains('@') ||
      uri.hasQuery ||
      uri.hasFragment ||
      !uri.path.startsWith('/')) {
    throw const BridgeException('Use an explicit HTTP loopback IP, port and render path.');
  }
  final client = HttpClient()
    ..connectionTimeout = const Duration(seconds: 10)
    ..findProxy = (_) => 'DIRECT';
  try {
    return await (() async {
      final request = await client.postUrl(uri);
      request.followRedirects = false;
      request.headers.contentType = ContentType.json;
      request.headers.set(HttpHeaders.acceptHeader, 'image/png');
      request.write(jsonEncode(payload));
      final response = await request.close();
      if (response.statusCode != 200 || response.headers.contentType?.mimeType != 'image/png') {
        throw const BridgeException('Local GPU renderer did not return a PNG (HTTP 200).');
      }
      final bytes = BytesBuilder(copy: false);
      await for (final chunk in response) {
        if (bytes.length + chunk.length > _gpuMaxPng) {
          throw const BridgeException('GPU frame exceeds byte budget.');
        }
        bytes.add(chunk);
      }
      return bytes.takeBytes();
    })().timeout(const Duration(seconds: 10));
  } finally {
    client.close(force: true);
  }
}
