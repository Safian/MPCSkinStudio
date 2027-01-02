// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';
import 'dart:isolate';
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:path/path.dart' as p;

import 'core/bridge_types.dart';
import 'core/generic_inspection.dart' as generic;
import 'core/lossless_json.dart';
import 'core/skin_document.dart' as document;
import 'core/skin_files.dart' as files;
import 'core/skin_store.dart';
import 'core/skin_store_io.dart';
import 'render_support.dart';

part 'desktop_artwork.dart';
part 'desktop_foreign_gpu.dart';

class DesktopRender {
  DesktopRender({this.genericReport, this.catalogueDigest});

  final Future<Json> Function(String source)? genericReport;
  final Future<String> Function(String source)? catalogueDigest;
  final _store = IoSkinStore();

  static const _methods = {
    'importGpuCatalogue',
    'editGpuPlacement',
    'assetCatalogue',
    'repairArtworkPlan',
    'repairArtwork',
    'artworkDraft',
    'assembleFilmstrip',
  };

  bool supports(String method, [Json args = const {}]) {
    if (method == 'gpuPreviewOptions' || method == 'renderGpuPreview') {
      return args['adapter'] == 'generic';
    }
    return _methods.contains(method);
  }

  Future<dynamic> call(String method, [Json args = const {}]) async {
    try {
      switch (method) {
        case 'gpuPreviewOptions' when args['adapter'] == 'generic':
          final report = await _backgroundReport(args['source'] as String);
          return {
            'revision': report['revision'],
            'views': [
              for (final view in report['gpu'] as List)
                if (view['screen'] == args['tab']) view,
            ],
          };
        case 'renderGpuPreview' when args['adapter'] == 'generic':
          return await _renderForeign(args);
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
}

/// The report a preview needs. Parsing and hashing the skin and checking its
/// GPU samples would stall the UI isolate for every frame.
Future<Json> _backgroundReport(String source) => Isolate.run(() async {
  final report = await generic.inspectGeneric(IoSkinStore(), source);
  return {...report, 'gpu': await DesktopRender().gpuCatalogue(source, report)};
});
