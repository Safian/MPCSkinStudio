import 'dart:async';

import 'package:material_ui/material_ui.dart';
import 'package:flutter/services.dart';

import '../core/lossless_json.dart';
import '../studio_theme.dart';
import 'hardware_map.dart';
import 'lan_device.dart';

/// The MPC's buttons, pads, knobs, data wheel and touch strip, played from the app.
class HardwarePanel extends StatefulWidget {
  const HardwarePanel({super.key, required this.device});

  final MpcLanDevice device;

  @override
  State<HardwarePanel> createState() => _HardwarePanelState();
}

class _HardwarePanelState extends State<HardwarePanel> {
  MpcHardwareModel? _model;
  var _busy = true;
  var _on = false;
  var _shift = false;
  var _strip = 0.0;
  Object? _error;

  /// What is still to be sent for each knob, in order.
  final _queues = <int, Future<void>>{};

  /// Steps turned and not yet sent, by knob.
  final _pending = <int, int>{};

  @override
  void initState() {
    super.initState();
    unawaited(_load());
  }

  @override
  void dispose() {
    if (_on && _shift) {
      unawaited(widget.device.sendHardware(buttonUp(shiftNote)).catchError((_) {}));
    }
    super.dispose();
  }

  Future<void> _load() async {
    await _guard(() async {
      final name = widget.device.detectedModel ?? await widget.device.modelName();
      _model = mpcHardwareModel(name);
      if (_model != null) _on = await widget.device.hardwareControlsOn();
    });
  }

  Future<void> _guard(Future<void> Function() work) async {
    if (mounted) setState(() => _busy = true);
    Object? failed;
    try {
      await work();
    } catch (error) {
      failed = error;
    }
    if (mounted) {
      setState(() {
        _busy = false;
        _error = failed;
      });
    }
  }

  Future<void> _send(List<int> bytes) async {
    try {
      await widget.device.sendHardware(bytes);
      if (_error != null && mounted) setState(() => _error = null);
    } catch (error) {
      if (mounted) setState(() => _error = error);
    }
  }

  Future<void> _switch(bool on) async {
    final agreed = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: Text(on ? 'Turn hardware controls on?' : 'Turn hardware controls off?'),
        content: Text(
          'The MPC app restarts and an unsaved project is lost. Save your project on the MPC '
          'first.${on ? ' The controls stay on until the MPC is switched off.' : ''}',
        ),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context, false), child: const Text('Cancel')),
          FilledButton(onPressed: () => Navigator.pop(context, true), child: const Text('Restart')),
        ],
      ),
    );
    if (agreed != true || !mounted) return;
    await _guard(() async {
      if (!on) {
        await widget.device.disableHardwareControls();
        _on = false;
        return;
      }
      final arch = await widget.device.architecture();
      final asset = switch (arch) {
        'armv7l' => 'armv7',
        'aarch64' => 'aarch64',
        _ => throw CoreError('This MPC’s processor ($arch) is not supported.'),
      };
      final data = await rootBundle.load('assets/hardware/hwshim-$asset.so');
      await widget.device.enableHardwareControls(
        data.buffer.asUint8List(data.offsetInBytes, data.lengthInBytes),
      );
      for (var i = 0; i < 30 && !_on; i++) {
        await Future<void>.delayed(const Duration(seconds: 1));
        _on = await widget.device.hardwareControlsOn();
      }
      if (!_on) throw const CoreError('The MPC app did not come back with the controls.');
    });
  }

  void _queue(int cc, Future<void> Function() work) {
    _queues[cc] = (_queues[cc] ?? Future<void>.value()).then((_) => work());
  }

  /// The MPC ignores turns that arrive together with the touch or the release, so both are
  /// given a moment.
  void _touch(MpcKnob knob) => _queue(knob.cc, () async {
    await _send(buttonDown(knob.touchNote));
    await Future<void>.delayed(const Duration(milliseconds: 150));
  });

  void _release(MpcKnob knob) => _queue(knob.cc, () async {
    await Future<void>.delayed(const Duration(milliseconds: 250));
    await _send(buttonUp(knob.touchNote));
  });

  /// A click is shorter than the MPC notices, so a press lasts a moment at least.
  void _press(int key, List<int> bytes) => _queue(key, () async {
    await _send(bytes);
    await Future<void>.delayed(const Duration(milliseconds: 80));
  });

  /// Adds up what is turned while a send is under way.
  void _turn(int cc, int steps) {
    _pending[cc] = (_pending[cc] ?? 0) + steps;
    _queue(cc, () async {
      final step = (_pending[cc] ?? 0).clamp(-63, 63);
      if (step == 0) return;
      _pending[cc] = _pending[cc]! - step;
      await _send(turn(cc, step));
    });
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final model = _model;
    final error = _error == null
        ? null
        : Text('$_error', style: tokens.caption.copyWith(color: tokens.danger));
    if (_busy) return const Center(child: CircularProgressIndicator());
    if (model == null || !_on) {
      return Center(
        child: SingleChildScrollView(
          padding: EdgeInsets.all(tokens.spaceLg),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              Text(
                model == null
                    ? 'Hardware controls work with MPC Key 61 and MPC XL.'
                    : 'Hardware controls are off on this MPC.',
                textAlign: TextAlign.center,
              ),
              if (model != null) ...[
                SizedBox(height: tokens.spaceMd),
                FilledButton(onPressed: () => _switch(true), child: const Text('Turn on')),
              ],
              if (error != null) ...[SizedBox(height: tokens.spaceSm), error],
            ],
          ),
        ),
      );
    }
    final xl = model == MpcHardwareModel.xl;
    return ListView(
      padding: EdgeInsets.all(tokens.spaceMd),
      children: [
        ?error,
        _group(tokens, 'Transport', [for (final (label, note) in transport) _key(label, note)]),
        _group(tokens, 'Q-Links', [
          for (final knob in mpcKnobs(model))
            _Dial(
              label: knob.label,
              onStart: () => _touch(knob),
              onTurn: (steps) => _turn(knob.cc, steps),
              onEnd: () => _release(knob),
            ),
        ]),
        _group(tokens, 'Data wheel and cursor', [
          _Dial(label: 'Data', onTurn: (steps) => _turn(dataWheelCc, steps)),
          _key('Enter', dataWheelPress),
          _key('−', 0x37),
          _key('+', 0x36),
          _key('←', xl ? cursorLeft.xl : cursorLeft.key61),
          _key('↑', xl ? cursorUp.xl : cursorUp.key61),
          _key('↓', xl ? cursorDown.xl : cursorDown.key61),
          _key('→', xl ? cursorRight.xl : cursorRight.key61),
        ]),
        _group(tokens, 'Buttons', [
          FilterChip(
            label: const Text('Shift'),
            selected: _shift,
            onSelected: (on) {
              setState(() => _shift = on);
              unawaited(_send(on ? buttonDown(shiftNote) : buttonUp(shiftNote)));
            },
          ),
          for (final (label, note) in mpcButtons(model)) _key(label, note),
        ]),
        _group(tokens, 'Pads', [for (var i = 0; i < 4; i++) _key('Bank ${'ABCD'[i]}', 0x23 + i)]),
        GridView.count(
          crossAxisCount: 4,
          shrinkWrap: true,
          physics: const NeverScrollableScrollPhysics(),
          mainAxisSpacing: tokens.spaceSm,
          crossAxisSpacing: tokens.spaceSm,
          children: [
            // Pad 1 is bottom left.
            for (final row in [3, 2, 1, 0])
              for (var column = 0; column < 4; column++) _pad(tokens, row * 4 + column),
          ],
        ),
        SizedBox(height: tokens.spaceMd),
        Text('Touch strip', style: tokens.caption),
        Slider(
          value: _strip,
          onChangeStart: (_) => _send(buttonDown(xl ? 0x41 : 0x4E)),
          onChanged: (value) {
            setState(() => _strip = value);
            unawaited(_send(strip(value)));
          },
          onChangeEnd: (_) => _send(buttonUp(xl ? 0x41 : 0x4E)),
        ),
        TextButton(
          onPressed: () => _switch(false),
          child: const Text('Turn hardware controls off'),
        ),
      ],
    );
  }

  Widget _group(StudioTokens tokens, String title, List<Widget> children) => Padding(
    padding: EdgeInsets.only(bottom: tokens.spaceMd),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text(title, style: tokens.caption),
        SizedBox(height: tokens.spaceXs),
        Wrap(spacing: tokens.spaceXs, runSpacing: tokens.spaceXs, children: children),
      ],
    ),
  );

  /// A button, down for as long as it is held.
  Widget _key(String label, int note) => _Held(
    onDown: () => _press(0x100 + note, buttonDown(note)),
    onUp: () => _queue(0x100 + note, () => _send(buttonUp(note))),
    child: Text(label),
  );

  Widget _pad(StudioTokens tokens, int index) => _Held(
    onDown: () => _press(0x200 + index, padDown(padNotes[index])),
    onUp: () => _queue(0x200 + index, () => _send(padUp(padNotes[index]))),
    child: Center(child: Text('${index + 1}')),
  );
}

/// Reports the press and the release, so that held buttons and pads work as on the MPC.
class _Held extends StatefulWidget {
  const _Held({required this.onDown, required this.onUp, required this.child});

  final VoidCallback onDown, onUp;
  final Widget child;

  @override
  State<_Held> createState() => _HeldState();
}

class _HeldState extends State<_Held> {
  var _down = false;

  void _set(bool down) {
    if (down == _down) return;
    setState(() => _down = down);
    down ? widget.onDown() : widget.onUp();
  }

  @override
  void dispose() {
    // Never leave a button or a pad held on the MPC.
    if (_down) widget.onUp();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return Listener(
      onPointerDown: (_) => _set(true),
      onPointerUp: (_) => _set(false),
      onPointerCancel: (_) => _set(false),
      child: Container(
        constraints: const BoxConstraints(minWidth: 40, minHeight: 36),
        padding: EdgeInsets.symmetric(horizontal: tokens.spaceSm, vertical: tokens.spaceXs),
        decoration: BoxDecoration(
          color: _down ? tokens.accentSoft : tokens.surface2,
          border: Border.all(color: _down ? tokens.accent : tokens.borderSubtle),
          borderRadius: BorderRadius.circular(tokens.radiusSm),
        ),
        child: Center(widthFactor: 1, heightFactor: 1, child: widget.child),
      ),
    );
  }
}

/// A knob turned by dragging up and down, or with the scroll wheel.
class _Dial extends StatefulWidget {
  const _Dial({required this.label, required this.onTurn, this.onStart, this.onEnd});

  final String label;
  final void Function(int steps) onTurn;
  final VoidCallback? onStart, onEnd;

  @override
  State<_Dial> createState() => _DialState();
}

class _DialState extends State<_Dial> {
  static const _pixelsPerStep = 3.0;
  var _carry = 0.0;

  void _move(double dy) {
    _carry -= dy / _pixelsPerStep;
    final steps = _carry.truncate();
    if (steps == 0) return;
    _carry -= steps;
    widget.onTurn(steps);
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return GestureDetector(
      onVerticalDragStart: (_) {
        _carry = 0;
        widget.onStart?.call();
      },
      onVerticalDragUpdate: (details) => _move(details.delta.dy),
      onVerticalDragEnd: (_) => widget.onEnd?.call(),
      onVerticalDragCancel: () => widget.onEnd?.call(),
      child: Container(
        width: 52,
        height: 52,
        decoration: BoxDecoration(
          shape: BoxShape.circle,
          color: tokens.surface2,
          border: Border.all(color: tokens.borderStrong),
        ),
        alignment: Alignment.center,
        child: Text(widget.label, style: tokens.caption),
      ),
    );
  }
}
