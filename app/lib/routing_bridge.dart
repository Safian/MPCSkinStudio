// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:path/path.dart' as p;

import 'core/bridge_types.dart';
import 'core/dart_bridge.dart';
import 'core/desktop_ai.dart';
import 'core/generic_inspection.dart' as generic;
import 'core/lossless_json.dart';
import 'core/native_palette.dart';
import 'core/skin_edit_palette.dart';
import 'desktop_render.dart';
import 'device_reference.dart';
import 'native_host.dart';
import 'native_reference.dart';
import 'studio_runtime.dart';

class RoutingBridge implements PlainAwareBridge {
  RoutingBridge(this.dart, this.runtime);

  final DartToolBridge dart;
  final StudioRuntime runtime;
  late final _ai = DesktopAi(dart.core.store, call, referenceRoot: runtime.referenceRoot);
  late final _render = DesktopRender(
    runtime.referenceRoot,
    runtime.renderer,
    genericReport: (source) => _inspect(source),
    catalogueDigest: (source) async =>
        (await _ai.call('aiRegistry', {'source': source, 'adapter': 'generic'}))['digest']
            as String,
  );

  @override
  bool plainParameters = false;

  Future<Json> _inspect(String source, {bool editing = false}) async {
    final report = await generic.inspectGeneric(dart.core.store, source, editing: editing);
    try {
      report['gpu'] = await _render.gpuCatalogue(source, report);
    } on Exception catch (error) {
      (report['diagnostics'] as List).add({
        'severity': 'warning',
        'code': 'gpu.manifest',
        'path': 'studio-gpu.json',
        'message': '$error',
      });
    }
    return report;
  }

  Future<Json?> _referencePalette() async {
    final root = runtime.referenceRoot;
    if (root == null) return null;
    return jsonDecode(await File(p.join(root, 'components', 'colors.json')).readAsString()) as Json;
  }

  Future<Json> _dashboard(Json args) async {
    final source = args['source'] as String;
    final report = await _inspect(source, editing: true);
    if (report['revision'] != args['revision']) {
      throw const BridgeException('Stale dashboard source.');
    }
    final templates = args['templates'];
    if (templates is! List || templates.isEmpty || templates.length > 64) {
      throw const BridgeException('Select 1–64 controls.');
    }
    final factory =
        await dart.call('componentFactory', {'source': source, 'adapter': 'generic'}) as Json;
    (Object?, Object?, Object?) identity(Json row) => (row['tab'], row['screen'], row['index']);
    final variants = {
      for (final row in (factory['variants'] as List).cast<Json>()) identity(row): row,
    };
    final screens = (report['screens'] as List).cast<Json>();
    final artboard = screens.first['rect'] as List;
    const margin = 12;
    var x = margin, y = margin, height = 0;
    final used = <(Object?, Object?, Object?)>{};
    final placements = <Json>[];
    for (final ref in templates) {
      if (ref is! Json ||
          ref.length != 3 ||
          !used.add(identity(ref)) ||
          !variants.containsKey(identity(ref))) {
        throw const BridgeException('Unknown or duplicate dashboard control.');
      }
      final rect = variants[identity(ref)]!['rect'] as List;
      final width = (rect[2] as num).ceil(), h = (rect[3] as num).ceil();
      if (x + width + margin > (artboard[2] as num)) {
        x = margin;
        y += height + margin;
        height = 0;
      }
      if (x + width + margin > (artboard[2] as num) || y + h + margin > (artboard[3] as num)) {
        throw const BridgeException('Selected controls do not fit. Reduce the selection.');
      }
      placements.add({
        'template': ref,
        'rect': [x, y, width, h],
      });
      x += width + margin;
      height = math.max(height, h);
    }
    final tab = screens.map((row) => row['tab'] as int).reduce(math.max) + 1;
    return await dart.call('createScreens', {
      ...args,
      'screens': [
        {'name': args['name'], 'tab': tab, 'placements': placements, 'qlinks': <Json>[]},
      ],
    }) as Json;
  }

  @override
  Future<dynamic> call(String method, [Json args = const {}]) async {
    try {
      if (const {'aiContext', 'aiRegistry', 'aiDraft', 'aiNewScreens'}.contains(method)) {
        return await _ai.call(method, args);
      }
      if (_render.supports(method)) return await _render.call(method, args);
      final root = runtime.referenceRoot;
      switch (method) {
        case 'catalogue':
          return await nativeCatalogue(root, plain: plainParameters);
        case 'studioReference':
          return await studioReference(root);
        case 'resolveParameters' when !plainParameters && root != null:
          return await nativeHostParameters(root, args);
        case 'colourRoles' when !plainParameters && root != null:
        case 'exportPalette':
        case 'renderPaletteDraft':
          return await nativePalette(method, args, root);
        case 'applyEdits' when args['adapter'] == 'generic':
          final report = await _inspect(args['source'] as String, editing: true);
          if (report['revision'] != args['revision']) {
            throw const BridgeException('Stale edit revision.');
          }
          return await dart.call(method, {
            ...args,
            'knownParameters': [for (final row in report['parameters'] as List) row['index']],
          });
        case 'applyEdits' when !plainParameters:
          final palette = await _referencePalette();
          Json? imported;
          for (final edit in (args['edits'] as List).cast<Json>()) {
            if (edit['op'] != 'importPalette') continue;
            final file = File(edit['path'] as String);
            if (await file.length() > 2 * 1024 * 1024) {
              throw const BridgeException('Palette file is too large.');
            }
            imported = jsonDecode(await file.readAsString()) as Json;
          }
          return await dart.call(method, {
            ...args,
            'referencePalette': palette,
            'importedPalette': imported,
          });
        case 'renderProjection' when args['adapter'] != 'generic':
          final projection = await dart.call(method, args) as Json;
          final palette = plainParameters ? null : await _referencePalette();
          return {
            ...projection,
            'fixtureRegions': await _render.fixtureRegions(projection['name'] as String),
            if (palette != null)
              'palette': await documentPaletteInfo(
                dart.core.store,
                args['source'] as String,
                palette,
              ),
          };
        case 'deviceReference':
          return await deviceReference(args['name'] as String, root);
        case 'inspectGeneric':
        case 'openGeneric':
          return await _inspect(args['source'] as String, editing: method == 'openGeneric');
        case 'validate' when args['requireSchema'] == true:
          if (root == null || args['adapter'] == 'generic') {
            throw const BridgeException('No matching reference schemas are installed.');
          }
          final report = await dart.call('validate', {'source': args['source']}) as Json;
          return await validateReferenceSchemas(
            root,
            dart.core.store,
            args['source'] as String,
            report,
          );
        case 'validate' when args['adapter'] == 'generic':
          return await _inspect(args['source'] as String);
        case 'importParameterCatalogue':
          return await generic.importParameterCatalogue(dart.core.store, args);
        case 'createDashboard':
          return await _dashboard(args);
        default:
          return await dart.call(method, args);
      }
    } on CoreError catch (error) {
      throw BridgeException(error.message);
    } on FileSystemException catch (error) {
      throw BridgeException(error.toString());
    } on FormatException catch (error) {
      throw BridgeException(error.message);
    }
  }
}
