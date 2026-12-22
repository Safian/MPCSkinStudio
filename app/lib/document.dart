// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async' show unawaited;
import 'dart:math' show Random;

import 'mpc/readings_stub.dart' if (dart.library.io) 'mpc/readings.dart';
import 'project_chat.dart';

import 'package:crypto/crypto.dart' show sha256;

import 'catalogue_preview.dart';

import 'dart:convert';
import 'dart:ui';

import 'package:flutter/foundation.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:path/path.dart' as p;

import 'tool_bridge.dart';
import 'core/parameter_catalogue.dart';
import 'core/plugin_export_layout.dart' show PluginFiles;
import 'core/skin_store.dart' show storeJoin, storeWithin;
import 'core/studio_log.dart';
import 'ai_settings.dart';
import 'geometry.dart';
import 'label_layout.dart';
import 'preview_state.dart';
import 'parameter_settings.dart';
import 'platform/skin_store_default.dart';
import 'platform/platform_info.dart';
import 'platform/store_image.dart' as store_image;
import 'platform/temp_space.dart';
import 'runtime/lru_cache.dart';
import 'runtime/resource_orchestrator.dart';
import 'core/skin_store_scratch_stub.dart' if (dart.library.io) 'core/skin_store_scratch_io.dart';

export 'core/skin_edits.dart' show nativeColourKeys, nativeImageKeys;

part 'document_placement.dart';
part 'document_history.dart';
part 'document_preview.dart';

/// Set at startup (main) from the platform's bridge; tests override it.
final bridgeProvider = Provider<ToolBridge>(
  (ref) => throw StateError('No tool bridge: override bridgeProvider'),
);
final documentProvider = ChangeNotifierProvider<StudioDocument>(
  (ref) => StudioDocument(ref.watch(bridgeProvider)),
);

class StudioDocument extends ChangeNotifier {
  StudioDocument(this.bridge);
  final ToolBridge bridge;
  final aiBudget = AiBudget();
  String? source;
  Json? inspection;
  Json? projection;
  Json? screen;
  String? selectedId;
  int? selectedQLinkSlot;
  final Set<String> selectedIds = {};
  List<Json> variants = [];
  List<Json> kitGroups = [];
  List<Json> _parameterRows = [];
  List<Json>? _displayRows;
  List<Json> get parameters => _displayRows ??= preview.settings.isEmpty
      ? _parameterRows
      : [
          for (final row in _parameterRows)
            if (preview.settings[row['index']] case final setting?)
              {...row, 'name': setting.name, 'metadata': setting.metadata}
            else
              row,
        ];
  set parameters(List<Json> rows) {
    _parameterRows = rows;
    _displayRows = null;
  }

  ParameterSettings parameterSettings(int id) =>
      preview.settings[id] ??
      (nodes.where((n) => n['previewParameter'] == id).firstOrNull?['hostPreview']
          as ParameterSettings?) ??
      ParameterSettings.fromRow(
        id,
        _parameterRows.where((r) => r['index'] == id).firstOrNull,
        preview.values[id] ??
            (nodes.where((n) => n['previewParameter'] == id).firstOrNull?['pluginReading']?['value']
                    as num?)
                ?.toDouble(),
      );

  late final _timeline = _DocumentHistory(this);

  void _useSettings(Map<int, ParameterSettings> settings) {
    if (identical(preview.settings, settings)) return;
    preview.values.removeWhere((id, _) => settings[id] != preview.settings[id]);
    preview.settings = settings;
    _displayRows = null;
  }

  ParameterCatalogue binding = ParameterCatalogue.none;
  Json colourRoles = {};
  final PreviewState preview = PreviewState();
  /// Lightweight ticker for high-frequency Play-mode knob/slider drags so the
  /// canvas repaints at 120 fps without rebuilding the entire Workspace tree.
  final ValueNotifier<int> previewTick = ValueNotifier<int>(0);

  /// Device photo layer: a real MPC XL capture of the open screen drawn over the preview at partial opacity.
  bool showPhoto = false;
  double photoOpacity = 0.3;
  final LruCache<String, Uint8List?> _photos = LruCache<String, Uint8List?>(
    maxEntries: 16,
    maxBytes: 32 * 1024 * 1024,
    sizeOf: (bytes) => bytes?.lengthInBytes ?? 64,
  );
  Set<String>? _photoNames;
  bool get _hasReference => isDesktop && !generic && binding.reference;
  bool hasDevicePhoto(String name) =>
      _hasReference && (_photoNames?.contains(name.trim().toLowerCase()) ?? false);
  Future<Uint8List?> devicePhoto(String name) async {
    if (_photos.containsKey(name)) return _photos.get(name);
    final result = await bridge.call('deviceReference', {'name': name}) as Json;
    final image = result['image'] as Json?;
    final decoded = image == null ? null : base64Decode(image['pngBase64'] as String);
    _photos.put(name, decoded);
    return decoded;
  }

  Future<void> loadPhotoNames() async {
    if (_photoNames != null || !_hasReference) return;
    try {
      final result = await bridge.call('deviceReference', {'name': ''}) as Json;
      _photoNames = {for (final n in result['available'] as List) (n as String).toLowerCase()};
    } catch (_) {
      _photoNames = {};
    }
    if (!_disposed) notifyListeners();
  }

  void setShowPhoto(bool show) {
    showPhoto = show;
    notifyListeners();
  }

  void setPhotoOpacity(double value) {
    photoOpacity = value.clamp(0.0, 1.0).toDouble();
    notifyListeners();
  }

  bool livePreview = false;
  /// When false, Play mode runs 100% locally (no LiveSkinControl SSH send and no PluginFeed polling).
  bool liveControlEnabled = true;
  String? mpcOverlayState;
  final Map<int, ({DateTime started, int updates})> _interactionStats = {};

  /// Editor-only: layers hidden on the canvas (not written to the skin).
  final _hidden = <(Object?, Object?), Set<String>>{};
  final _locked = <(Object?, Object?), Set<String>>{};
  (Object?, Object?) get _page => (screen?['tab'], screen?['screen']);
  Set<String> get hiddenLayers => _hidden.putIfAbsent(_page, () => <String>{});

  /// Editor-only: locked layers are skipped by canvas clicks, so they cannot be dragged by accident.
  Set<String> get lockedLayers => _locked.putIfAbsent(_page, () => <String>{});
  void toggleLocked(String id) {
    lockedLayers.contains(id) ? lockedLayers.remove(id) : lockedLayers.add(id);
    notifyListeners();
  }

  void toggleHidden(String id) {
    hiddenLayers.contains(id) ? hiddenLayers.remove(id) : hiddenLayers.add(id);
    notifyListeners();
  }

  int? previewParameter;
  bool previewPalette = true;
  Json get palette => projection?['palette'] as Json? ?? {};
  Json get activeRoles => palette['roles'] as Json? ?? colourRoles;
  List<Json> diagnostics = [];
  bool busy = false;
  bool generic = false;
  bool showFixtures = false;
  void setScreenGraphics(bool visible) {
    showFixtures = visible;
    notifyListeners();
  }

  String gpuEndpoint = '';
  int gpuRefresh = 0;
  List<Json> get gpuViews => generic ? (inspection?['gpu'] as List? ?? []).cast<Json>() : [];
  void setGpuEndpoint(String endpoint) {
    final uri = Uri.tryParse(endpoint);
    if (endpoint.isNotEmpty &&
        (uri == null ||
            uri.scheme != 'http' ||
            !['127.0.0.1', '::1'].contains(uri.host) ||
            !uri.hasPort ||
            uri.port == 0 ||
            uri.userInfo.isNotEmpty ||
            uri.hasQuery ||
            uri.hasFragment ||
            !uri.path.startsWith('/'))) {
      throw const BridgeException('Use explicit HTTP loopback IP, port and render path.');
    }
    gpuEndpoint = endpoint;
    gpuRefresh++;
    notifyListeners();
  }

  Json get adapterArgs => generic ? {'adapter': 'generic'} : {};
  String? error;
  String? notice;
  final _scratch = SessionScratch();
  final _undoFolders = UndoFolders(storeRoot());
  bool _scratchChanged = false;

  Future<String> _createScratch(String prefix, {bool standalone = false}) async {
    if (!standalone &&
        !kIsWeb &&
        activeProject != null &&
        (prefix == 'synthyboy-studio-' || prefix == 'studio-initial-')) {
      return _undoFolders.create(prefix);
    }
    final folder = await createTempFolder(prefix);
    _scratch.register(folder);
    _scratchChanged = true;
    return folder;
  }

  Future<void> _cleanupScratch() async {
    // No scan of the undo stack during ordinary edits in the same folder.
    if (!_scratchChanged) return;
    _scratchChanged = false;
    final workspace = _timeline.workspace;
    if (workspace != null) _scratch.preserve(workspace);
    await _scratch.collect(appStore, [
      if (_timeline.temp != null) _timeline.temp!,
      if (source != null) source!,
      for (final entry in _timeline.entries) entry.$1,
    ]);
  }

  String? get projectPath => _timeline.workspace;
  bool _disposed = false;

  bool get canUndo => _timeline.canUndo;
  bool get canRedo => _timeline.canRedo;
  bool get hasEdits => _timeline.hasEdits;
  List<Json> get screens => (inspection?['screens'] as List? ?? []).cast<Json>();
  List<Json> get nodes => (projection?['nodes'] as List? ?? []).cast<Json>();
  Json? get selected {
    for (final node in nodes) {
      if (node['id'] == selectedId) return node;
    }
    return null;
  }

  List<Json> get selectedNodes => nodes.where((n) => selectedIds.contains(n['id'])).toList();
  Map<String, Rect> get editableSelection => {
    for (final node in selectedNodes)
      if (node['editable'] == true) node['id'] as String: nodeRect(node),
  };
  bool get allSelectedEditable =>
      selectedIds.isNotEmpty && editableSelection.length == selectedIds.length;

  Future<void> _run(
    Future<void> Function() action, {
    String? label,
    bool blocking = false,
  }) async {
    if (busy || _disposed) return;
    busy = true;
    error = null;
    notice = null;
    notifyListeners();
    final taskId = label != null
        ? studioOrchestrator.observer?.onTaskStarted(
            label: label,
            blocking: blocking,
          )
        : null;
    try {
      if (activeProject != null) _undoFolders.markSaved(false);
      await action();
      if (_timeline.workspace != null) await _timeline.checkpoint();
      await _timeline.autosave();
      if (activeProject != null && !needsSave) _undoFolders.markSaved(true);
    } catch (e) {
      error = e.toString();
      StudioLog.error('error', 'Document action failed${label == null ? '' : ' ($label)'}', error: e);
    } finally {
      if (taskId != null) {
        studioOrchestrator.observer?.onTaskFinished(taskId);
      }
      try {
        await _cleanupScratch();
      } catch (e) {
        _scratchChanged = true;
        error ??= 'Could not clean up temporary snapshots: $e';
      } finally {
        busy = false;
        if (_disposed) {
          if (!kIsWeb) await _releaseScratch();
        } else {
          notifyListeners();
          _drainPendingMpcView();
        }
      }
    }
  }

  void clearNotice() {
    notice = null;
    notifyListeners();
  }

  void clearError() {
    error = null;
    notifyListeners();
  }

  void reportError(Object e) {
    error = e.toString();
    StudioLog.error('error', 'Reported error', error: e);
    notifyListeners();
  }

  Future<(Json, Json?, Json?, List<Json>)> _read(
    String path,
    Json? preferred, {
    bool? genericMode,
  }) async {
    final mode = genericMode ?? generic;
    final info = await bridge.call(mode ? 'openGeneric' : 'inspect', {'source': path}) as Json;
    final list = (info['screens'] as List).cast<Json>();
    Json? choice;
    for (final item in list) {
      if (item['tab'] == preferred?['tab'] && item['screen'] == preferred?['screen']) {
        choice = item;
        break;
      }
    }
    choice ??= list.isEmpty ? null : list.first;
    final data = choice == null ? null : await _projection(path, choice, genericMode: mode);
    if (data != null && data['revision'] != info['revision']) {
      throw const BridgeException('Document changed while opening. Reopen it.');
    }
    // Only the generic dashboard consumes the full per-skin variant list.
    if (!mode) return (info, choice, data, <Json>[]);
    final factory =
        await bridge.call('componentFactory', {'source': path, 'adapter': 'generic'}) as Json;
    if (factory['revision'] != info['revision']) {
      throw const BridgeException('Factory revision changed.');
    }
    return (info, choice, data, (factory['variants'] as List).cast<Json>());
  }

  Future<Json> _projection(String path, Json item, {bool? genericMode}) async =>
      await bridge.call('renderProjection', {
        'source': path,
        'tab': item['tab'],
        'screen': item['screen'],
        if (genericMode ?? generic) 'adapter': 'generic',
      }) as Json;

  Future<void> _detachProject({bool keepSettings = false, String? nextPath}) async {
    if (!kIsWeb && needsSave && !keepSettings && _timeline.temp != null) {
      _scratch.preserve(_timeline.temp!);
    }
    await _undoFolders.release(saved: !needsSave || keepSettings, nextPath: nextPath);
    if (!keepSettings) {
      _feed.stop();
      _viewFollower.stop();
      _pendingMpcView = null;
      mpcOverlayState = null;
      preview.live = const {};
      preview.mockMode = false;
      chat = ProjectChat();
      _layerClipboard = null;
      _timeline.settingsByIndex.clear();
      _useSettings(const {});
    }
    _timeline.savedSettings = preview.settings;
    _scratchChanged = true;
    showFixtures = false;
    activeProject = null;
    _timeline.savedSource = null;
    _timeline.savedRevision = null;
    _hidden.clear();
    _locked.clear();
  }

  final _feed = PluginFeed();
  final _viewFollower = MpcViewFollower();
  String? _pendingMpcView;

  static const _viewAliases = {
    'play1': 'play',
    'oscnoise': 'noise',
    'mixer': 'mix',
    'filternote': 'note',
    'filtervelo': 'velo',
  };

  Json? _matchScreenForView(String view) {
    final normalized = view.trim().toLowerCase();
    final target = _viewAliases[normalized] ?? normalized;
    for (final item in screens) {
      final name = (item['name']?.toString() ?? '').toLowerCase().replaceAll(' ', '');
      if (name == target) return item;
    }
    return null;
  }



  Future<void> _refreshSkinCatalogue(String path) async {
    if (generic || binding.reference) return;
    final derived = await ParameterCatalogue.fromStore(
      appStore,
      path,
      name: (activeProject?['name'] as String?) ?? binding.name,
    );
    final next = binding.syncWithSkin(derived);
    if (jsonEncode(next.record) == jsonEncode(binding.record)) return;
    binding = next;
    final project = activeProject;
    if (project != null) {
      project['parameterCatalogue'] = next.record;
      await next.save(appStore, project);
    }
  }

  void _commit(String path, (Json, Json?, Json?, List<Json>) result) {
    source = path;
    store_image.assetRevision = (result.$1['revision'] ?? '').toString();
    inspection = result.$1;
    screen = result.$2;
    _setProjection(result.$3);
    variants = result.$4;
    loadPhotoNames();
    if (generic) parameters = (inspection?['parameters'] as List? ?? []).cast<Json>();
    selectedId = null;
    selectedIds.clear();
    diagnostics = [];
  }

  Future<T> _withBinding<T>(ParameterCatalogue next, bool mode, Future<T> Function() read) async {
    final target = bridge;
    final previous = target is PlainAwareBridge ? target.plainParameters : null;
    if (target is PlainAwareBridge) target.plainParameters = !mode && !next.reference;
    try {
      final result = await read();
      if (!mode && kitGroups.isEmpty) {
        try {
          await loadKit();
        } catch (e) {
          // A missing catalogue must not prevent opening a valid document.
          notice = 'The widget library could not be loaded: $e';
        }
      }
      final rows = mode
          ? <Json>[]
          : next.rows.isNotEmpty
          ? next.rows
          : (await bridge.call('resolveParameters') as List).cast<Json>();
      final roles = mode || !next.reference
          ? <String, dynamic>{}
          : await bridge.call('colourRoles') as Json;
      parameters = rows;
      colourRoles = roles;
      binding = next;
      showPhoto = false;
      return result;
    } catch (_) {
      if (target is PlainAwareBridge && previous != null) target.plainParameters = previous;
      rethrow;
    }
  }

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

  ProjectChat chat = ProjectChat();
  String _workspaceChat(String directory) =>
      storeJoin(storeRoot(), 'chats/${sha256.convert(utf8.encode(directory))}.json');

  /// The Skin Projects record being edited (`project.json` plus `path` of its skin); edits are copied back after each change.
  Json? activeProject;
  bool get needsSave => _timeline.needsSave;

  Future<void> retryAutosave() async {
    if (activeProject != null && needsSave) await _run(() async {});
  }

  Future<void> openSkinProject(Json record) async {
    if (busy || _disposed) return;
    final generic = record['format'] == 'generic';
    final plugin = ParameterCatalogue.parse(record['parameterCatalogue']);
    final settings = ParameterSettings.decode(record['parameterSettings']);
    final path = record['path'] as String;
    final chatPath = p.posix.join(
      p.posix.dirname(path.replaceAll('\\', '/')),
      'agent-chat.json',
    );
    // Call _openSource() directly (not open()) to avoid _run() toggling busy
    // and to keep busy held across the whole operation.
    busy = true;
    error = null;
    notice = null;
    notifyListeners();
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
      await _timeline.autosave();
      if (activeProject != null && !needsSave) _undoFolders.markSaved(true);
    } catch (e) {
      error = e.toString();
      StudioLog.error('error', 'openSkinProject failed', error: e);
    } finally {
      busy = false;
      if (_disposed) {
        if (!kIsWeb) await _releaseScratch();
      } else {
        notifyListeners();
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
          ParameterCatalogue.fromSkin(
            files,
            name: (activeProject?['name'] as String?) ?? 'Skin',
          );
      binding = nextBinding;
      _useSettings(const {});
      _timeline.savedSettings = const {};
      final project = activeProject;
      if (project != null) {
        project['parameterCatalogue'] = nextBinding.record;
        await nextBinding.save(appStore, project);
      }
      final next = await _read(output, null);
      _commit(output, next);
      preview.clear();
      previewParameter = null;
      _hidden.clear();
      _locked.clear();
      _timeline.recordEdit(output, next.$1['revision'] as String);
      notice = 'Project updated from the MPC.';
      StudioLog.info(
        'import',
        'takeMpcSkin complete (${nextBinding.rows.length} catalogue rows, ${nodes.length} nodes)',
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
      if (!_disposed) notifyListeners();
    }
  }

  Future<void> exportProjectZip(String output) => _run(() async {
    final record = activeProject;
    if (record == null || source == null) return;
    await bridge.call('projectExportZip', {'skin': source, 'output': output});
    notice = 'Skin zip written to $output';
  }, label: 'Exporting skin ZIP…', blocking: true);

  /// The project skin as zip bytes (no folder needed: the browser downloads them, the phone saves them).
  Future<Uint8List?> projectZipBytes() async {
    Uint8List? bytes;
    await _run(() async {
      if (activeProject == null || source == null) return;
      final result = await bridge.call('projectExportZip', {'skin': source}) as Json;
      bytes = result['bytes'] as Uint8List;
    }, label: 'Preparing skin ZIP…', blocking: true);
    return bytes;
  }

  Future<Uint8List?> exportPackage({String? output}) async {
    Uint8List? bytes;
    await _run(() async {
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
    }, label: 'Packaging Studio project…', blocking: true);
    return bytes;
  }

  Future<void> exportProjectFolder(String output) => _run(() async {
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
  }, label: 'Exporting project folder…', blocking: true);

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
    _hidden.clear();
    _locked.clear();
    await _refreshSkinCatalogue(output);
    _commit(output, next);
    _timeline.recordEdit(output, result['revision'] as String);
    notice = 'Page edit staged; hardware compatibility unverified.';
  });

  Future<void> selectScreen(Json item) => _run(() async {
    final path = source;
    if (path == null) return;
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
  });

  void selectNode(String? id, {bool toggle = false, int? qLinkSlot}) {
    if (busy) return;
    selectedQLinkSlot = qLinkSlot;
    if (!toggle) selectedIds.clear();
    if (id != null) {
      if (toggle && selectedIds.contains(id)) {
        selectedIds.remove(id);
      } else {
        selectedIds.add(id);
      }
    }
    selectedId = id != null && selectedIds.contains(id)
        ? id
        : (selectedIds.isEmpty ? null : selectedIds.last);
    notifyListeners();
  }

  Future<void> editBounds(List<int> rect) async {
    final node = selected;
    if (node != null && node['editable'] != true && node['definitionEditable'] == true) {
      await _apply([
        {
          'op': 'setDefinitionBounds',
          'definition': node['definitionOwner'],
          'index': node['definitionIndex'],
          'rect': rect,
        },
      ]);
      return;
    }
    if (node == null || node['editable'] != true) {
      reportError(const BridgeException('This instance is read-only.'));
      return;
    }
    await _apply([
      {'op': 'setBounds', 'index': node['topIndex'], 'rect': rect},
    ]);
  }

  Future<void> editBackgroundColour(String colour) async {
    if (generic) {
      await _apply([
        {'op': 'setBackgroundColour', 'colour': colour},
      ]);
    }
  }

  Future<void> editGeometry(Map<String, Rect> rects) async {
    if (rects.isEmpty || busy) return;
    final editable = {
      for (final node in nodes)
        if (node['editable'] == true) node['id']: node,
    };
    if (rects.keys.any((id) => !editable.containsKey(id))) {
      reportError(const BridgeException('Selection contains a read-only instance.'));
      return;
    }
    await _apply([
      for (final entry in rects.entries)
        {
          'op': 'setBounds',
          'index': editable[entry.key]!['topIndex'],
          'rect': integerRect(entry.value),
        },
    ]);
  }

  Json? swapTarget(Json source, Rect proposed) => _Placement(this).target(source, proposed);
  List<Json> get placementPeers => _Placement(this).peers;
  bool get canSwapContainers => _Placement(this).containers != null;

  Future<void> swapControls(Json first, Json second) async {
    final moves = _Placement(this).swap(first, second);
    if (moves != null) await editGeometry(moves);
  }

  Future<void> swapContainers() async {
    final moves = _Placement(this).containers;
    if (moves != null) await editGeometry(moves);
  }

  Future<void> align(AlignEdge edge) =>
      allSelectedEditable ? editGeometry(alignRects(editableSelection, edge)) : Future.value();
  Future<void> distribute({required bool horizontal}) => allSelectedEditable
      ? editGeometry(distributeRects(editableSelection, horizontal: horizontal))
      : Future.value();

  Future<void>? _pendingLayerCopy;
  ({String entry, Rect bounds, int tab, int screen, int index, String name})? _layerClipboard;
  bool get canPasteLayer =>
      _layerClipboard != null && !busy && !livePreview && projection?['editablePage'] == true;

  bool get acceptsLayerPasteShortcut =>
      canPasteLayer || (_pendingLayerCopy != null && !livePreview);

  bool canChangeLayer(Json? node) =>
      !busy &&
      !livePreview &&
      node != null &&
      node['editable'] == true &&
      node['id'] == 'root/${node['topIndex']}' &&
      !lockedLayers.contains(node['id']) &&
      nodes.any((candidate) => identical(candidate, node));

  Future<void> copyLayer(Json node) async {
    final path = source, page = screen, revision = inspection?['revision'];
    if (path == null || page == null || revision is! String || !canChangeLayer(node)) return;
    final copy = _run(() async {
      final result = await bridge.call('copyInstance', {
        'source': path,
        'revision': revision,
        'tab': page['tab'],
        'screen': page['screen'],
        'index': node['topIndex'],
        ...adapterArgs,
      }) as Json;
      _layerClipboard = (
        entry: result['entry'] as String,
        bounds: nodeRect(node),
        tab: page['tab'] as int,
        screen: page['screen'] as int,
        index: node['topIndex'] as int,
        name: result['name'] as String,
      );
      notice = 'Layer copied.';
    });
    _pendingLayerCopy = copy;
    try {
      await copy;
    } finally {
      if (identical(_pendingLayerCopy, copy)) _pendingLayerCopy = null;
    }
  }

  Future<void> pasteLayer({Offset? at}) async {
    final pending = _pendingLayerCopy;
    if (pending != null) {
      await pending;
      if (error != null) return;
    }
    final copied = _layerClipboard, current = screen;
    final board = projection?['rect'] as List?;
    if (copied == null || current == null || board == null || !canPasteLayer) return;
    final bounds = copied.bounds;
    final width = (board[2] as num).toDouble(), height = (board[3] as num).toDouble();
    final dx = (width - bounds.width).clamp(0, width).toDouble();
    final dy = (height - bounds.height).clamp(0, height).toDouble();
    final fromSource = current['tab'] == copied.tab && current['screen'] == copied.screen;
    final original = fromSource
        ? nodes
              .where(
                (node) => node['id'] == 'root/${node['topIndex']}' && node['name'] == copied.name,
              )
              .toList()
        : const <Json>[];
    final origin = original.length == 1 ? nodeRect(original.single).topLeft : bounds.topLeft;
    final proposed = at ?? origin + const Offset(8, 8);
    final target = Offset(proposed.dx.clamp(0, dx).toDouble(), proposed.dy.clamp(0, dy).toDouble());
    await _apply([
      {
        'op': 'pasteInstance',
        'entry': copied.entry,
        if (fromSource) 'anchor': copied.index,
        'rect': integerRect(target & bounds.size),
      },
    ], selectInserted: true);
  }

  int? backwardTarget(Json node) {
    if (!canChangeLayer(node)) return null;
    final index = node['topIndex'] as int;
    final lower = {
      for (final item in nodes)
        if (item['id'] == 'root/${item['topIndex']}') item['topIndex'] as int: item,
    };
    final bounds = nodeRect(node);
    int? previous;
    for (var candidate = index - 1; candidate >= 0; candidate--) {
      final other = lower[candidate];
      if (!canChangeLayer(other) || other == null) break;
      previous ??= candidate;
      if (!hiddenLayers.contains(other['id']) &&
          preview.visible(other) &&
          bounds.overlaps(nodeRect(other))) {
        return candidate;
      }
    }
    return previous;
  }

  Future<void> sendLayerBackward(Json node) async {
    final target = backwardTarget(node);
    if (target == null) return;
    final index = node['topIndex'] as int;
    await _run(() async {
      await _applyNow(
        [
          {'op': 'reorderInstance', 'index': index, 'target': target},
        ],
        selection: {'root/$target'},
      );
      _shiftLayerState(
        (current) => current == index
            ? target
            : (current >= target && current < index ? current + 1 : current),
      );
    });
  }

  void _shiftLayerState(int Function(int) remap) {
    for (final layers in [hiddenLayers, lockedLayers]) {
      final shifted = <String>{};
      for (final id in layers) {
        final parts = id.split('/');
        final index = parts.length > 1 && parts.first == 'root' ? int.tryParse(parts[1]) : null;
        if (index != null) parts[1] = remap(index).toString();
        shifted.add(parts.join('/'));
      }
      layers
        ..clear()
        ..addAll(shifted);
    }
  }

  Future<void> duplicate(Json template, Rect rect, String revision) async {
    if (template['editable'] != true ||
        revision != inspection?['revision'] ||
        !nodes.any((n) => identical(n, template))) {
      return;
    }
    final index = template['topIndex'] as int;
    await _apply(
      [
        {'op': 'duplicateInstance', 'index': index, 'rect': integerRect(rect)},
      ],
      selection: {'root/${index + 1}'},
    );
  }

  List<Json> componentParts(Json instance) {
    final definition = instance['definition'];
    if (definition == null) return const [];
    final prefix = "${instance['id']}/";
    final seen = <int>{};
    return [
      for (final part in nodes)
        if ((part['id'] as String).startsWith(prefix) && part['definitionOwner'] == definition)
          if (part['definitionIndex'] case final int index when seen.add(index)) part,
    ];
  }

  Future<void> editComponentLabelSize(
    Json instance,
    Json part,
    double height, {
    required bool shared,
  }) async {
    if (busy ||
        livePreview ||
        selectedIds.length != 1 ||
        !identical(instance, selected) ||
        instance['editable'] != true ||
        lockedLayers.contains(instance['id']) ||
        lockedLayers.contains(part['id']) ||
        part['definitionEditable'] != true ||
        !componentParts(instance).any((item) => identical(item, part))) {
      return;
    }
    await _apply([
      {
        'op': 'setComponentLabelFont',
        'index': instance['topIndex'],
        'definition': instance['definition'],
        'part': part['definitionIndex'],
        'height': height,
        'scope': shared || (instance['definitionReferences'] as int? ?? 1) <= 1
            ? 'shared'
            : 'instance',
      },
    ]);
  }

  Json _fitLabelEdit(Json node, Size size) => {
    'op': 'fitLabelBounds',
    if (node['editable'] == true)
      'index': node['topIndex']
    else ...{
      'definition': node['definitionOwner'],
      'index': node['definitionIndex'],
    },
    'width': size.width.ceil(),
    'height': size.height.ceil(),
  };

  Future<void> fitSelectedLabel() async {
    final node = selected;
    if (node == null || selectedIds.length != 1) return;
    final fitted = fittedLabelRect(node);
    if (fitted != null && fitted.size != nodeRect(node).size) {
      await _apply([_fitLabelEdit(node, fitted.size)]);
    }
  }

  Rect? fittedLabelRect(Json node, [Json operation = const {}]) {
    if (node['type'] != 'Label' ||
        (node['editable'] != true && node['definitionEditable'] != true) ||
        lockedLayers.contains(node['id']) ||
        lockedLayers.contains("root/${node['topIndex']}") ||
        projection == null ||
        livePreview) {
      return null;
    }
    final data = {...node['data'] as Json};
    final changed = {...node, 'data': data};
    switch (operation['op']) {
      case 'setLabelText':
        data['text'] = operation['text'];
      case 'setLabelFont':
        final height = operation['height'];
        if (height is! num || !height.isFinite || height < 1 || height > 256) return null;
        final style = {...?data['textStyle'] as Json?};
        style['font'] = {
          for (final key in ['name', 'style', 'height']) key: operation[key],
        };
        data['textStyle'] = style;
        if (!generic) changed.remove('fontEm');
      case 'setDirectBinding':
      case 'setBinding':
        if (node['labelSpec'] != null) return null;
        changed['previewParameter'] = operation['parameter'];
        changed['handle'] = "Parameter ${operation['parameter']}";
      case null:
        break;
      default:
        return null;
    }
    final label = LabelLayout(changed, preview);
    if (label.text.isEmpty) return null;
    return nodeRect(node).topLeft & label.size;
  }

  Future<void> editProperty(Json node, Json operation) async {
    if (!identical(node, selected) || selectedIds.length != 1) return;
    if (node['editable'] == true) {
      final fitted = fittedLabelRect(node, operation);
      await _apply([
        {...operation, 'index': node['topIndex']},
        if (fitted != null && fitted.size != nodeRect(node).size) _fitLabelEdit(node, fitted.size),
      ]);
    } else if (node['definitionEditable'] == true) {
      // A part of a shared component definition: the edit applies to every instance.
      await _apply([
        {...operation, 'definition': node['definitionOwner'], 'index': node['definitionIndex']},
      ]);
    }
  }

  Future<void> setComponentBackground(
    Json instance, {
    required String colour,
    required String state,
    int radius = 0,
    Uint8List? bytes,
    bool clearImage = false,
  }) async {
    if (busy ||
        generic ||
        binding.reference ||
        livePreview ||
        selectedIds.length != 1 ||
        !identical(instance, selected) ||
        instance['definition'] == null ||
        lockedLayers.contains(instance['id']) ||
        lockedLayers.contains("root/${instance['topIndex']}") ||
        (instance['editable'] != true && instance['definitionEditable'] != true)) {
      return;
    }
    await _apply([
      {
        'op': 'setDefinitionBackground',
        'definition': instance['definition'],
        'colour': colour,
        'state': state,
        'radius': radius,
        if (bytes != null) 'bytes': bytes,
        if (clearImage) 'clearImage': true,
      },
    ]);
  }

  Future<void> applyControlFinish(Map<String, Uint8List> images, Map<String, String> roles) =>
      _apply([
        {'op': 'controlFinish', 'images': images, 'roles': roles},
      ]);

  Future<void> fillEmptyBackgrounds(int count, Uint8List? image) => _apply([
    {
      'op': 'fillEmptyBackgrounds',
      'count': count,
      if (image == null) 'reuse': true else 'bytes': image,
    },
  ]);

  /// Screen background (transparent by default): a colour as eight-digit ARGB hex, or a PNG picture.
  Future<void> setScreenBackground({
    String? colour,
    String? imagePath,
    Uint8List? imageBytes,
    bool clearImage = false,
  }) => _apply([
    if (colour != null) {'op': 'setBackgroundColour', 'colour': colour},
    if (clearImage)
      {'op': 'setBackgroundImage', 'clear': true}
    else if (imagePath != null || imageBytes != null)
      {
        'op': 'setBackgroundImage',
        if (imagePath != null) 'path': imagePath,
        if (imageBytes != null) 'bytes': imageBytes,
      },
  ]);



  Future<void> setQLink(int slot, int parameter, Json expectedProjection) async {
    if (!identical(expectedProjection, projection)) return;
    await _apply([
      {'op': 'setQLink', 'slot': slot, 'parameter': parameter},
    ]);
  }

  Future<void> setQLinkDirection(String direction, Json expectedProjection) async {
    if (!identical(expectedProjection, projection)) return;
    await _apply([
      {'op': 'setQLinkDirection', 'direction': direction},
    ]);
  }

  Future<void> editPalette(List<Json> edits, String expectedRevision) async {
    if (inspection?['revision'] != expectedRevision) return;
    await _apply(edits);
  }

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

  /// The UI tab's elements: the MPC's own widgets (SDK widget catalogue). No plugin skin is read for them.
  Future<void> loadKit() async {
    final catalogue = await bridge.call('kitCatalogue', {}) as Json;
    kitGroups = (catalogue['groups'] as List).cast<Json>();
    if (!_disposed && !busy) notifyListeners();
  }

  Json? kitItem(String id) {
    for (final group in kitGroups) {
      for (final item in (group['items'] as List).cast<Json>()) {
        if (item['id'] == id) return item;
      }
    }
    return null;
  }

  bool canBindControl(Json node) {
    if (generic ||
        binding.reference ||
        livePreview ||
        projection?['editablePage'] != true ||
        selectedIds.length != 1 ||
        !identical(selected, node) ||
        node['editable'] != true ||
        node['id'] != "root/${node['topIndex']}" ||
        node['definition'] != null ||
        lockedLayers.contains(node['id'])) {
      return false;
    }
    final data = node['data'] as Json?;
    return node['type'] == 'Label' && data?['type'] == 'Text' ||
        node['type'] == 'Image' &&
            data?['imageType'] == 'Regular' &&
            (data?['image'] as String? ?? '').isNotEmpty;
  }

  /// Replace the selected drawing and register its preview as one undo step.
  Future<void> bindControl(
    Json node,
    String sdk,
    int id,
    List<String> options, {
    ParameterSettings? numeric,
    String prefix = '',
  }) => _run(() async {
    if (!canBindControl(node) || id < 0 || id >= 4096) return;
    final before = preview.settings;
    final value = preview.values[id];
    final current = before[id];
    if (sdk == 'combobox' && options.isEmpty && (current?.choices.isEmpty ?? true)) {
      throw const BridgeException('Add at least two menu choices.');
    }
    if (current != null && options.isNotEmpty && !listEquals(options, current.choices)) {
      throw const BridgeException(
        'This parameter already has settings. Edit its shared preview first.',
      );
    }
    if (current == null && options.length >= 2) {
      final label = (node['data']?['text'] ?? node['name'] ?? '').toString().trim();
      final match = options.indexWhere((v) => v.toLowerCase() == label.toLowerCase());
      final index = match >= 0
          ? match.toDouble()
          : sdk == 'button-toggle' && node['type'] == 'Image'
          ? 1.0
          : 0.0;
      final setting = ParameterSettings(
        name: label.isEmpty ? 'Parameter $id' : label,
        unit: '',
        min: 0,
        max: options.length - 1.0,
        step: 1,
        value: index,
        defaultValue: index,
        choices: options,
      ).checked();
      _useSettings({...before, id: setting});
    }
    try {
      if (current == null && numeric != null) _useSettings({...before, id: numeric.checked()});
      await _applyNow([
        {
          'op': 'bindControl',
          'index': node['topIndex'],
          'parameter': id,
          'sdk': sdk,
          'prefix': prefix,
        },
      ]);
      _timeline.settingsByIndex[_timeline.cursor] = preview.settings;
    } catch (_) {
      _useSettings(before);
      if (value != null) preview.values[id] = value;
      rethrow;
    }
  });

  Future<void> placeElements(List<Json> parts, {Uint8List? background}) => _run(() async {
    if (generic || projection?['editablePage'] != true || livePreview || parts.isEmpty) return;
    final roots = nodes.where((n) => n['id'] == 'root/${n['topIndex']}').toList();
    var at = roots.length;
    while (at > 0 && roots[at - 1]['editable'] != true) {
      at--;
    }
    final groups = <String>{};
    final insertedCount = parts.where((part) {
      final group = part['group'];
      return group is! String || groups.add(group);
    }).length;
    await _applyNow(
      [
        {'op': 'placeElements', 'parts': parts, if (background != null) 'background': background},
      ],
      selection: {for (var i = 0; i < insertedCount; i++) 'root/${at + i}'},
    );
    _timeline.settingsByIndex[_timeline.cursor] = preview.settings;
  });

  /// Suggest a whole-pixel origin, preferring free space on the current screen.
  Offset? suggestedPlacement(Size footprint) {
    final page = projection;
    if (page == null) return null;
    final board = nodeRect(page);
    if (footprint.isEmpty || footprint.width > board.width || footprint.height > board.height) {
      return null;
    }
    final occupied = nodes
        .where((node) => node['preview'] != 'group' || node['definitionBackground'] != null)
        .map((node) => nodeRect(node, local: false).shift(-board.topLeft))
        .where((rect) => !rect.isEmpty)
        .toList();
    return freePlacement(board.size, footprint, occupied) ??
        staggeredPlacement(board.size, footprint, occupied);
  }

  /// Places a catalogue item automatically unless an explicit position is supplied.
  Future<void> insertCatalogue(Json item, {Offset? at, Size? size}) async {
    if (busy || livePreview || projection?['editablePage'] != true) return;
    size ??= catalogueLabelSize(item, preview);
    final own = (item['size'] as List).cast<num>();
    final board = nodeRect(projection!);
    final box = integerRect(Offset.zero & (size ?? Size(own[0].toDouble(), own[1].toDouble())));
    final w = box[2].toDouble(), h = box[3].toDouble();
    final count = (item['radio'] as num?)?.toInt() ?? 1;
    final footprint = Size(w * count + 8 * (count - 1), h);
    final maxX = (board.width - footprint.width).floor();
    final maxY = (board.height - footprint.height).floor();
    if (maxX < 0 || maxY < 0) {
      reportError('This element is too large for the current screen.');
      return;
    }
    if (at == null) {
      at = suggestedPlacement(footprint);
      if (at == null) return;
    } else {
      at = Offset(at.dx.clamp(0, maxX).toDouble(), at.dy.clamp(0, maxY).toDouble());
    }
    await _apply([
      {
        'op': 'insertInstance',
        'template': item['template'],
        'name': item['title'].toString().replaceAll(RegExp(r'[^A-Za-z0-9 ]'), ''),
        'rect': integerRect(Rect.fromLTWH(at.dx, at.dy, w, h)),
      },
    ], selection: {});
  }

  /// Screen layout: [count] rectangles (panels) side by side inside the 1280x628 artboard, one structural insert each.
  Future<void> insertWindows(int count) async {
    final rectangle = kitItem('sdk:image');
    if (count < 1 || rectangle == null || projection?['editablePage'] != true) return;
    const margin = 40.0, gap = 40.0, width = 1280.0, height = 628.0;
    final panel = (width - 2 * margin - (count - 1) * gap) / count;
    for (var i = 0; i < count; i++) {
      await insertCatalogue(
        rectangle,
        at: Offset(margin + i * (panel + gap), margin),
        size: Size(panel, height - 2 * margin),
      );
    }
  }

  /// New empty skin: screens only, no controls, no pictures, no shared definitions.
  Future<void> newSkin() => _run(() async {
    // A previous studio workspace may own _timeline.temp. Never place a new skin in it.
    final folder = await _createScratch('synthyboy-studio-', standalone: true);
    final output = p.join(folder, 'new-skin-${++_timeline.sequence}');
    await bridge.call('blankSkin', {'output': output});
    await _openSource(output);
    _timeline.temp = folder;
  });

  /// Detach: the shared component instance becomes its own plain controls.
  Future<void> detachSelected() async {
    final node = selected;
    if (selectedIds.length != 1 || node == null || node['editable'] != true) return;
    await _apply([
      {'op': 'detachInstance', 'index': node['topIndex']},
    ], selection: {});
  }

  /// Make unique: this instance gets its own copy of the shared definition (a per-instance override).
  Future<void> makeUniqueSelected() async {
    final node = selected;
    if (selectedIds.length != 1 || node == null || node['editable'] != true) return;
    await _apply([
      {'op': 'makeUnique', 'index': node['topIndex']},
    ]);
  }

  /// Make component: the selected controls become one shared component with local handles.
  Future<void> groupSelected() async {
    final picked = [
      for (final n in nodes)
        if (selectedIds.contains(n['id']) && n['editable'] == true) n['topIndex'] as int,
    ];
    if (picked.isEmpty) return;
    picked.sort();
    await _apply(
      [
        {'op': 'groupToComponent', 'index': picked.first, 'indices': picked},
      ],
      selection: {'root/${picked.first}'},
    );
  }

  /// States: show the selected controls only while [group] (a UI-only `Local/<count>/<group>` value) is at [state].
  Future<void> assignState(String group, int count, int? state) async {
    final picked = [
      for (final n in nodes)
        if (selectedIds.contains(n['id']) && n['editable'] == true) n['topIndex'] as int,
    ];
    if (picked.isEmpty) return;
    final gates = state == null
        ? <String>[]
        : ['IndexedEnabling/$state/$count/Local/$count/$group'];
    await _apply([
      for (final i in picked) {'op': 'setGates', 'index': i, 'gates': gates},
    ]);
  }

  Future<void> removeSelected() async {
    final node = selected;
    if (selectedIds.length != 1 || node == null || node['editable'] != true) return;
    await _apply([
      {'op': 'removeInstance', 'index': node['topIndex']},
    ], selection: {});
  }

  bool canReorder(int delta) {
    final node = selected;
    if (busy || selectedIds.length != 1 || node == null || node['editable'] != true) return false;
    final target = (node['topIndex'] as int) + delta;
    return nodes.any((n) => n['id'] == 'root/$target' && n['editable'] == true);
  }

  Future<void> reorderSelected(int delta) async {
    final node = selected;
    if (selectedIds.length != 1 || node == null || node['editable'] != true) return;
    final index = node['topIndex'] as int;
    final target = index + delta;
    if (!canReorder(delta)) return;
    await _apply(
      [
        {'op': 'reorderInstance', 'index': index, 'target': target},
      ],
      selection: {'root/$target'},
    );
  }

  Future<void> _apply(List<Json> edits, {Set<String>? selection, bool selectInserted = false}) =>
      _run(() => _applyNow(edits, selection: selection, selectInserted: selectInserted));

  Future<void> _applyNow(
    List<Json> edits, {
    Set<String>? selection,
    bool selectInserted = false,
  }) async {
    final path = source;
    final current = screen;
    if (path == null || current == null) return;
    var keepSelection = selection ?? Set<String>.of(selectedIds);
    final output = await _timeline.nextSnapshot();
    final result = await bridge.call('applyEdits', {
      'source': path,
      'output': output,
      'revision': inspection!['revision'],
      'tab': current['tab'],
      'screen': current['screen'],
      'edits': edits,
      ...adapterArgs,
    }) as Json;
    final inserted = selectInserted ? result['insertedIndex'] : null;
    if (selectInserted) {
      if (inserted is! int) throw const BridgeException('The pasted layer could not be located.');
      keepSelection = {'root/$inserted'};
    }
    if (result['revision'] == inspection!['revision']) {
      notice = 'No changes.';
      return;
    }
    // Element edits cannot add, rename or reorder screens. Reuse the
    // immutable index, but still verify the new projection against the edit.
    final next = !generic && !binding.reference && inspection?['format'] == 'native'
        ? (
            <String, dynamic>{...inspection!, 'revision': result['revision']},
            current,
            await _projection(output, current),
            <Json>[],
          )
        : await _read(output, current);
    if (next.$3 != null && next.$3!['revision'] != result['revision']) {
      throw const BridgeException('Edited page revision mismatch.');
    }
    if (next.$1['revision'] != result['revision']) {
      throw const BridgeException('Snapshot revision mismatch.');
    }
    await _refreshSkinCatalogue(output);
    _commit(output, next);
    if (inserted is int) _shiftLayerState((index) => index >= inserted ? index + 1 : index);
    selectedIds.addAll(keepSelection.where((id) => nodes.any((n) => n['id'] == id)));
    selectedId = selectedIds.isEmpty ? null : selectedIds.last;
    _timeline.recordEdit(output, result['revision'] as String);
    notice = activeProject == null && _timeline.workspace == null
        ? 'Edited snapshot. Export to keep a permanent copy.'
        : null;
  }

  Future<void> undo() => _timeline.navigate(-1);
  Future<void> redo() => _timeline.navigate(1);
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

  Future<void> exportDocument(String output, {bool native = false}) => _run(() async {
    if (source == null) return;
    await bridge.call('exportDocument', {
      'source': source,
      'output': output,
      'revision': inspection!['revision'],
      'format': native ? 'native' : 'source',
      ...adapterArgs,
    });
    notice = 'Skin exported to $output';
  }, label: 'Exporting skin…', blocking: true);

  Future<void> _releaseScratch() async {
    await _undoFolders.release(saved: !needsSave);
    if (!needsSave) await _scratch.collect(appStore, const []);
  }

  @override
  void dispose() {
    _feed.stop();
    _viewFollower.stop();
    previewTick.dispose();
    _disposed = true;
    if (!kIsWeb) {
      unawaited(_releaseScratch().catchError((Object _) {}));
    }
    super.dispose();
  }
}
