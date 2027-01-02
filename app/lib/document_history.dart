// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
part of 'document.dart';

typedef _LayerState = ({
  Map<(Object?, Object?), Set<String>> hidden,
  Map<(Object?, Object?), Set<String>> locked,
});

/// Undo snapshots, metadata and the revision last written to each save target.
class _DocumentHistory {
  _DocumentHistory(this.document);
  final StudioDocument document;

  // A metadata-only edit shares the current skin snapshot. Undo applies the
  // same parameter map as the corresponding geometry, without changing a host.
  final settingsByIndex = <int, Map<int, ParameterSettings>>{};
  Map<int, ParameterSettings> savedSettings = const {};

  final List<(String, String)> entries = [];
  final List<String> labels = [];
  int cursor = -1;
  String? temp;
  String? workspace;
  int sequence = 0;
  String? savedSource;
  String? savedRevision;
  bool get needsSave => document.activeProject != null
      ? document.source != savedSource || !identical(document.preview.settings, savedSettings)
      : workspace == null
      ? hasEdits
      : document.source != checkpointSource;
  String? checkpointSource;

  /// The lock and hide state on both sides of each edit that moved layers, and the history
  /// indices that such an edit produced. Undo across one of them restores the state.
  final _layers = <int, _LayerState>{};
  final _layerMoves = <int>{};

  void recordLayerMove(_LayerState before, _LayerState after) {
    _layers[cursor - 1] = before;
    _layers[cursor] = after;
    _layerMoves.add(cursor);
  }

  void forgetLayerMoves() {
    _layers.clear();
    _layerMoves.clear();
  }

  /// Call before the cursor goes to [index].
  void followLayers(int index) {
    final low = min(index, cursor), high = max(index, cursor);
    if (!_layerMoves.any((move) => move > low && move <= high)) return;
    _layers[cursor] = document._layerState();
    // The nearest stored state with no layer move in between.
    var from = index;
    while (!_layers.containsKey(from) && from > 0 && !_layerMoves.contains(from)) {
      from--;
    }
    var to = index;
    while (!_layers.containsKey(from) && to < entries.length - 1 && !_layerMoves.contains(to + 1)) {
      to++;
      if (_layers.containsKey(to)) from = to;
    }
    final state = _layers[from];
    if (state != null) document._useLayerState(state);
  }

  bool get canUndo => cursor > 0;
  bool get canRedo => cursor >= 0 && cursor < entries.length - 1;
  bool get hasEdits => cursor > 0;

  Future<String> nextSnapshot() async {
    temp ??= await document._createScratch('synthyboy-studio-');
    return p.join(temp!, 'snapshot-${++sequence}');
  }

  String labelAt(int index) => index >= 0 && index < labels.length
      ? labels[index]
      : (index == 0 ? 'Initial' : 'Snapshot ${index + 1}');

  void _syncLabels() {
    if (labels.length > entries.length) {
      labels.removeRange(entries.length, labels.length);
    }
    while (labels.length < entries.length) {
      labels.add(labels.isEmpty ? 'Initial' : 'Snapshot ${labels.length + 1}');
    }
  }

  void recordEdit(String path, String revision, {String label = 'Edit'}) {
    _syncLabels();
    final keep = (cursor + 1).clamp(0, entries.length);
    entries.removeRange(keep, entries.length);
    labels.removeRange(keep, labels.length);
    settingsByIndex.removeWhere((index, _) => index > cursor);
    _layers.removeWhere((index, _) => index > cursor);
    _layerMoves.removeWhere((index) => index > cursor);
    entries.add((path, revision));
    labels.add(label);
    cursor++;
  }

  /// Folds the edits recorded after [from] into one undo step.
  Future<void> squash(int from, String label) async {
    final last = cursor;
    if (from < 0 || last - from < 2) return;
    _syncLabels();
    final step = from + 1;
    final dropped = [for (var i = step; i < last; i++) entries[i].$1];

    var settingsAt = last;
    while (settingsAt > from && !settingsByIndex.containsKey(settingsAt)) {
      settingsAt--;
    }
    final settings = settingsAt > from ? settingsByIndex[settingsAt] : null;
    settingsByIndex.removeWhere((index, _) => index > from);
    if (settings != null) settingsByIndex[step] = settings;

    final moves = _layerMoves.where((move) => move > from).toList()..sort();
    final before = moves.isEmpty ? null : _layers[moves.first - 1];
    final after = moves.isEmpty ? null : _layers[moves.last];
    _layers.removeWhere((index, _) => index > from);
    _layerMoves.removeWhere((index) => index > from);

    entries.removeRange(step, last);
    labels.removeRange(step, last);
    labels[step] = label;
    cursor = step;
    if (before != null && after != null) recordLayerMove(before, after);

    if (workspace != null) await checkpoint();
    await _deleteSnapshots(dropped);
  }

  /// Every step is a full copy of the skin (in memory or browser storage on the web), so the
  /// number of steps follows the skin's size: about this much for all of them together.
  static const _historyBytes = (kIsWeb ? 256 : 2048) * 1024 * 1024;
  static const _minSteps = 20, _maxSteps = 200;
  (String?, int)? _stepLimit;

  Future<int> _limit() async {
    final first = entries.first.$1;
    final key = temp ?? first;
    if (_stepLimit case (final of, final limit) when of == key) return limit;
    var size = 0;
    for (final file in await appStore.list(entries.last.$1)) {
      size += (await appStore.read(file))?.length ?? 0;
    }
    final limit = size == 0 ? _maxSteps : (_historyBytes ~/ size).clamp(_minSteps, _maxSteps);
    _stepLimit = (key, limit);
    return limit;
  }

  /// True while several edits are being collected into one step. Pruning would move the
  /// index that the squash starts from.
  bool grouping = false;

  /// Forgets the oldest steps beyond the limit.
  Future<void> prune({int? limit}) async {
    if (grouping || entries.length <= (limit ?? _minSteps)) return;
    final count = min(entries.length - (limit ?? await _limit()), cursor);
    if (count <= 0) return;
    _syncLabels();
    var settingsAt = count;
    while (settingsAt >= 0 && !settingsByIndex.containsKey(settingsAt)) {
      settingsAt--;
    }
    final settings = settingsAt < 0 ? null : settingsByIndex[settingsAt];
    final kept = {
      for (final e in settingsByIndex.entries)
        if (e.key > count) e.key - count: e.value,
    };
    settingsByIndex
      ..clear()
      ..addAll(kept);
    if (settings != null) settingsByIndex[0] = settings;
    final layers = {
      for (final e in _layers.entries)
        if (e.key >= count) e.key - count: e.value,
    };
    _layers
      ..clear()
      ..addAll(layers);
    final moves = [
      for (final move in _layerMoves)
        if (move > count) move - count,
    ];
    _layerMoves
      ..clear()
      ..addAll(moves);

    final dropped = [for (var i = 0; i < count; i++) entries[i].$1];
    entries.removeRange(0, count);
    labels.removeRange(0, count);
    cursor -= count;

    if (workspace != null) await checkpoint();
    await _deleteSnapshots(dropped);
  }

  /// Deletes only this history's own copies, never a folder the user opened.
  Future<void> _deleteSnapshots(List<String> dropped) async {
    final kept = {for (final entry in entries) entry.$1, savedSource, document.source};
    for (final path in dropped) {
      if (kept.contains(path)) continue;
      if (!RegExp(r'^(snapshot-\d+|initial)$').hasMatch(p.basename(path))) continue;
      await appStore.delete(path);
    }
  }

  Future<void> _saveSettings(Json record) async {
    if (identical(document.preview.settings, savedSettings)) return;
    final path = p.posix.join(
      p.posix.dirname((record['path'] as String).replaceAll('\\', '/')),
      'project.json',
    );
    final bytes = await appStore.read(path);
    if (bytes == null) throw const BridgeException('Missing project manifest.');
    final current = jsonDecode(utf8.decode(bytes)) as Json;
    if (current['id'] != record['id'] ||
        jsonEncode(current['parameterSettings']) != jsonEncode(record['parameterSettings'])) {
      throw const BridgeException('Project parameters changed externally. Reopen the project.');
    }
    current['parameterSettings'] = ParameterSettings.encode(document.preview.settings);
    await appStore.write(path, utf8.encode('${jsonEncode(current)}\n'));
    record['parameterSettings'] = current['parameterSettings'];
    savedSettings = document.preview.settings;
  }

  Future<void> autosave() async {
    final record = document.activeProject;
    final current = document.source;
    if (record == null || current == null) return;
    await _saveSettings(record);
    if (current == savedSource) return;
    // Preserve revision zero just before the first overwrite. Read-only opens
    // must not accumulate full copies of the project in browser storage.
    if (entries.isNotEmpty && entries.first.$1 == record['path']) {
      final original = entries.first;
      final temporary = await document._createScratch('studio-initial-');
      final initial = p.posix.join(temporary, 'initial');
      try {
        await appStore.copyTree(original.$1, initial);
        final copy = await document.bridge.call(document.generic ? 'openGeneric' : 'inspect', {
          'source': initial,
        }) as Json;
        if (copy['revision'] != original.$2) {
          throw const BridgeException('Project changed externally before autosave.');
        }
        for (var i = 0; i < entries.length; i++) {
          if (entries[i] == original) entries[i] = (initial, original.$2);
        }
      } catch (_) {
        await appStore.delete(temporary);
        rethrow;
      }
    }
    final result = await document.bridge.call('projectSave', {
      'source': current,
      'skin': record['path'],
      'expectedRevision': savedRevision!,
    }) as Json;
    savedRevision = (result['revision'] ?? document.inspection!['revision']) as String;
    savedSource = current;
  }

  Future<void> _writeManifest(String folder, List<(String, String)> history, int nextSequence) {
    _syncLabels();
    final screen = document.screen;
    final manifest = {
      'version': 1,
      'generic': document.generic,
      'parameterCatalogue': document.binding.record,
      'cursor': cursor,
      'parameterHistory': {
        for (final e in settingsByIndex.entries)
          e.key.toString(): ParameterSettings.encode(e.value),
      },
      'sequence': nextSequence,
      'screen': screen == null ? null : {'tab': screen['tab'], 'screen': screen['screen']},
      'history': [
        for (var i = 0; i < history.length; i++)
          {
            'folder': p.posix.basename(history[i].$1),
            'revision': history[i].$2,
            'label': labelAt(i),
          },
      ],
    };
    return appStore.write(
      p.posix.join(folder, 'studio-project.json'),
      utf8.encode(jsonEncode(manifest)),
    );
  }

  Future<void> checkpoint() async {
    final project = workspace;
    if (project == null) return;
    await _writeManifest(project, entries, sequence);
    checkpointSource = document.source;
  }

  Future<void> saveProject(String output) => document._run(() async {
    if (document.source == null) return;
    final store = appStore;
    if (await store.exists(output)) throw const BridgeException('Choose a new project directory.');
    _syncLabels();
    final savedLabels = [for (var i = 0; i < entries.length; i++) labelAt(i)];
    final staged = await createTempFolder('studio-save-');
    final history = <(String, String)>[];
    try {
      for (var i = 0; i < entries.length; i++) {
        final folder = 'snapshot-${i + 1}';
        final entry = entries[i];
        final result = await document.bridge.call('exportDocument', {
          'source': entry.$1,
          'output': p.posix.join(staged, folder),
          'revision': entry.$2,
          'format': 'source',
          ...document.adapterArgs,
        }) as Json;
        if (result['revision'] != entry.$2) {
          throw const BridgeException('Project snapshot changed.');
        }
        history.add((p.posix.join(output, folder), entry.$2));
      }
      await _writeManifest(staged, history, history.length);
      final check = await document._read(
        p.posix.join(staged, 'snapshot-${cursor + 1}'),
        document.screen,
      );
      if (check.$1['revision'] != history[cursor].$2) {
        throw const BridgeException('Project snapshot changed.');
      }
      await store.copyTree(staged, output);
      // Resolve the final asset paths before switching either save destination.
      final restored = await document._read(history[cursor].$1, document.screen);
      if (restored.$1['revision'] != history[cursor].$2) {
        throw const BridgeException('Saved project changed before opening.');
      }
      await document._detachProject(keepSettings: true, nextPath: output);
      document.chat.file = document._workspaceChat(output);

      workspace = output;
      temp = output;
      sequence = history.length;
      entries
        ..clear()
        ..addAll(history);
      labels
        ..clear()
        ..addAll(savedLabels);
      document._commit(history[cursor].$1, restored);
      document.notice = 'Project saved; edits now autosave.';
      if (document.chat.messages.isNotEmpty || document.chat.reference != null) {
        try {
          await document.chat.save();
        } catch (_) {
          document.notice = 'Project saved. Chat could not be saved.';
        }
      }
    } finally {
      await store.delete(staged);
    }
  });

  Future<void> openProject(String directory) => document._run(() async {
    final store = appStore;
    final manifest = await store.read(p.posix.join(directory, 'studio-project.json'));
    if (manifest == null || manifest.length > 8 * 1024 * 1024) {
      throw const BridgeException('Invalid project manifest.');
    }
    final data = jsonDecode(utf8.decode(manifest)) as Json;
    if (data['version'] != 1 ||
        data['generic'] is! bool ||
        data['cursor'] is! int ||
        data['sequence'] is! int ||
        data['history'] is! List) {
      throw const BridgeException('Invalid project fields.');
    }
    final history = <(String, String)>[];
    final historyLabels = <String>[];
    final folders = <String>{};
    final sequence = data['sequence'] as int;
    final rawHistory = data['history'] as List;
    for (var i = 0; i < rawHistory.length; i++) {
      final entry = rawHistory[i];
      final folder = entry['folder'];
      final revision = entry['revision'];
      final rawLabel = entry['label'];
      if (folder is! String ||
          !RegExp(r'^snapshot-[1-9][0-9]*$').hasMatch(folder) ||
          !folders.add(folder) ||
          int.parse(folder.split('-').last) > sequence ||
          revision is! String ||
          !await store.exists(p.posix.join(directory, folder))) {
        throw const BridgeException('Invalid project snapshot.');
      }
      history.add((p.posix.join(directory, folder), revision));
      historyLabels.add(
        rawLabel is String && rawLabel.isNotEmpty
            ? rawLabel
            : (i == 0 ? 'Initial' : 'Snapshot ${i + 1}'),
      );
    }
    final cursor = data['cursor'] as int;
    if (cursor < 0 || cursor >= history.length) {
      throw const BridgeException('Invalid project cursor.');
    }
    final parameterHistory = {
      for (final e in (data['parameterHistory'] as Json? ?? const <String, dynamic>{}).entries)
        int.parse(e.key): ParameterSettings.decode(e.value),
    };
    final mode = data['generic'] as bool;
    final plugin = mode
        ? ParameterCatalogue.none
        : ParameterCatalogue.parse(data['parameterCatalogue']);
    final restoredChat = ProjectChat();
    await restoredChat.open(document._workspaceChat(directory));
    var lastSequence = sequence;
    for (final file in await store.list(directory)) {
      final first = p.posix.relative(file, from: directory).split('/').first;
      final match = RegExp(r'-(\d+)$').firstMatch(first);
      final n = match == null ? null : int.tryParse(match.group(1)!);
      if (n != null && n > lastSequence) lastSequence = n;
    }
    final next = await document._withBinding(plugin, mode, () async {
      final result = await document._read(
        history[cursor].$1,
        data['screen'] as Json?,
        genericMode: mode,
      );
      if (result.$1['revision'] != history[cursor].$2) {
        throw const BridgeException('Changed project snapshot.');
      }
      return result;
    });
    await document._detachProject(nextPath: directory);
    document.generic = mode;
    document.gpuEndpoint = '';
    document.preview.clear();
    document.previewParameter = null;
    document.chat = restoredChat;
    workspace = directory;
    temp = directory;
    this.sequence = lastSequence;
    this.cursor = cursor;
    document._forgetLayers();
    entries
      ..clear()
      ..addAll(history);
    labels
      ..clear()
      ..addAll(historyLabels);
    settingsByIndex.addAll(parameterHistory);
    restoreSettings(cursor);
    document._commit(history[cursor].$1, next);
    document.notice = 'Project recovered.';
  });

  void restoreSettings(int index) {
    while (index >= 0 && !settingsByIndex.containsKey(index)) {
      index--;
    }
    document._useSettings(settingsByIndex[index] ?? const {});
  }

  Future<void> jumpTo(int index) => document._run(() async {
    if (index == cursor || index < 0 || index >= entries.length) return;
    final (path, revision) = entries[index];
    final next = await document._read(path, document.screen);
    if (next.$1['revision'] != revision) {
      throw const BridgeException('History snapshot changed externally.');
    }
    followLayers(index);
    document._commit(path, next);
    cursor = index;
    restoreSettings(index);
  });

  Future<void> navigate(int delta) => jumpTo(cursor + delta);
}
