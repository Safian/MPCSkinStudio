import 'dart:async';

import 'package:flutter/foundation.dart';

import 'hardware_map.dart';

/// Sends what is done on the app's controls to the MPC, in order and with the pauses the MPC
/// needs.
class HardwareControls {
  HardwareControls({required this.model, required this._send});

  final MpcHardwareModel model;
  final Future<void> Function(List<int> bytes) _send;

  final shift = ValueNotifier(false);

  /// The pad bank chosen here, or -1 before one is: the MPC does not tell which one it is on.
  final bank = ValueNotifier(-1);

  /// The last send that failed.
  final error = ValueNotifier<Object?>(null);

  /// What is still to be sent for each control, in order.
  final _queues = <int, Future<void>>{};

  /// Steps turned and not yet sent, by knob.
  final _pending = <int, int>{};

  Future<void> send(List<int> bytes) async {
    try {
      await _send(bytes);
      error.value = null;
    } catch (failed) {
      error.value = failed;
    }
  }

  void _queue(int key, Future<void> Function() work) {
    _queues[key] = (_queues[key] ?? Future<void>.value()).then((_) => work());
  }

  /// A click is shorter than the MPC notices, so a press lasts a moment at least.
  void _press(int key, List<int> bytes) => _queue(key, () async {
    await send(bytes);
    await Future<void>.delayed(const Duration(milliseconds: 80));
  });

  void down(int note) => _press(0x100 + note, buttonDown(note));
  void up(int note) => _queue(0x100 + note, () => send(buttonUp(note)));

  void padStart(int index) => _press(0x200 + index, padDown(mpcPads(model)[index]));
  void padEnd(int index) => _queue(0x200 + index, () => send(padUp(mpcPads(model)[index])));

  void crossfade(double position) => _queue(0x400, () => send(crossfader(position)));

  void toggleShift() {
    shift.value = !shift.value;
    unawaited(send(shift.value ? buttonDown(shiftNote) : buttonUp(shiftNote)));
  }

  /// The MPC ignores turns that arrive together with the touch or the release, so both are
  /// given a moment.
  void touch(MpcKnob knob) => _queue(knob.cc, () async {
    await send(buttonDown(knob.touchNote));
    await Future<void>.delayed(const Duration(milliseconds: 150));
  });

  void release(MpcKnob knob) => _queue(knob.cc, () async {
    await Future<void>.delayed(const Duration(milliseconds: 250));
    await send(buttonUp(knob.touchNote));
  });

  /// Adds up what is turned while a send is under way.
  void turnBy(int cc, int steps) {
    _pending[cc] = (_pending[cc] ?? 0) + steps;
    _queue(cc, () async {
      final step = (_pending[cc] ?? 0).clamp(-63, 63);
      if (step == 0) return;
      _pending[cc] = _pending[cc]! - step;
      await send(turn(cc, step));
    });
  }

  /// Only called on models that have a strip.
  int get _stripNote => mpcStripNote(model)!;

  void stripStart() => _queue(0x300, () => send(buttonDown(_stripNote)));
  void stripMove(double position) => _queue(0x300, () => send(strip(position)));
  void stripEnd() => _queue(0x300, () => send(buttonUp(_stripNote)));

  /// Never leave Shift held on the MPC.
  void releaseAll() {
    // Without telling listeners: this runs while the controls are being taken down.
    if (shift.value) unawaited(send(buttonUp(shiftNote)));
  }
}
