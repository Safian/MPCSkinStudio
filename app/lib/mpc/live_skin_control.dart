// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:flutter/widgets.dart' show Offset;

import '../core/bridge_types.dart';
import '../core/studio_log.dart';
import '../document.dart';
import '../geometry.dart';
import 'lan_sessions.dart';

/// Bridges live Play-mode interactions on the locally rendered downloaded skin
/// directly to the connected MPC over SSH (`/tmp/xtouch` / `/tmp/mtouch`),
/// with coalesced debouncing and single-in-flight queuing so the client stays
/// 120fps responsive with zero DRM video streaming and zero feedback loops.
class LiveSkinControl {
  static const Duration _sampleInterval = Duration(milliseconds: 65);

  /// Global master switch for direct Play-mode SSH control.
  /// Individual Play sessions can also toggle [StudioDocument.liveControlEnabled].
  static bool enabled = true;

  (int, int)? _anchor;
  double _pendingDeltaY = 0;
  Timer? _debounceTimer;
  bool _sending = false;
  bool _finalFlushPending = false;
  bool _disposed = false;
  int _gestureEpoch = 0;

  static (int, int)? nodeScreenPoint(StudioDocument doc, Json node) {
    if (doc.generic || doc.projection == null) return null;
    final page = nodeRect(doc.projection!);
    final control = nodeRect(node, local: false).shift(-page.topLeft);
    if (page.width != 1280 ||
        page.height > 628 ||
        control.isEmpty ||
        !control.overlaps(Offset.zero & page.size)) {
      return null;
    }
    final x = control.center.dx.round().clamp(16, 1263);
    final y = (110 + control.center.dy.round()).clamp(110, 735);
    return (x, y);
  }

  bool _canSend(StudioDocument doc) {
    if (!enabled || _disposed || !doc.livePreview || !doc.liveControlEnabled || doc.preview.mockMode) {
      return false;
    }
    final session = activeSession;
    return session != null && session.device.remoteTouchBinary != null;
  }

  void beginDrag(StudioDocument doc, Json node) {
    _gestureEpoch++;
    _debounceTimer?.cancel();
    _debounceTimer = null;
    _finalFlushPending = false;
    _pendingDeltaY = 0;
    _anchor = _canSend(doc) ? nodeScreenPoint(doc, node) : null;
    if (_anchor != null) {
      StudioLog.info(
        'live',
        'beginDrag ${node['type']} P${node['previewParameter']} @ ${_anchor!.$1},${_anchor!.$2}',
      );
    }
  }

  void addDragDelta(double deltaArtY) {
    if (_anchor == null || _disposed || !deltaArtY.isFinite) return;
    _pendingDeltaY += deltaArtY;
    if (_sending) return;
    _debounceTimer ??= Timer(_sampleInterval, () {
      _debounceTimer = null;
      unawaited(_flushDrag(_gestureEpoch));
    });
  }

  void endDrag() {
    _debounceTimer?.cancel();
    _debounceTimer = null;
    if (_anchor == null) return;
    _finalFlushPending = true;
    if (!_sending) {
      if (_pendingDeltaY.abs() >= 6) {
        unawaited(_flushDrag(_gestureEpoch));
      } else {
        _anchor = null;
        _pendingDeltaY = 0;
        _finalFlushPending = false;
      }
    }
  }

  void sendTap(StudioDocument doc, Json node) {
    if (!_canSend(doc)) return;
    final point = nodeScreenPoint(doc, node);
    final device = activeSession?.device;
    if (point == null || device == null) return;
    unawaited(
      _runSingle(() async {
        final watch = Stopwatch()..start();
        try {
          await device.remoteTap(point.$1, point.$2, holdMs: 25);
          StudioLog.info(
            'live',
            'tap ${node['type']} P${node['previewParameter']} @ ${point.$1},${point.$2}',
            durationMs: watch.elapsedMilliseconds,
          );
        } catch (error) {
          StudioLog.error(
            'live',
            'tap failed @ ${point.$1},${point.$2}',
            error: error,
            durationMs: watch.elapsedMilliseconds,
          );
        }
      }),
    );
  }

  Future<void> _flushDrag(int epoch) async {
    if (_sending || _disposed) return;
    _sending = true;
    try {
      while (!_disposed &&
          epoch == _gestureEpoch &&
          _anchor != null &&
          _pendingDeltaY.abs() >= (_finalFlushPending ? 6.0 : 8.0)) {
        final device = activeSession?.device;
        if (device == null || device.remoteTouchBinary == null) break;
        final (x, y) = _anchor!;
        final step = _pendingDeltaY.round().clamp(-120, 120);
        _pendingDeltaY -= step;
        final endY = (y + step).clamp(110, 735);
        if ((endY - y).abs() < 6) break;
        final watch = Stopwatch()..start();
        final isFinal = _finalFlushPending;
        try {
          await device.remoteDrag(x, y, x, endY, durationMs: 45);
          StudioLog.info(
            'live',
            'drag${isFinal ? ' (final)' : ''} $x,$y -> $x,$endY (dy=$step)',
            durationMs: watch.elapsedMilliseconds,
          );
        } catch (error) {
          StudioLog.error(
            'live',
            'drag failed $x,$y -> $x,$endY',
            error: error,
            durationMs: watch.elapsedMilliseconds,
          );
          if (epoch == _gestureEpoch) _pendingDeltaY = 0;
          break;
        }
      }
    } finally {
      _sending = false;
      if (_finalFlushPending && epoch == _gestureEpoch) {
        _anchor = null;
        _pendingDeltaY = 0;
        _finalFlushPending = false;
      }
    }
  }

  Future<void> _runSingle(Future<void> Function() action) async {
    if (_sending || _disposed) return;
    _sending = true;
    try {
      await action();
    } finally {
      _sending = false;
    }
  }

  void dispose() {
    _disposed = true;
    _gestureEpoch++;
    _debounceTimer?.cancel();
    _debounceTimer = null;
    _finalFlushPending = false;
    _anchor = null;
    _pendingDeltaY = 0;
  }
}
