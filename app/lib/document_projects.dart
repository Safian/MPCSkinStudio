// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

part of 'document.dart';

/// Project, file, screen, catalogue, and AI-draft lifecycle operations for [StudioDocument].
extension DocumentProjects on StudioDocument {
  Future<void> open(
    String path, {
    bool genericMode = false,
    ParameterCatalogue plugin = ParameterCatalogue.none,
  }) => _run(
    () => _openSource(path, genericMode: genericMode, plugin: plugin),
    label: 'Opening skin…',
    blocking: true,
  );

  Future<void> _openSource(
    String path, {
    bool genericMode = false,
    ParameterCatalogue plugin = ParameterCatalogue.none,
  }) async {
    final watch = Stopwatch()..start();
    StudioLog.info(
      'import',
      'Opening skin (generic=$genericMode, catalogue=${plugin.name}, rows=${plugin.rows.length})',
    );
    String? converted;
    if (isDesktop && await appStore.exists(p.join(path, 'layout.json'))) {
      converted = await _createScratch('studio-native-');
      final output = p.join(converted, 'skin');
      await bridge.call('compile', {'source': path, 'output': output});
      path = output;
    }
    final result = await _withBinding(
      genericMode ? ParameterCatalogue.none : plugin,
      genericMode,
      () => _read(path, null, genericMode: genericMode),
    );
    await _detachProject(nextPath: path);
    _timeline.workspace = null;
    _timeline.temp = converted;
    generic = genericMode;
    gpuEndpoint = '';
    _commit(path, result);
    preview.clear();
    previewParameter = null;
    _timeline.entries
      ..clear()
      ..add((path, result.$1['revision'] as String));
    _timeline.cursor = 0;
    StudioLog.info(
      'import',
      'Opened skin (${screens.length} screens, ${nodes.length} nodes on initial page)',
      durationMs: watch.elapsedMilliseconds,
    );
  }

  Future<void> retryAutosave() async {
    if (activeProject != null && needsSave) await _run(() async {});
  }

  Future<void> openSkinProject(Json record) async {
    if (busy || _disposed) return;
    final generic = record['format'] == 'generic';
    final plugin = ParameterCatalogue.parse(record['parameterCatalogue']);
    final settings = ParameterSettings.decode(record['parameterSettings']);
    final path = record['path'] as String;
    final chatPath = p.posix.join(p.posix.dirname(path.replaceAll('\\', '/')), 'agent-chat.json');
    // Call _openSource() directly (not open()) to avoid _run() toggling busy
    // and to keep busy held across the whole operation.
    busy = true;
    error = null;
    notice = null;
    _notify();
    try {
      await _openSource(path, genericMode: generic, plugin: plugin);
      if (error != null) throw BridgeException(error!);
      // Only check source and _disposed (not busy, since we set busy = true above).
      if (source != path || _disposed) {
        throw const BridgeException('Project did not open.');
      }
      final restoredChat = ProjectChat();
      await restoredChat.open(chatPath);
      if (source != path || _disposed) {
        throw const BridgeException('Project changed.');
      }
      chat = restoredChat;
      activeProject = record;
      _watchPlugin();
      _syncViewFollower();
      _useSettings(settings);
      _timeline.settingsByIndex[0] = _timeline.savedSettings = settings;
      _scratch.preserve(path);
      _timeline.savedSource = source;
      _timeline.savedRevision = inspection!['revision'] as String;
      // Run checkpoint/autosave (same logic as _run() does after action()).
      if (_timeline.workspace != null) await _timeline.checkpoint();
      final savedBefore = _timeline.savedSource;
      await _timeline.autosave();
      if (_timeline.savedSource != savedBefore && activeProject?['path'] is String) {
        invalidateProjectThumbnail(activeProject!['path'] as String);
      }
      if (activeProject != null && !needsSave) _undoFolders.markSaved(true);
    } catch (e) {
      error = e.toString();
      StudioLog.error('error', 'openSkinProject failed', error: e);
    } finally {
      busy = false;
      if (_disposed) {
        if (!kIsWeb) await _releaseScratch();
      } else {
        _notify();
      }
    }
  }

  /// Use an MPC download as an undoable edit of the same workspace.
  Future<void> takeMpcSkin(
    PluginFiles files, {
    required String expectedRevision,
    ParameterCatalogue? catalogue,
  }) async {
    if (busy || activeProject == null || generic || inspection?['revision'] != expectedRevision) {
      throw const BridgeException('The project changed. Compare with the MPC again.');
    }
    await _run(() async {
      final watch = Stopwatch()..start();
      StudioLog.info('import', 'takeMpcSkin: ${files.length} files');
      _timeline.temp ??= await _createScratch('synthyboy-studio-');
      final output = storeJoin(_timeline.temp!, 'snapshot-${++_timeline.sequence}');
      for (final entry in files.entries) {
        final slot = storeJoin(output, entry.key);
        if (!storeWithin(output, slot)) {
          throw const BridgeException('Invalid MPC skin file path.');
        }
        await appStore.writeNew(slot, entry.value);
      }
      final nextBinding =
          catalogue ??
          ParameterCatalogue.fromSkin(files, name: (activeProject?['name'] as String?) ?? 'Skin');
      final previousBinding = binding;
      binding = nextBinding;
      final next = await _read(output, null).onError<Object>((error, stack) {
        binding = previousBinding;
        Error.throwWithStackTrace(error, stack);
      });
      // Keep the settings of the replaced skin, so that undo brings them back.
      _timeline.settingsByIndex.putIfAbsent(_timeline.cursor, () => preview.settings);
      _useSettings({});
      final project = activeProject;
      if (project != null) {
        project['parameterCatalogue'] = nextBinding.record;
        await nextBinding.save(appStore, project);
      }
      _commit(output, next);
      preview.clear();
      previewParameter = null;
      _forgetLayers();
      _timeline.recordEdit(output, next.$1['revision'] as String);
      _timeline.settingsByIndex[_timeline.cursor] = preview.settings;
      StudioLog.info(
        'import',
        'Project updated from the MPC (${nextBinding.rows.length} catalogue rows, ${nodes.length} nodes)',
        durationMs: watch.elapsedMilliseconds,
      );
    });
    if (error != null || needsSave) {
      throw BridgeException(error ?? 'The MPC skin could not be saved to the project.');
    }
  }

  Future<void> closeSkinProject() async {
    if (busy || _disposed) return;
    busy = true;
    try {
      await _detachProject();
      _timeline.workspace = null;
      _timeline.checkpointSource = null;
      _timeline.temp = null;
      _timeline.entries.clear();
      _timeline.cursor = -1;
      source = null;
      inspection = null;
      screen = null;
      _setProjection(null);
      selectedIds.clear();
      selectedId = null;
      variants = [];
      preview.clear();
      previewParameter = null;
      livePreview = false;
      _syncViewFollower();
      await _cleanupScratch();
    } finally {
      busy = false;
      if (!_disposed) _notify();
    }
  }

  Future<void> exportProjectZip(String output) => _run(
    () async {
      final record = activeProject;
      if (record == null || source == null) return;
      await bridge.call('projectExportZip', {'skin': source, 'output': output});
      notice = 'Skin zip written to $output';
    },
    label: 'Exporting skin ZIP…',
    blocking: true,
  );

  /// The project skin as zip bytes (no folder needed: the browser downloads them, the phone saves them).
  Future<Uint8List?> projectZipBytes() async {
    Uint8List? bytes;
    await _run(
      () async {
        if (activeProject == null || source == null) return;
        final result = await bridge.call('projectExportZip', {'skin': source}) as Json;
        bytes = result['bytes'] as Uint8List;
      },
      label: 'Preparing skin ZIP…',
      blocking: true,
    );
    return bytes;
  }

  Future<Uint8List?> exportPackage({String? output}) async {
    Uint8List? bytes;
    await _run(
      () async {
        final project = activeProject;
        if (project == null || source == null || generic || binding.reference) return;
        final result = await bridge.call('exportPackage', {
          'source': source,
          'revision': inspection!['revision'],
          'name': project['name'],
          'id': project['id'],
          if (output != null) 'output': output,
        }) as Json;
        if (output == null) bytes = result['bytes'] as Uint8List;
        notice = output == null ? 'Studio package prepared.' : 'Studio package written to $output';
      },
      label: 'Packaging Studio project…',
      blocking: true,
    );
    return bytes;
  }

  Future<void> exportProjectFolder(String output) => _run(
    () async {
      final record = activeProject;
      if (record == null || source == null) return;
      final result = await bridge.call('projectExportFolder', {
        'skin': source,
        'output': output,
        if ((record['source'] as String? ?? '').isNotEmpty) 'plugin': record['source'],
        'skinPath': record['skinPath'] ?? '',
      }) as Json;
      notice = result['kind'] == 'plugin'
          ? 'Plugin folder with the edited skin written to $output'
          : 'Skin folder written to $output';
    },
    label: 'Exporting project folder…',
    blocking: true,
  );

  Future<void> saveProject(String output) => _timeline.saveProject(output);

  Future<void> openProject(String directory) => _timeline.openProject(directory);

  Future<void> restructurePages(Json operation) => _run(() async {
    if (source == null) return;
    final output = await _timeline.nextSnapshot();
    final result = await bridge.call('restructurePages', {
      'source': source,
      'output': output,
      'revision': inspection!['revision'],
      'operation': operation,
      ...adapterArgs,
    }) as Json;
    final pages = (result['screens'] as List).cast<Json>();
    final next = await _read(output, pages.isEmpty ? null : pages.first);
    if (next.$1['revision'] != result['revision']) {
      throw const BridgeException('Page revision mismatch.');
    }
    _forgetLayers();
    await _refreshSkinCatalogue(output);
    _commit(output, next);
    _timeline.recordEdit(output, result['revision'] as String);
    notice = 'Page edit staged; hardware compatibility unverified.';
  });

  Future<void> selectScreen(Json item, {bool fromUser = false}) => _run(() async {
    final path = source;
    if (path == null) return;
    final previous = screen;
    final data = await _projection(path, item);
    if (data['revision'] != inspection?['revision']) {
      throw const BridgeException('Source changed externally. Reopen the document.');
    }
    _setProjection(data);
    // Keep global parameter values, but local handles belong to one page.
    preview.locals.clear();
    preview.overlay = null;
    loadPhotoNames();
    previewParameter = null;
    screen = item;
    selectedId = null;
    selectedIds.clear();
    if (fromUser &&
        livePreview &&
        liveControlEnabled &&
        syncTabsToMpc &&
        !preview.mockMode &&
        !generic &&
        previous != null &&
        (previous['tab'] != item['tab'] || previous['screen'] != item['screen'])) {
      _localTabSwitchHoldUntil = DateTime.now().add(const Duration(milliseconds: 1400));
      unawaited(_tabSync.syncToScreen(doc: this, previousScreen: previous, targetScreen: item));
    }
  });

  Future<Json> prepareAiDraft(
    String baseRevision,
    String catalogueDigest,
    List<dynamic> batches, {
    bool newScreens = false,
    bool fullRefactor = false,
  }) async {
    final path = source;
    if (busy || path == null || inspection?['revision'] != baseRevision) {
      throw const BridgeException('Stale document. Recreate the proposal.');
    }
    _timeline.temp ??= await _createScratch('synthyboy-studio-');
    final output = p.join(_timeline.temp!, 'ai-draft-${++_timeline.sequence}');
    return await bridge.call(newScreens ? 'aiNewScreens' : 'aiDraft', {
      'source': path,
      'output': output,
      'revision': baseRevision,
      'catalogueDigest': catalogueDigest,
      (newScreens ? 'screens' : 'batches'): batches,
      ...adapterArgs,
      if (fullRefactor) 'preserveFunctions': true,
    }) as Json;
  }

  Future<void> createScreen(String name, int tab) => _createPage('createScreens', {
    'screens': [
      {'name': name, 'tab': tab, 'placements': [], 'qlinks': []},
    ],
  });

  Future<void> createDashboard(String name, List<Json> templates, {bool front = false}) =>
      _createPage('createDashboard', {'name': name, 'templates': templates, 'front': front});

  Future<Json> prepareArtwork(String baseRevision, List<Json> replacements) async {
    if (!generic || busy || source == null || inspection?['revision'] != baseRevision) {
      throw const BridgeException('Stale generic document.');
    }
    _timeline.temp ??= await _createScratch('synthyboy-studio-');
    return await bridge.call('artworkDraft', {
      'source': source,
      'output': p.join(_timeline.temp!, 'art-draft-${++_timeline.sequence}'),
      'revision': baseRevision,
      'replacements': replacements,
      ...adapterArgs,
    }) as Json;
  }

  Future<void> importParameterCatalogue(String metadata) => _importCatalogue(
    'importParameterCatalogue',
    {'metadata': metadata},
    'User-declared parameter metadata imported; hardware compatibility unverified.',
  );

  Future<void> importGpuCatalogue(String directory) => _importCatalogue('importGpuCatalogue', {
    'directory': directory,
  }, 'Foreign GPU catalogue imported; external renderer output is not hardware approval.');

  Future<void> editGpuPlacement(Json view, List<int> rect, String revision) => _importCatalogue(
    'editGpuPlacement',
    {'view': view['id'], 'screen': view['screen'], 'rect': rect},
    'GPU placement saved. Device support is declared by the plugin; hardware compatibility is unverified.',
    expected: revision,
  );

  Future<void> _importCatalogue(String method, Json args, String message, {String? expected}) =>
      _run(() async {
        final path = source;
        if (!generic || path == null) return;
        if (expected != null && inspection?['revision'] != expected) {
          throw const BridgeException('Stale GPU placement gesture.');
        }
        final output = await _timeline.nextSnapshot();
        final result = await bridge.call(method, {
          'source': path,
          'output': output,
          'revision': inspection!['revision'],
          ...args,
          ...adapterArgs,
        }) as Json;
        final next = await _read(output, screen);
        if (next.$1['revision'] != result['revision']) {
          throw const BridgeException('Catalogue revision mismatch.');
        }
        _commit(output, next);
        _timeline.recordEdit(output, result['revision'] as String);
        notice = message;
      });

  Future<void> _createPage(String method, Json spec) => _run(() async {
    final path = source;
    if (path == null) return;
    final output = await _timeline.nextSnapshot();
    final result = await bridge.call(method, {
      'source': path,
      'output': output,
      'revision': inspection!['revision'],
      ...spec,
      ...adapterArgs,
    }) as Json;
    final next = await _read(output, (result['screens'] as List).first as Json);
    if (next.$1['revision'] != result['revision']) {
      throw const BridgeException('New screen revision mismatch.');
    }
    await _refreshSkinCatalogue(output);
    _commit(output, next);
    _timeline.recordEdit(output, result['revision'] as String);
    diagnostics = (result['diagnostics'] as List).cast<Json>();
    notice = 'New screen created. Hardware compatibility is not established.';
  });

  Future<void> approveAiDraft(Json draft) => _run(() async {
    final path = source;
    if (path == null || inspection?['revision'] != draft['baseRevision']) {
      throw const BridgeException('Stale proposal. Recreate it.');
    }
    final actual = await bridge.call(generic ? 'openGeneric' : 'inspect', {'source': path}) as Json;
    if (actual['revision'] != draft['baseRevision']) {
      throw const BridgeException('Source changed externally.');
    }
    final catalogue = await bridge.call('aiRegistry', {'source': path, ...adapterArgs}) as Json;
    if (catalogue['digest'] != draft['catalogueDigest']) {
      throw const BridgeException('Capability catalogue changed.');
    }
    final temp = _timeline.temp;
    if (temp == null) throw const BridgeException('No draft workspace available.');
    final output = storeJoin(temp, 'snapshot-${++_timeline.sequence}');
    final copy = await bridge.call('exportDocument', {
      'source': draft['output'],
      'output': output,
      'revision': draft['revision'],
      'format': 'source',
      ...adapterArgs,
    }) as Json;
    final check = await bridge.call('validate', {
      'source': output,
      if (binding.reference && !generic) 'requireSchema': true,
      ...adapterArgs,
    }) as Json;
    if ((binding.reference && !generic && check['scope'] != 'reference-schema') ||
        check['revision'] != draft['revision'] ||
        copy['revision'] != draft['revision'] ||
        (check['diagnostics'] as List).any((d) => d['severity'] == 'error')) {
      throw const BridgeException('Draft changed or failed validation.');
    }
    final created = (draft['screens'] as List?) ?? [];
    final next = await _read(output, created.isEmpty ? screen : created.first as Json);
    final latest = await bridge.call(generic ? 'openGeneric' : 'inspect', {'source': path}) as Json;
    if (latest['revision'] != draft['baseRevision'] || next.$1['revision'] != draft['revision']) {
      throw const BridgeException('Proposal revision changed.');
    }
    if (draft['revision'] == draft['baseRevision']) {
      notice = 'No changes.';
      return;
    }
    await _refreshSkinCatalogue(output);
    _commit(output, next);
    _timeline.recordEdit(output, draft['revision'] as String);
    notice = 'AI proposal approved. Undo restores the previous snapshot.';
  });

  Future<void> exportPalette(String output) => _run(() async {
    if (generic) throw const BridgeException('This operation requires a native skin.');
    if (source == null) return;
    await bridge.call('exportPalette', {
      'source': source,
      'output': output,
      'revision': inspection!['revision'],
    });
    notice = 'Palette exported to $output';
  });

  Future<void> openSkinZip(String archive) => _run(() async {
    final folder = await _createScratch('studio-zip-');
    final project = await bridge.call('projectImport', {
      'source': archive,
      'store': p.join(folder, 'imported'),
    }) as Json;
    await _openSource(project['path'] as String);
    _timeline.temp = folder;
  });

  /// New empty skin: screens only, no controls, no pictures, no shared definitions.
  Future<void> newSkin() => _run(() async {
    // A previous studio workspace may own _timeline.temp. Never place a new skin in it.
    final folder = await _createScratch('synthyboy-studio-', standalone: true);
    final output = p.join(folder, 'new-skin-${++_timeline.sequence}');
    await bridge.call('blankSkin', {'output': output});
    await _openSource(output);
    _timeline.temp = folder;
  });

  Future<void> auditLayout() => _run(() async {
    if (source == null || screen == null) return;
    final result = await bridge.call('auditLayout', {
      'source': source,
      'revision': inspection!['revision'],
      'tab': screen!['tab'],
      'screen': screen!['screen'],
      ...adapterArgs,
    }) as Json;
    if (result['revision'] != inspection?['revision']) {
      throw const BridgeException('Stale layout review.');
    }
    diagnostics = (result['diagnostics'] as List).cast<Json>();
    notice = 'Advisory visual review: ${diagnostics.length} findings.';
  }, label: 'Reviewing layout…');

  Future<void> validate() => _run(() async {
    if (source == null) return;
    final result = await bridge.call('validate', {'source': source, ...adapterArgs}) as Json;
    if (result['revision'] != inspection?['revision']) {
      throw const BridgeException('Source changed during validation.');
    }
    diagnostics = (result['diagnostics'] as List).cast<Json>();
    notice = result['scope'] == 'native-structure'
        ? 'Native structure checked. Device compatibility has not been verified.'
        : 'Schema and semantic check completed (not hardware approval).';
  }, label: 'Validating skin…');

  Future<void> exportDocument(String output, {bool native = false}) => _run(
    () async {
      if (source == null) return;
      await bridge.call('exportDocument', {
        'source': source,
        'output': output,
        'revision': inspection!['revision'],
        'format': native ? 'native' : 'source',
        ...adapterArgs,
      });
      notice = 'Skin exported to $output';
    },
    label: 'Exporting skin…',
    blocking: true,
  );
}
