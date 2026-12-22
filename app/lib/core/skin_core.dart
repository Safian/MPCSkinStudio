// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The standalone document core: every editor operation for a skin of no known plugin (plain mode), on a SkinStore.
// Pure Dart, the same results as tools/reference/skin_bridge.py with `pluginParameters: none`. The pieces live in
// skin_document.dart (reading, projection), skin_edits.dart (edits), skin_pages.dart (screens),
// skin_tools.dart (review, export), skin_projects.dart (projects) and skin_kit.dart (the MPC's own widgets).
import 'dart:typed_data';

import 'bridge_types.dart';
import 'lossless_json.dart';
import 'skin_document.dart' as document;
import 'skin_edits.dart' as edits;
import 'skin_files.dart' as files;
import 'skin_folder_export.dart' as folders;
import 'skin_kit.dart';
import 'skin_package.dart' as package;
import 'skin_pages.dart' as pages;
import 'skin_projects.dart' as projects;
import 'skin_store.dart';
import 'skin_structure.dart';
import 'skin_tools.dart' as tools;
import 'skin_validation.dart' as validation;

export 'bridge_types.dart';
export 'lossless_json.dart' show CoreError;
export 'skin_kit.dart' show SdkKit;
export 'skin_store.dart';

typedef _Handler = Future<dynamic> Function(Json args);

class SkinCore {
  SkinCore(this.store, this.kit) {
    _handlers = {
      'capabilities': (a) async => {'protocolVersion': 1, 'operations': operations},
      'catalogue': (a) async => <dynamic>[],
      'colourRoles': (a) async => <String, dynamic>{},
      'fontOptions': (a) async => {'names': fontNames, 'styles': fontStyles},
      'resolveParameters': (a) async =>
          document.resolveParameters(a, _rows ??= document.plainParameterRows()),
      'inspect': (a) => document.inspect(store, _s(a, 'source')),
      'copyInstance': (a) => document.copyInstance(
        store,
        _s(a, 'source'),
        _s(a, 'revision'),
        _i(a, 'tab'),
        _i(a, 'screen'),
        _i(a, 'index'),
      ),
      'componentFactory': (a) =>
          document.instanceFactory(store, _s(a, 'source'), generic: a['adapter'] == 'generic'),
      'renderProjection': (a) => document.project(
        store,
        _s(a, 'source'),
        _i(a, 'tab'),
        _i(a, 'screen'),
        generic: a['adapter'] == 'generic',
      ),
      'definitionCatalogue': (a) => document.definitionCatalogue(store, _s(a, 'source')),
      'kitCatalogue': (a) async => kit.catalogue(),
      'blankSkin': (a) => newSkin(store, _s(a, 'output')),
      'applyEdits': (a) => edits.applyEdits(
        store,
        kit,
        _s(a, 'source'),
        _s(a, 'output'),
        _s(a, 'revision'),
        _i(a, 'tab'),
        _i(a, 'screen'),
        a['edits'] is List ? a['edits'] as List : const [],
        knownParameters: (a['knownParameters'] as List?)?.cast<int>().toSet(),
        referencePalette: a['referencePalette'] as Json?,
        importedPalette: a['importedPalette'] as Json?,
      ),
      'validate': (a) async {
        if (a['requireSchema'] == true) {
          throw const CoreError('Full validation requires the installed reference schemas.');
        }
        return validation.validate(store, _s(a, 'source'), generic: a['adapter'] == 'generic');
      },
      'exportPackage': (a) => package.exportPackage(
        store,
        _s(a, 'source'),
        _s(a, 'revision'),
        _s(a, 'name'),
        _s(a, 'id'),
        output: a['output'] as String?,
      ),
      'auditLayout': (a) => tools.auditLayout(
        store,
        _s(a, 'source'),
        _s(a, 'revision'),
        _i(a, 'tab'),
        _i(a, 'screen'),
      ),
      'exportDocument': (a) => tools.exportDocument(
        store,
        _s(a, 'source'),
        _s(a, 'output'),
        _s(a, 'revision'),
        (a['format'] as String?) ?? 'source',
      ),
      'restructurePages': (a) => pages.restructure(
        store,
        _s(a, 'source'),
        _s(a, 'output'),
        _s(a, 'revision'),
        a['operation'],
      ),
      'createScreens': (a) => pages.createScreens(
        store,
        _s(a, 'source'),
        _s(a, 'output'),
        _s(a, 'revision'),
        a['screens'],
        front: a['front'] == true,
        generic: a['adapter'] == 'generic',
      ),
      'projectList': (a) => projects.listProjects(store, _s(a, 'store')),
      'projectNew': (a) => projects.newProject(store, _s(a, 'store'), a['name'] as String?),
      'projectImport': (a) async {
        final bytes = a['bytes'];
        if (bytes is! List<int>) throw const CoreError('Choose a ZIP, TUI.json or project folder');
        final data = bytes is Uint8List ? bytes : Uint8List.fromList(bytes);
        final fileName = (a['fileName'] as String?) ?? 'skin.zip';
        final folder = _s(a, 'store');
        final name = a['name'] as String?;
        if (fileName.toLowerCase() == 'tui.json') {
          return projects.importTui(store, folder, data, name: name);
        }
        if (!fileName.toLowerCase().endsWith('.zip')) {
          throw const CoreError('Choose a ZIP or TUI.json file.');
        }
        return projects.importSkin(store, folder, data, fileName: fileName, name: name);
      },
      'projectRename': (a) => projects.renameProject(
        store,
        _s(a, 'store'),
        _s(a, 'id'),
        _s(a, 'name'),
        expectedName: _s(a, 'expectedName'),
      ),
      'projectDelete': (a) => projects.deleteProject(store, _s(a, 'store'), _s(a, 'id')),
      'projectSave': (a) => projects.saveProject(
        store,
        _s(a, 'source'),
        _s(a, 'skin'),
        expectedRevision: a['expectedRevision'] as String?,
      ),
      'projectThemeGet': (a) => projects.themeGet(store, _s(a, 'skin')),
      'projectThemeSet': (a) =>
          projects.themeSet(store, _s(a, 'skin'), Map<String, dynamic>.from(a['theme'] as Map)),
      'projectExportFolder': (a) => folders.exportFolder(
        store,
        _s(a, 'skin'),
        _s(a, 'output'),
        a['plugin'] as String?,
        (a['skinPath'] as String?) ?? '',
      ),
      'split': (a) => folders.convertLayout(store, _s(a, 'source'), _s(a, 'output'), split: true),
      'compile': (a) => folders.convertLayout(
        store,
        _s(a, 'source'),
        _s(a, 'output'),
        split: false,
        format: (a['format'] as String?) ?? 'auto',
      ),
      'projectExportZip': (a) async {
        final bytes = await projects.exportZip(store, _s(a, 'skin'));
        final output = a['output'] as String?;
        if (output == null || output.isEmpty) return {'bytes': bytes};
        if (storeWithin(storePath(_s(a, 'skin')).toLowerCase(), storePath(output).toLowerCase())) {
          throw const CoreError('Choose an output outside the skin folder');
        }
        if (await store.exists(output)) {
          throw const CoreError('Choose a new file name; the target exists');
        }
        await store.writeNew(output, bytes);
        return {'output': output};
      },
    };
  }

  final SkinStore store;
  final SdkKit kit;
  late final Map<String, _Handler> _handlers;
  List<Json>? _rows;

  List<String> get operations => _handlers.keys.toList();
  bool supports(String method) => _handlers.containsKey(method);

  /// The revision hash of a snapshot folder: the same SHA-256 scheme as the Python tools.
  Future<String> revision(String source) => files.revision(store, source);

  Future<dynamic> call(String method, [Json args = const {}]) {
    final handler = _handlers[method];
    if (handler == null) throw BridgeException('Not available in the standalone app: $method');
    return handler(args);
  }

  static String _s(Json a, String key) {
    final value = a[key];
    if (value is! String) throw CoreError("'$key'");
    return value;
  }

  static int _i(Json a, String key) {
    final value = a[key];
    if (value is! int) throw CoreError("'$key'");
    return value;
  }
}
