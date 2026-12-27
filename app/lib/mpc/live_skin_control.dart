// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import '../core/bridge_types.dart';
import '../core/midi_cc_map.dart';
import '../core/studio_log.dart';
import '../document.dart';
import 'lan_sessions.dart';
import 'xl_touch_route.dart' show mpcNodeTouchPoint;

enum _ActiveMode { none, touch, midi }

/// Bridges live Play-mode interactions on the locally rendered skin directly
/// to the connected MPC over SSH:
/// - **Touch** (`/tmp/xtouch` / `/tmp/mtouch`), guarded against MPC popups
///   (`mpcOverlayState == hidden*`) so blind taps never hit system dialogs.
/// - **MIDI CC** (ALSA `amidi` / `/dev/snd/midiC*D*`), background-safe even when
///   SynthyBoy is covered or in the background.
class LiveSkinControl {
  static const Duration _sampleInterval = Duration(milliseconds: 65);
  static const Duration _midiInterval = Duration(milliseconds: 45);

  /// Global master switch for direct Play-mode SSH control.
  /// Individual Play sessions can also toggle [StudioDocument.liveControlEnabled].
  static bool enabled = true;

  _ActiveMode _mode = _ActiveMode.none;
  (int, int)? _anchor;
  double _pendingDeltaY = 0;
  MidiCcBinding? _midiBinding;
  int? _pendingCcVal;
  int? _lastSentCcVal;
  Timer? _debounceTimer;
  bool _sending = false;
  bool _finalFlushPending = false;
  bool _disposed = false;
  int _gestureEpoch = 0;

  static bool isOverlayHidden(StudioDocument doc) =>
      doc.mpcOverlayState?.startsWith('hidden') == true;

  static (int, int)? nodeScreenPoint(StudioDocument doc, Json node) {
    final point = mpcNodeTouchPoint(doc, node);
    if (point == null) return null;
    return (point.x.clamp(16, 1263), point.y.clamp(110, 735));
  }

  bool _canSendBase(StudioDocument doc) {
    if (!enabled ||
        _disposed ||
        !doc.livePreview ||
        !doc.liveControlEnabled ||
        doc.preview.mockMode) {
      return false;
    }
    return activeSession != null;
  }

  bool _canSendTouch(StudioDocument doc) {
    if (!_canSendBase(doc)) return false;
    if (isOverlayHidden(doc)) return false;
    return activeSession?.device.remoteTouchBinary != null;
  }

  void _syncCustomMidiPort(StudioDocument doc) {
    final device = activeSession?.device;
    if (device == null) return;
    final port = doc.customMidiPort?.trim();
    device.customMidiPort = port == null || port.isEmpty ? null : port;
  }

  MidiCcBinding? _resolveMidiBinding(StudioDocument doc, int? param) {
    if (param == null) return null;
    if (doc.liveTransport == LiveControlTransport.touch) return null;
    return doc.midiCcMap.bindingFor(param);
  }

  void beginDrag(StudioDocument doc, Json node) {
    _gestureEpoch++;
    _debounceTimer?.cancel();
    _debounceTimer = null;
    _finalFlushPending = false;
    _pendingDeltaY = 0;
    _anchor = null;
    _midiBinding = null;
    _pendingCcVal = null;
    _lastSentCcVal = null;
    _mode = _ActiveMode.none;

    if (!_canSendBase(doc)) return;
    _syncCustomMidiPort(doc);
    final param = node['previewParameter'] as int?;
    final binding = _resolveMidiBinding(doc, param);
    final wantsMidi =
        doc.liveTransport == LiveControlTransport.midi ||
        (doc.liveTransport == LiveControlTransport.auto && binding != null);

    if (wantsMidi) {
      final device = activeSession?.device;
      if (binding != null && device != null && device.hasMidiOutput) {
        _mode = _ActiveMode.midi;
        _midiBinding = binding;
        StudioLog.info(
          'live',
          'beginDrag MIDI P${binding.parameterId} -> Ch${binding.channel} CC${binding.cc}',
        );
      }
      return;
    }

    if (doc.liveTransport == LiveControlTransport.midi) return;
    if (isOverlayHidden(doc)) {
      StudioLog.info('live', 'Touch blocked: MPC overlay is ${doc.mpcOverlayState}');
      return;
    }
    if (_canSendTouch(doc)) {
      _anchor = nodeScreenPoint(doc, node);
      if (_anchor != null) {
        _mode = _ActiveMode.touch;
        StudioLog.info(
          'live',
          'beginDrag ${node['type']} P${node['previewParameter']} @ ${_anchor!.$1},${_anchor!.$2}',
        );
      }
    }
  }

  void addDragDelta(double deltaArtY) {
    if (_mode != _ActiveMode.touch || _anchor == null || _disposed || !deltaArtY.isFinite) return;
    _pendingDeltaY += deltaArtY;
    if (_sending) return;
    _debounceTimer ??= Timer(_sampleInterval, () {
      _debounceTimer = null;
      unawaited(_flushDrag(_gestureEpoch));
    });
  }

  void sendValue(StudioDocument doc, int parameter, double normalized) {
    if (_mode != _ActiveMode.midi || _disposed) return;
    final binding = _midiBinding;
    if (binding == null || binding.parameterId != parameter) return;
    _pendingCcVal = binding.valueForNormalized(normalized);
    if (_sending) return;
    _debounceTimer ??= Timer(_midiInterval, () {
      _debounceTimer = null;
      unawaited(_flushMidi(_gestureEpoch));
    });
  }

  void endDrag() {
    _debounceTimer?.cancel();
    _debounceTimer = null;
    if (_mode == _ActiveMode.midi) {
      _finalFlushPending = true;
      if (!_sending) {
        if (_pendingCcVal != null && _pendingCcVal != _lastSentCcVal) {
          unawaited(_flushMidi(_gestureEpoch));
        } else {
          _clearMidiState();
        }
      }
      return;
    }
    if (_mode != _ActiveMode.touch || _anchor == null) return;
    _finalFlushPending = true;
    if (!_sending) {
      if (_pendingDeltaY.abs() >= 6) {
        unawaited(_flushDrag(_gestureEpoch));
      } else {
        _clearTouchState();
      }
    }
  }

  void sendTap(StudioDocument doc, Json node, {double? normalizedValue}) {
    if (!_canSendBase(doc)) return;
    _syncCustomMidiPort(doc);
    final param = node['previewParameter'] as int?;
    final binding = _resolveMidiBinding(doc, param);
    final wantsMidi =
        doc.liveTransport == LiveControlTransport.midi ||
        (doc.liveTransport == LiveControlTransport.auto && binding != null);

    if (wantsMidi) {
      final device = activeSession?.device;
      if (binding == null || device == null || !device.hasMidiOutput) return;
      final norm = normalizedValue ?? doc.preview.value(binding.parameterId);
      final ccVal = binding.valueForNormalized(norm);
      unawaited(
        _runSingle(() async {
          final watch = Stopwatch()..start();
          try {
            await device.sendMidiCc(binding.channel, binding.cc, ccVal);
            StudioLog.info(
              'live',
              'MIDI tap P${binding.parameterId} Ch${binding.channel} CC${binding.cc}=$ccVal',
              durationMs: watch.elapsedMilliseconds,
            );
          } catch (error) {
            StudioLog.error(
              'live',
              'MIDI tap failed Ch${binding.channel} CC${binding.cc}',
              error: error,
              durationMs: watch.elapsedMilliseconds,
            );
          }
        }),
      );
      return;
    }

    if (doc.liveTransport == LiveControlTransport.midi) return;
    if (isOverlayHidden(doc)) {
      StudioLog.info('live', 'Tap blocked: MPC overlay is ${doc.mpcOverlayState}');
      return;
    }
    if (!_canSendTouch(doc)) return;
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

  void sendDiscreteValue(StudioDocument doc, int parameter, double normalized) {
    if (!_canSendBase(doc)) return;
    _syncCustomMidiPort(doc);
    final binding = _resolveMidiBinding(doc, parameter);
    final device = activeSession?.device;
    if (binding == null || device == null || !device.hasMidiOutput) return;
    final ccVal = binding.valueForNormalized(normalized);
    unawaited(
      _runSingle(() async {
        final watch = Stopwatch()..start();
        try {
          await device.sendMidiCc(binding.channel, binding.cc, ccVal);
          StudioLog.info(
            'live',
            'MIDI discrete P$parameter Ch${binding.channel} CC${binding.cc}=$ccVal',
            durationMs: watch.elapsedMilliseconds,
          );
        } catch (error) {
          StudioLog.error(
            'live',
            'MIDI discrete failed Ch${binding.channel} CC${binding.cc}',
            error: error,
            durationMs: watch.elapsedMilliseconds,
          );
        }
      }),
    );
  }

  Future<void> _flushMidi(int epoch) async {
    if (_sending || _disposed) return;
    _sending = true;
    try {
      while (!_disposed && epoch == _gestureEpoch && _midiBinding != null) {
        final next = _pendingCcVal;
        if (next == null || next == _lastSentCcVal) break;
        final binding = _midiBinding!;
        final device = activeSession?.device;
        if (device == null || !device.hasMidiOutput) break;
        final watch = Stopwatch()..start();
        try {
          await device.sendMidiCc(binding.channel, binding.cc, next);
          _lastSentCcVal = next;
          StudioLog.info(
            'live',
            'MIDI Ch${binding.channel} CC${binding.cc}=$next',
            durationMs: watch.elapsedMilliseconds,
          );
        } catch (error) {
          StudioLog.error(
            'live',
            'MIDI failed Ch${binding.channel} CC${binding.cc}',
            error: error,
            durationMs: watch.elapsedMilliseconds,
          );
          break;
        }
      }
    } finally {
      _sending = false;
      if (_finalFlushPending && epoch == _gestureEpoch) {
        _clearMidiState();
      }
    }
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
        _clearTouchState();
      }
    }
  }

  void _clearTouchState() {
    _anchor = null;
    _pendingDeltaY = 0;
    _finalFlushPending = false;
    _mode = _ActiveMode.none;
  }

  void _clearMidiState() {
    _midiBinding = null;
    _pendingCcVal = null;
    _lastSentCcVal = null;
    _finalFlushPending = false;
    _mode = _ActiveMode.none;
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
    _clearTouchState();
    _clearMidiState();
  }
}
