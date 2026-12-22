// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';
import 'dart:convert';

import 'package:flutter/widgets.dart';

import '../core/bridge_types.dart';
import '../core/studio_log.dart';
import '../platform/skin_store_default.dart';
import '../core/skin_store.dart' show storeJoin;
import 'xl_plan.dart' show digest;
import '../core/parameter_catalogue.dart';
import 'lan_device.dart';
import 'lan_sessions.dart';
import 'project_link.dart';

/// One outstanding read per canvas. A changed project, page or SSH session
/// invalidates replies before they can reach the renderer.
class PluginFeed {
  int _epoch = 0;
  VoidCallback? _restart;
  AppLifecycleListener? _life;
  void stop() {
    _epoch++;
    if (_restart != null) lanConnections.removeListener(_restart!);
    _restart = null;
    _life?.dispose();
    _life = null;
  }

  void start(
    String skin,
    Json page,
    ParameterCatalogue catalogue,
    Future<void> Function(ParameterCatalogue) attach,
    void Function(Map<int, Json>) publish, {
    bool Function()? paused,
  }) {
    // Idempotent: clean up previous listeners before installing new ones.
    stop();
    final channel = catalogue.channel, key = catalogue.pageKey(page);
    final discover = catalogue.rows.isEmpty && !catalogue.reference;
    if (!discover && (channel == null || key == null)) {
      StudioLog.info(
        'feed',
        'PluginFeed idle (channel=${channel ?? 'none'}, pageKey=${key ?? 'none'}, rows=${catalogue.rows.length})',
      );
      return;
    }
    final ids = <int>{};
    for (final layer in [
      page['nodes'],
      ...(page['overlays'] as Map? ?? const {}).values,
    ].whereType<List>()) {
      for (final node in layer.whereType<Json>()) {
        for (final field in ['previewParameter', 'previewMeterPeak', 'previewMeterRms']) {
          if (node[field] case final int id) ids.add(id);
        }
        for (final gate in (node['previewGates'] as List? ?? const []).whereType<Json>()) {
          if (gate['parameter'] case final int id) ids.add(id);
        }
      }
    }
    final graph = page['graph'];
    if (graph is Json && graph['inputs'] is List) {
      ids.addAll((graph['inputs'] as List).whereType<int>());
    }

    Future<void> run(int epoch, LanSession session) async {
      bool current() => epoch == _epoch && identical(session, activeSession);
      try {
        final link = (await readMpcLinks(skin))
            .where((l) => l.device == session.projectIdentity)
            .firstOrNull;
        if (link == null || !current()) return;
        final target = MpcLanTarget(link.path, false);
        final installed = await session.device.catalogue(target);
        if (!current() || installed == null) return;
        if (discover) {
          final layout = await appStore.read(storeJoin(skin, 'TUI.json'));
          if (layout == null ||
              installed.pageKey(page) == null ||
              await session.device.layoutDigest(target) != digest(layout) ||
              !current()) {
            return;
          }
          await attach(installed);
          return;
        }
        if (channel == null ||
            key == null ||
            installed.channel != channel ||
            installed.pageKey(page) != key) {
          return;
        }
        ids.retainAll(catalogue.rows.map((r) => r['index'] as int));
        if (ids.isEmpty) return;
        StudioLog.info('feed', 'PluginFeed started ($channel/$key, ${ids.length} ids)');
        String? previous;
        var loggedFirst = false;
        var wasPaused = false;
        while (current()) {
          final isPaused = paused?.call() == true || session.device.isTouchBusy;
          if (isPaused) {
            if (!wasPaused) {
              wasPaused = true;
              StudioLog.info('feed', 'PluginFeed paused for local touch');
            }
            await Future<void>.delayed(const Duration(milliseconds: 80));
            continue;
          }
          if (wasPaused) {
            wasPaused = false;
            StudioLog.info('feed', 'PluginFeed resumed');
          }
          final watch = Stopwatch()..start();
          final data = await session.device.readValues(channel, key, ids);
          if (!current()) return;
          if (previous != data) {
            final raw = data.isEmpty ? <String, dynamic>{} : jsonDecode(data) as Json;
            final rows = <int, Json>{};
            for (final id in ids) {
              final reading = ParameterCatalogue.reading(raw['$id']);
              if (reading != null) rows[id] = reading;
            }
            publish(rows.length == ids.length ? rows : const {});
            if (!loggedFirst && rows.isNotEmpty) {
              loggedFirst = true;
              StudioLog.info(
                'feed',
                'First readings published (${rows.length}/${ids.length})',
                durationMs: watch.elapsedMilliseconds,
              );
            }
            previous = data;
          }
          await Future<void>.delayed(Duration(milliseconds: data.isEmpty ? 1200 : 120));
        }
      } catch (error) {
        StudioLog.warn('feed', 'PluginFeed error: $error');
        if (current()) {
          publish(const {});
          await Future<void>.delayed(const Duration(seconds: 4));
          if (current()) unawaited(run(epoch, session));
        }
      }
    }

    void restart() {
      final epoch = ++_epoch;
      scheduleMicrotask(() {
        if (epoch != _epoch) return;
        publish(const {});
        final session = activeSession;
        if (session != null &&
            WidgetsBinding.instance.lifecycleState == AppLifecycleState.resumed) {
          unawaited(run(epoch, session));
        }
      });
    }

    _restart = restart;
    lanConnections.addListener(restart);
    _life = AppLifecycleListener(onStateChange: (_) => restart());
    restart();
  }
}

/// Follows the active SynthyBoy view published in `/tmp/synthyboy-overlay-status.txt`
/// on the connected MPC so tab/screen switches on hardware mirror to Play mode.
class MpcViewFollower {
  int _epoch = 0;
  VoidCallback? _restart;
  AppLifecycleListener? _life;
  StreamSubscription<({String state, String view})>? _sub;

  void stop() {
    _epoch++;
    if (_restart != null) lanConnections.removeListener(_restart!);
    _restart = null;
    _life?.dispose();
    _life = null;
    unawaited(_sub?.cancel());
    _sub = null;
  }

  void start({
    required String statusFile,
    required void Function(String state, String view) onView,
  }) {
    stop();

    void run(int epoch, LanSession session) {
      bool current() => epoch == _epoch && identical(session, activeSession);
      if (!current()) return;
      StudioLog.info('live', 'MpcViewFollower started ($statusFile)');
      _sub?.cancel();
      _sub = session.device
          .watchActiveView(statusFile: statusFile)
          .listen(
            (event) {
              if (!current()) return;
              onView(event.state, event.view);
            },
            onError: (Object error) {
              if (!current()) return;
              StudioLog.warn('live', 'MpcViewFollower error: $error');
              Future<void>.delayed(const Duration(seconds: 3), () {
                if (current()) run(epoch, session);
              });
            },
            onDone: () {
              if (!current()) return;
              Future<void>.delayed(const Duration(seconds: 3), () {
                if (current()) run(epoch, session);
              });
            },
          );
    }

    void restart() {
      final epoch = ++_epoch;
      unawaited(_sub?.cancel());
      _sub = null;
      scheduleMicrotask(() {
        if (epoch != _epoch) return;
        final session = activeSession;
        if (session != null &&
            WidgetsBinding.instance.lifecycleState == AppLifecycleState.resumed) {
          run(epoch, session);
        }
      });
    }

    _restart = restart;
    lanConnections.addListener(restart);
    _life = AppLifecycleListener(onStateChange: (_) => restart());
    restart();
  }
}
