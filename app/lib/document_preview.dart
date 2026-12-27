// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

part of 'document.dart';

/// Preview, live-sync, and mock-parameter controls for [StudioDocument].
extension DocumentPreview on StudioDocument {
  Future<void> setParameterSettings(int id, ParameterSettings settings) =>
      _mock({id: settings.withPresentationOf(parameterSettings(id)).checked()});

  Future<void> randomizeMock() {
    final random = Random();
    final controls = <int, ParameterSettings>{};
    for (final node in nodes) {
      final id = node['previewParameter'];
      if (id is! int || !preview.visible(node) || controls.containsKey(id)) continue;
      if (!const {'Knob', 'Slider', 'ComboBox', 'Button', 'Label'}.contains(node['type'])) continue;
      final options = node['previewOptions'] ?? node['labelSpec']?['choices'];
      final range =
          preview.settings[id] ??
          (node['hostPreview'] as ParameterSettings?) ??
          (options is List &&
                  options.length > 1 &&
                  options.every((s) => s is String && s.trim().isNotEmpty)
              ? ParameterSettings.fromRow(id, {
                  'name': node['hostName'] ?? 'Parameter $id',
                  'metadata': {'min': 0, 'max': options.length - 1, 'choices': options},
                }, null)
              : const {'Knob', 'Slider'}.contains(node['type'])
              ? parameterSettings(id)
              : null);
      if (range == null || range.silent) continue;
      controls[id] = range.randomMock(random);
    }
    if (controls.isEmpty) {
      notice = 'Set a mock range or import a plugin catalogue first.';
      _notify();
      return Future.value();
    }
    return _mock(controls);
  }

  void followPlugin() {
    preview.mockMode = false;
    preview.values.clear();
    _watchPlugin();
    _notify();
  }

  Future<void> _mock(Map<int, ParameterSettings> updates) => _run(() async {
    if (source == null || livePreview || updates.keys.any((id) => id < 0 || id >= 4096)) return;
    final before = preview.settings;
    final oldValues = {...preview.values};
    final previousMode = preview.mockMode;
    final index = _timeline.cursor;
    preview.mockMode = true;
    _watchPlugin();
    _useSettings({...before, ...updates});
    try {
      if (_timeline.cursor == index) {
        if (_timeline.workspace != null) {
          // Recovery projects require a unique snapshot folder per entry.
          final copy = p.join(_timeline.workspace!, 'snapshot-${++_timeline.sequence}');
          await appStore.copyTree(source!, copy);
          source = copy;
        }
        _timeline.recordEdit(source!, inspection!['revision'] as String);
      }
      _timeline.settingsByIndex[_timeline.cursor] = preview.settings;
    } catch (error) {
      StudioLog.warn('preview', 'Mock parameter update failed: $error');
      _useSettings(before);
      preview.values.addAll(oldValues);
      preview.mockMode = previousMode;
      _watchPlugin();
      rethrow;
    }
  });

  void _drainPendingMpcView() {
    final pending = _pendingMpcView;
    if (pending == null || busy || _disposed) return;
    _pendingMpcView = null;
    unawaited(_followMpcView(pending));
  }

  Future<void> _followMpcView(String view) async {
    if (_disposed || !livePreview || !liveControlEnabled || generic || preview.mockMode) return;
    final target = _matchScreenForView(view);
    if (target == null) return;
    final tTab = (target['tab'] as num?)?.toInt();
    final tSub = (target['screen'] as num?)?.toInt();
    if (tTab != null && tSub != null) {
      _tabSync.observeMpcScreen(tTab, tSub, screens);
    }
    final holdUntil = _localTabSwitchHoldUntil;
    if (holdUntil != null && DateTime.now().isBefore(holdUntil)) {
      if (target['tab'] == screen?['tab'] && target['screen'] == screen?['screen']) {
        _localTabSwitchHoldUntil = null;
      } else {
        return;
      }
    }
    if (target['tab'] == screen?['tab'] && target['screen'] == screen?['screen']) return;
    if (busy) {
      _pendingMpcView = view;
      return;
    }
    await selectScreen(target);
  }

  void _syncViewFollower() {
    if (_disposed ||
        !livePreview ||
        !liveControlEnabled ||
        generic ||
        preview.mockMode ||
        screens.length <= 1) {
      _pendingMpcView = null;
      if (mpcOverlayState != null) {
        mpcOverlayState = null;
        _notify();
      }
      _viewFollower.stop();
      return;
    }
    final projectName = activeProject?['name']?.toString().toLowerCase() ?? '';
    final statusFile = projectName.contains('eq')
        ? '/tmp/synthyboyeq-overlay-status.txt'
        : '/tmp/synthyboy-overlay-status.txt';
    _viewFollower.start(
      statusFile: statusFile,
      onView: (state, view) {
        StudioLog.info('live', 'MPC view: $view ($state)');
        if (mpcOverlayState != state) {
          mpcOverlayState = state;
          _notify();
        }
        if (state == 'visible') unawaited(_followMpcView(view));
      },
    );
  }

  void _watchPlugin() {
    _feed.stop();
    preview.live = const {};
    // When Play-mode live control is turned off, stay 100% local (zero MPC polling/echo).
    if (livePreview && !liveControlEnabled) {
      StudioLog.info('feed', 'PluginFeed stopped (Play mode pure-local)');
      return;
    }
    final record = activeProject;
    final page = projection;
    if (record == null || page == null || preview.mockMode || _disposed) return;
    if (generic) return;
    _feed.start(
      record['path'] as String,
      page,
      binding,
      (plugin) async {
        if (_disposed || busy || !identical(record, activeProject) || binding.rows.isNotEmpty) {
          return;
        }
        await _run(() async {
          await plugin.save(appStore, record);
          record['parameterCatalogue'] = plugin.record;
          binding = plugin;
          parameters = plugin.rows;
          _setProjection(page);
        });
      },
      (rows) {
        if (_disposed || !identical(page, projection)) return;
        final wasEmpty = preview.live.isEmpty;
        // Always drop echo updates for parameters currently owned by local touch or settle hold.
        final filtered = preview.hasLocalHold
            ? <int, Json>{
                for (final entry in rows.entries)
                  if (!preview.isLocallyControlled(entry.key)) entry.key: entry.value,
              }
            : rows;
        preview.live = filtered;
        if (livePreview && wasEmpty == filtered.isEmpty) {
          previewTick.value++;
        } else {
          _notify();
        }
      },
      paused: () => preview.hasLocalHold,
    );
  }

  void _setProjection(Json? data) {
    final watch = Stopwatch()..start();
    selectedQLinkSlot = null;
    projection = data;
    if (data != null && !generic) {
      var readings = const <int>{};
      var syntheticDefaults = const <int>{};
      try {
        final applied = applyCataloguePreview(data, binding);
        readings = applied.readings;
        syntheticDefaults = applied.syntheticDefaults;
      } catch (error) {
        StudioLog.error(
          'projection',
          'applyCataloguePreview failed on ${data['name'] ?? 'page'}',
          error: error,
        );
      }
      inferDummyGateDefaults(
        data,
        readingParameters: readings,
        syntheticDefaultParameters: syntheticDefaults,
      );
      if (data['graph'] == null) {
        inferSkinGraph(data);
      }
    } else if (data != null && generic) {
      inferDummyGateDefaults(data);
    }
    preview.defaults = {
      for (final e in (data?['defaults'] as Map? ?? const {}).entries)
        if (int.tryParse(e.key.toString()) case final int id)
          if (e.value is num) id: (e.value as num).toDouble(),
    };
    preview.editGateFallback = !livePreview;
    preview.configureEditPageGates((data?['nodes'] as List? ?? const []).whereType<Json>());
    if (data != null) {
      final overlays = (data['overlays'] as Map?)?.length ?? 0;
      StudioLog.info(
        'projection',
        '_setProjection(${data['name'] ?? 'page'}): ${(data['nodes'] as List?)?.length ?? 0} nodes, '
            '$overlays overlays, ${preview.defaults.length} defaults, ${binding.rows.length} catalogue rows',
        durationMs: watch.elapsedMilliseconds,
      );
    }
    _watchPlugin();
  }

  void setLivePreview(bool enabled) {
    livePreview = enabled;
    preview.editGateFallback = !enabled;
    StudioLog.info(
      'play',
      'Play mode ${enabled ? 'entered' : 'exited'} '
          '(liveControl=$liveControlEnabled, page=${projection?['name'] ?? 'none'})',
    );
    if (enabled) {
      unawaited(loadLiveControlConfigOnce());
    } else {
      _tabSync.reset();
      _localTabSwitchHoldUntil = null;
    }
    _watchPlugin();
    _syncViewFollower();
    _notify();
  }

  LiveControlConfig get liveControlConfig => LiveControlConfig(
    transport: liveTransport,
    syncTabsToMpc: syncTabsToMpc,
    midiCcMap: midiCcMap,
    customMidiPort: customMidiPort,
  );

  Future<void> loadLiveControlConfigOnce({bool force = false}) async {
    if (_liveConfigLoaded && !force) return;
    _liveConfigLoaded = true;
    final loaded = await loadLiveControlConfig();
    if (_disposed) return;
    liveTransport = loaded.transport;
    syncTabsToMpc = loaded.syncTabsToMpc;
    midiCcMap = loaded.midiCcMap;
    customMidiPort = loaded.customMidiPort;
    lan.setActiveMpcCustomMidiPort(customMidiPort);
    _notify();
  }

  Future<void> _saveLiveConfig() async {
    try {
      await saveLiveControlConfig(liveControlConfig);
    } catch (error) {
      StudioLog.warn('live', 'Could not save live control config: $error');
    }
  }

  Future<void> setLiveTransport(LiveControlTransport transport) async {
    if (liveTransport == transport) return;
    liveTransport = transport;
    StudioLog.info('live', 'Live transport -> ${transport.name}');
    _notify();
    await _saveLiveConfig();
  }

  Future<void> setSyncTabsToMpc(bool enabled) async {
    if (syncTabsToMpc == enabled) return;
    syncTabsToMpc = enabled;
    StudioLog.info('live', 'Sync phone -> MPC tabs: $enabled');
    _notify();
    await _saveLiveConfig();
  }

  Future<void> setMidiCcMap(MidiCcMap map) async {
    midiCcMap = map;
    StudioLog.info('live', 'Updated MIDI CC map (${map.length} bindings)');
    _notify();
    await _saveLiveConfig();
  }

  Future<void> setCustomMidiPort(String? port) async {
    final trimmed = port?.trim();
    final next = trimmed == null || trimmed.isEmpty ? null : trimmed;
    if (customMidiPort == next) return;
    customMidiPort = next;
    lan.setActiveMpcCustomMidiPort(next);
    StudioLog.info('live', 'Custom MIDI port -> ${next ?? 'auto'}');
    _notify();
    await _saveLiveConfig();
  }

  void setLiveControlEnabled(bool enabled) {
    if (liveControlEnabled == enabled) return;
    liveControlEnabled = enabled;
    StudioLog.info(
      'live',
      'Play live MPC control ${enabled ? 'enabled' : 'disabled (pure local)'}',
    );
    _watchPlugin();
    _syncViewFollower();
    _notify();
  }

  void setPalettePreview(bool enabled) {
    previewPalette = enabled;
    _notify();
  }

  void selectPreviewParameter(int? parameter, {bool toggle = false, Json? button}) {
    previewParameter = parameter;
    if (toggle && parameter != null) {
      final count = (button?['numButtonsInGroup'] as num?)?.toInt() ?? 1;
      final id = (button?['buttonId'] as num?)?.toInt() ?? 0;
      preview.set(
        parameter,
        count > 1 ? id / (count - 1) : (preview.value(parameter) >= 0.5 ? 0.0 : 1.0),
      );
    }
    _notify();
  }

  void beginPreviewInteraction(int parameter) {
    preview.beginInteraction(parameter);
    _interactionStats[parameter] = (started: DateTime.now(), updates: 0);
  }

  void endPreviewInteraction(int parameter) {
    preview.endInteraction(parameter);
    final stat = _interactionStats.remove(parameter);
    if (stat != null && stat.updates > 0) {
      final ms = DateTime.now().difference(stat.started).inMilliseconds;
      StudioLog.info(
        'play',
        'Drag P$parameter finished: ${stat.updates} updates, '
            'val=${preview.value(parameter).toStringAsFixed(3)}',
        durationMs: ms,
      );
    }
  }

  void setPreviewValue(int parameter, double value) {
    final ranges = projection?['graphRanges'] as Map?;
    final host = ranges?[parameter] as ParameterSettings?;
    if (!value.isFinite) return;
    final snapped = preview.settings.containsKey(parameter) || host == null
        ? value.clamp(0.0, 1.0).toDouble()
        : host.snapNormalized(value);
    final previous = preview.values[parameter];
    if (previous != null && (previous - snapped).abs() < 0.0015) return;
    preview.set(parameter, snapped);
    final stat = _interactionStats[parameter];
    if (stat != null) {
      _interactionStats[parameter] = (started: stat.started, updates: stat.updates + 1);
    }
    if (livePreview) {
      previewTick.value++;
    } else {
      _notify();
    }
  }

  /// One node per child of a shared local definition; editing it changes every instance.
  List<Json> get sharedChildren {
    final seen = <String>{};
    return [
      for (final n in nodes)
        if (n['definitionEditable'] == true &&
            seen.add('${n['definitionOwner']}:${n['definitionIndex']}'))
          n,
    ];
  }

  Map<String, List<Json>> get previewOverlays => {
    for (final e in ((projection?['overlays'] as Map?) ?? {}).entries)
      e.key as String: (e.value as List).cast<Json>(),
  };

  void setPreviewOverlay(String? name) {
    preview.overlay = name;
    _notify();
  }

  void setPreviewFocus(bool show) {
    preview.showFocus = show;
    _notify();
  }

  void setPreviewLocal(String handle, int? step) {
    preview.setLocal(handle, step);
    _notify();
  }

  /// UI-local gate handles used by the open page, with their step count.
  Map<String, int> get previewLocalGates => {
    for (final n in nodes)
      for (final g in (n['previewGates'] as List? ?? []).cast<Json>())
        if (g['local'] is String) g['local'] as String: g['steps'] as int,
  };

  void resetPreview() {
    preview.clear();
    for (final entry in preview.settings.entries) {
      preview.set(entry.key, entry.value.normalizedDefault);
    }
    previewParameter = null;
    _notify();
  }
}
