// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async' show unawaited;
import 'dart:math' show Random, max, min;

import 'mpc/lan_stub.dart' if (dart.library.io) 'mpc/lan_dialog.dart' as lan;
import 'mpc/mpc_tab_sync_stub.dart' if (dart.library.io) 'mpc/mpc_tab_sync.dart';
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
import 'core/midi_cc_map.dart';
import 'core/parameter_catalogue.dart';
import 'core/plugin_export_layout.dart' show PluginFiles;
import 'core/skin_store.dart' show storeJoin, storeWithin;
import 'core/studio_log.dart';
import 'midi_cc_store.dart';
import 'ai_settings.dart';
import 'choice_lists.dart';
import 'geometry.dart';
import 'label_layout.dart';
import 'preview_state.dart';
import 'parameter_settings.dart';
import 'platform/skin_store_default.dart';
import 'platform/platform_info.dart';
import 'platform/store_image.dart' as store_image;
import 'platform/temp_space.dart';
import 'project_thumbnail.dart' show invalidateProjectThumbnail;
import 'runtime/lru_cache.dart';
import 'runtime/resource_orchestrator.dart';
import 'core/skin_store_scratch_stub.dart' if (dart.library.io) 'core/skin_store_scratch_io.dart';

export 'core/skin_edits.dart' show nativeColourKeys, nativeImageKeys;

part 'document_placement.dart';
part 'document_history.dart';
part 'document_preview.dart';
part 'document_projects.dart';
part 'document_edits.dart';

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
  final ChoiceListStore choiceLists = ChoiceListStore();
  bool showListPanel = false;

  void setShowListPanel(bool show) {
    if (showListPanel == show) return;
    showListPanel = show;
    _notify();
  }

  void toggleShowListPanel() => setShowListPanel(!showListPanel);

  /// Returns true when [node] belongs to a popup/dropdown menu overlay layer
  /// that should stay hidden on the canvas unless explicitly toggled.
  bool isMenuOverlayNode(Json node) {
    if (node['type'] == 'MenuOverlay') return true;
    final top = node['topIndex'];
    if (top is int) {
      for (final other in nodes) {
        if (other['topIndex'] == top && other['type'] == 'MenuOverlay') {
          return true;
        }
      }
    }
    return false;
  }

  void _notify() => notifyListeners();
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
    } catch (error) {
      StudioLog.warn('document', 'loadPhotoNames failed: $error');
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
  LiveControlTransport liveTransport = LiveControlTransport.auto;
  bool syncTabsToMpc = true;
  MidiCcMap midiCcMap = const MidiCcMap({});
  String? customMidiPort;
  String? mpcOverlayState;
  DateTime? _localTabSwitchHoldUntil;
  bool _liveConfigLoaded = false;
  final Map<int, ({DateTime started, int updates})> _interactionStats = {};

  /// Editor-only: layers hidden on the canvas (not written to the skin).
  final _hidden = <(Object?, Object?), Set<String>>{};
  final _locked = <(Object?, Object?), Set<String>>{};
  (Object?, Object?) get _page => (screen?['tab'], screen?['screen']);
  Set<String> get hiddenLayers => _hidden.putIfAbsent(_page, () => <String>{});

  /// Editor-only: locked layers are skipped by canvas clicks, so they cannot be dragged by accident.
  Set<String> get lockedLayers => _locked.putIfAbsent(_page, () => <String>{});
  _LayerState _layerState() => (
    hidden: {for (final e in _hidden.entries) e.key: Set.of(e.value)},
    locked: {for (final e in _locked.entries) e.key: Set.of(e.value)},
  );

  void _useLayerState(_LayerState state) {
    _hidden
      ..clear()
      ..addAll({for (final e in state.hidden.entries) e.key: Set.of(e.value)});
    _locked
      ..clear()
      ..addAll({for (final e in state.locked.entries) e.key: Set.of(e.value)});
  }

  void _forgetLayers() {
    _hidden.clear();
    _locked.clear();
    _timeline.forgetLayerMoves();
  }

  void setLayersHidden(Iterable<String> ids, bool hidden) {
    final set = hiddenLayers;
    var changed = false;
    for (final id in ids) {
      if (hidden ? set.add(id) : set.remove(id)) changed = true;
    }
    if (changed) notifyListeners();
  }

  void setLayersLocked(Iterable<String> ids, bool locked) {
    final set = lockedLayers;
    var changed = false;
    for (final id in ids) {
      if (locked ? set.add(id) : set.remove(id)) changed = true;
    }
    if (changed) notifyListeners();
  }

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
  int get historyCursor => _timeline.cursor;
  List<({int index, String label, String revision, bool current})> get historyEntries => [
    for (var i = 0; i < _timeline.entries.length; i++)
      (
        index: i,
        label: _timeline.labelAt(i),
        revision: _timeline.entries[i].$2,
        current: i == _timeline.cursor,
      ),
  ];
  Future<void> jumpToHistory(int index) => _timeline.jumpTo(index);

  @visibleForTesting
  Future<void> limitHistory(int steps) => _timeline.prune(limit: steps);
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

  Future<void> forgetUnsaved() async {
    try {
      await _undoFolders.forgetUnsaved();
    } catch (e) {
      StudioLog.warn('error', 'Could not forget the discarded edits: $e');
    }
  }

  Future<void> _noteUnsaved() async {
    final project = activeProject, current = source;
    if (project == null || current == null || !needsSave) return;
    try {
      await _undoFolders.noteUnsaved(current, (project['name'] as String?) ?? 'Skin');
    } catch (e) {
      StudioLog.warn('error', 'Could not record the unsaved edits: $e');
    }
  }

  Future<void> _run(Future<void> Function() action, {String? label, bool blocking = false}) async {
    if (busy || _disposed) return;
    busy = true;
    error = null;
    notice = null;
    notifyListeners();
    final taskId = label != null
        ? studioOrchestrator.observer?.onTaskStarted(label: label, blocking: blocking)
        : null;
    try {
      if (activeProject != null) _undoFolders.markSaved(false);
      await action();
      if (_timeline.entries.isNotEmpty) await _timeline.prune();
      if (_timeline.workspace != null) await _timeline.checkpoint();
      final savedBefore = _timeline.savedSource;
      await _timeline.autosave();
      if (_timeline.savedSource != savedBefore && activeProject?['path'] is String) {
        invalidateProjectThumbnail(activeProject!['path'] as String);
      }
      if (activeProject != null && !needsSave) _undoFolders.markSaved(true);
    } catch (e) {
      error = e.toString();
      StudioLog.error(
        'error',
        'Document action failed${label == null ? '' : ' ($label)'}',
        error: e,
      );
    } finally {
      await _noteUnsaved();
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
    _timeline.labels.clear();
    _forgetLayers();
  }

  final _feed = PluginFeed();
  final _viewFollower = MpcViewFollower();
  final _tabSync = MpcTabSync();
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
    } catch (error) {
      StudioLog.warn('document', 'open document failed: $error');
      if (target is PlainAwareBridge && previous != null) target.plainParameters = previous;
      rethrow;
    }
  }

  ProjectChat chat = ProjectChat();
  String _workspaceChat(String directory) =>
      storeJoin(storeRoot(), 'chats/${sha256.convert(utf8.encode(directory))}.json');

  /// The Skin Projects record being edited (`project.json` plus `path` of its skin); edits are copied back after each change.
  Json? activeProject;
  bool get needsSave => _timeline.needsSave;

  Future<void>? _pendingLayerCopy;
  ({String entry, Rect bounds, int tab, int screen, int index, String name})? _layerClipboard;

  Future<void> undo() => _timeline.navigate(-1);
  Future<void> redo() => _timeline.navigate(1);

  /// Screen background (transparent by default): a colour as eight-digit ARGB hex, or a PNG picture.
  Future<void> setScreenBackground({
    String? colour,
    String? imagePath,
    Uint8List? imageBytes,
    bool clearImage = false,
  }) => _setScreenBackground(
    colour: colour,
    imagePath: imagePath,
    imageBytes: imageBytes,
    clearImage: clearImage,
  );

  Future<void> placeElements(List<Json> parts, {Uint8List? background}) =>
      _placeElements(parts, background: background);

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
