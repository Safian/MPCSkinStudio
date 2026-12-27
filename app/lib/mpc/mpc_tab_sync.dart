// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import '../core/bridge_types.dart';
import '../core/mpc_tab_nav.dart';
import '../core/studio_log.dart';
import '../document.dart';
import 'lan_sessions.dart';

/// Mirrors phone/desktop Play-mode screen switches onto the connected MPC
/// by tapping the MPC bottom function-key bar over the persistent SSH pipe.
class MpcTabSync {
  int? _barPage;
  final Map<int, int> _lastSubByTab = {};
  int _epoch = 0;
  Completer<({int tab, int sub})>? _landWaiter;

  void observeMpcScreen(int tab, int sub, List<Json> screens) {
    _lastSubByTab[tab] = sub;
    final model = MpcTabBarModel.fromScreens(screens);
    _barPage = model.bestPageForTab(tab, preferredPage: _barPage);
    final waiter = _landWaiter;
    if (waiter != null && !waiter.isCompleted) {
      waiter.complete((tab: tab, sub: sub));
    }
  }

  Future<bool> syncToScreen({
    required StudioDocument doc,
    required Json? previousScreen,
    required Json targetScreen,
  }) async {
    if (!doc.livePreview ||
        !doc.liveControlEnabled ||
        !doc.syncTabsToMpc ||
        doc.preview.mockMode ||
        doc.generic) {
      return false;
    }
    if (doc.mpcOverlayState?.startsWith('hidden') == true) {
      StudioLog.info(
        'live',
        'Skipped MPC tab sync while MPC popup/overlay is ${doc.mpcOverlayState}',
      );
      return false;
    }
    final device = activeSession?.device;
    if (device == null || device.remoteTouchBinary == null) {
      return false;
    }
    final prevTab = (previousScreen?['tab'] as num?)?.toInt();
    final prevSub = (previousScreen?['screen'] as num?)?.toInt();
    final targetTab = (targetScreen['tab'] as num?)?.toInt();
    final targetSub = (targetScreen['screen'] as num?)?.toInt();
    if (prevTab == null || prevSub == null || targetTab == null || targetSub == null) {
      return false;
    }
    if (prevTab == targetTab && prevSub == targetSub) {
      return false;
    }

    final model = MpcTabBarModel.fromScreens(doc.screens);
    final plan = model.planNavigation(
      currentTab: prevTab,
      currentSub: prevSub,
      targetTab: targetTab,
      targetSub: targetSub,
      currentBarPage: _barPage,
      knownTargetSub: _lastSubByTab[targetTab],
    );
    if (plan.taps.isEmpty) return false;

    final epoch = ++_epoch;
    final watch = Stopwatch()..start();
    try {
      for (var i = 0; i < plan.taps.length; i++) {
        if (epoch != _epoch || doc.mpcOverlayState?.startsWith('hidden') == true) {
          return false;
        }
        final tap = plan.taps[i];
        await device.remoteTap(tap.x, tap.y, holdMs: 30);
        if (i + 1 < plan.taps.length) {
          await Future<void>.delayed(const Duration(milliseconds: 90));
        }
      }
      _barPage = plan.nextBarPage;

      if (plan.needsSubSyncAfterLand && plan.targetSlotX != null && epoch == _epoch) {
        final waiter = Completer<({int tab, int sub})>();
        _landWaiter = waiter;
        int landedSub = 0;
        try {
          final landed = await waiter.future.timeout(const Duration(milliseconds: 450));
          if (landed.tab == targetTab) landedSub = landed.sub;
        } catch (_) {
          // Default to sub-tab 0 if MpcViewFollower did not report within 450 ms.
        } finally {
          if (identical(_landWaiter, waiter)) _landWaiter = null;
        }
        if (epoch == _epoch && doc.mpcOverlayState?.startsWith('hidden') != true) {
          final extra = model.subTabTapsNeeded(
            fnKeyIndex: targetTab,
            fromSub: landedSub,
            toSub: targetSub,
          );
          for (var i = 0; i < extra; i++) {
            if (epoch != _epoch || doc.mpcOverlayState?.startsWith('hidden') == true) {
              return false;
            }
            await Future<void>.delayed(const Duration(milliseconds: 90));
            await device.remoteTap(plan.targetSlotX!, mpcTabBarY, holdMs: 30);
          }
        }
      }

      _lastSubByTab[targetTab] = targetSub;
      StudioLog.info(
        'live',
        'Synced MPC tab -> ${targetScreen['name']} (tab=$targetTab sub=$targetSub, ${plan.taps.length} taps)',
        durationMs: watch.elapsedMilliseconds,
      );
      return true;
    } catch (error) {
      StudioLog.warn(
        'live',
        'MPC tab sync failed -> ${targetScreen['name']}: $error',
        durationMs: watch.elapsedMilliseconds,
      );
      return false;
    }
  }

  void reset() {
    _epoch++;
    _barPage = null;
    _lastSubByTab.clear();
    final waiter = _landWaiter;
    _landWaiter = null;
    if (waiter != null && !waiter.isCompleted) {
      waiter.completeError(StateError('Tab sync reset'));
    }
  }
}
