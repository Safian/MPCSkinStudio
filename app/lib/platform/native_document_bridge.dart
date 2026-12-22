// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:isolate';

import '../core/plugin_folder_io.dart';

import '../core/dart_bridge.dart';
import '../core/skin_core.dart';
import '../core/skin_store_io.dart';

/// Keep JSON parsing, hashing, layout expansion and edits off the Flutter
/// isolate. Only immutable inputs cross the boundary. Project publication
/// stays on the owning isolate so its process-wide lock remains effective.
class NativeDocumentBridge extends DartToolBridge {
  NativeDocumentBridge(IoSkinStore super.store, super.kit);

  static const _background = {
    'inspect',
    'copyInstance',
    'renderProjection',
    'applyEdits',
    'componentFactory',
    'definitionCatalogue',
    'auditLayout',
    'validate',
    'createScreens',
    'restructurePages',
    'projectExportZip',
    'exportDocument',
  };

  @override
  Future<dynamic> call(String method, [Json args = const {}]) {
    if (method == 'projectImport' && !args.containsKey('bytes') && args['source'] is String) {
      return _importPath(args, args['source'] as String);
    }
    if (!_background.contains(method)) return super.call(method, args);
    return _dispatch((core.store as IoSkinStore).root, core.kit, method, args);
  }

  Future<Json> _importPath(Json args, String source) async {
    try {
      return await importProjectPath(
        core.store,
        args['store'] as String,
        source,
        name: args['name'] as String?,
      );
    } on BridgeException {
      rethrow;
    } on CoreError catch (error) {
      throw BridgeException(error.message);
    } catch (error) {
      throw BridgeException(error.toString());
    }
  }

  static Future<dynamic> _dispatch(String root, SdkKit kit, String method, Json args) =>
      Isolate.run(
        () => DartToolBridge(IoSkinStore(root), kit).call(method, args),
        debugName: 'Skin Studio $method',
      );
}
