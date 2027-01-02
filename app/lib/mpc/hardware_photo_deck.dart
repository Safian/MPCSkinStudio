import 'package:material_ui/material_ui.dart';

import '../studio_theme.dart';
import 'hardware_controls.dart';
import 'hardware_map.dart';
import 'hardware_widgets.dart';

/// The controls of the desktop window: Akai's picture of the MPC with working buttons, pads
/// and knobs on it. Positions are in the pixels of the pictures.
class PhotoDeck extends StatefulWidget {
  const PhotoDeck({
    super.key,
    required this.controls,
    required this.screen,
    required this.menu,
    required this.onFullScreen,
  });

  final VoidCallback onFullScreen;

  final HardwareControls controls;

  /// The MPC's screen, which takes clicks as touches.
  final Widget screen;

  /// What the picture has no button for.
  final Widget menu;

  @override
  State<PhotoDeck> createState() => _PhotoDeckState();
}

class _PhotoDeckState extends State<PhotoDeck> {
  /// Key 61 only: the screen large above the MPC, or in the MPC's own small display.
  var _large = true;

  HardwareControls get _c => widget.controls;

  @override
  Widget build(BuildContext context) {
    final xl = _c.model == MpcHardwareModel.xl;
    final size = xl
        ? const Size(1128, 990)
        : _large
        ? const Size(1920, 1180)
        : const Size(1920, 660);
    return ValueListenableBuilder(
      valueListenable: _c.shift,
      builder: (context, shift, _) => Stack(
        children: [
          Positioned.fill(
            child: Padding(
              padding: const EdgeInsets.all(12),
              child: FittedBox(
                child: SizedBox.fromSize(
                  size: size,
                  child: Stack(children: xl ? _xl(shift) : _key61(shift)),
                ),
              ),
            ),
          ),
          Positioned(top: 8, right: 8, child: widget.menu),
        ],
      ),
    );
  }

  List<Widget> _key61(bool shift) {
    const width = 1840.0, k = width / 1560, left = 40.0;
    final top = _large ? 596.0 : 40.0;
    Rect at(num x, num y, num w, num h) => Rect.fromLTWH(left + x * k, top + y * k, w * k, h * k);
    // The display's lit area in the photo.
    final display = at(666, 51.4, 236, 148);
    return [
      Positioned(
        left: left,
        top: top,
        width: width,
        height: 484 * k,
        child: Image.asset('assets/devices/photos/mpc_key_61.png', fit: BoxFit.fill),
      ),
      if (_large) Positioned(left: 512, top: 12, width: 896, height: 560, child: widget.screen),
      if (!_large) ...[
        _black(display.inflate(4 * k)),
        Positioned.fromRect(rect: display, child: widget.screen),
      ] else
        _hot(
          display,
          'Show the screen in the MPC',
          onDown: () => setState(() => _large = false),
          onUp: () {},
        ),
      if (!_large)
        Positioned(
          left: display.left,
          top: 4,
          child: TextButton(
            onPressed: () => setState(() => _large = true),
            child: const Text('Large screen', style: TextStyle(fontSize: 22)),
          ),
        ),

      // Beside the picture, so that it covers nothing of the MPC's screen.
      _fullScreen(
        _large
            ? const Rect.fromLTWH(1420, 508, 64, 64)
            : Rect.fromLTWH(display.right - 44, 0, 44, 44),
      ),

      // Pad banks A and B above C and D.
      for (var i = 0; i < 4; i++) _bank(at(183.0 + 40 * (i % 2), 44.0 + 28 * (i ~/ 2), 33, 15), i),
      _button(at(50, 137, 34, 16), 'Tap tempo', 0x35),
      _named(at(90, 137, 34, 16), 'Metronome'),
      _named(at(229, 193, 34, 16), 'Note repeat'),
      _strip(at(282, 33, 34, 182)),
      for (var row = 0; row < 4; row++)
        for (var column = 0; column < 4; column++)
          _pad(
            at([357.0, 404, 451, 497][column], [177.0, 130, 83, 36][row], 40, 39),
            row * 4 + column,
          ),
      _named(at(554, 43, 33, 15), 'Full level'),
      _named(at(594, 43, 33, 15), '16 level'),
      _named(at(554, 72, 33, 15), 'Erase'),
      _named(at(594, 72, 33, 15), 'Copy'),
      _shiftKey(at(555, 165, 32, 15), shift),
      _named(at(595, 165, 32, 15), 'Menu'),
      _named(at(555, 193, 32, 15), 'Browse'),
      _named(at(595, 193, 32, 15), 'Main'),
      // Q1 is the top knob.
      for (var i = 0; i < 4; i++)
        _knob(at(938, [34.0, 82, 131, 177][i], 40, 40), mpcKnobs(_c.model)[3 - i]),
      _named(at(1028, 58, 33, 15), 'Q-Link bank'),
      _wheel(at(1013, 96, 66, 66)),
      _button(at(1006, 171, 32, 15), '−', 0x37),
      _button(at(1046, 171, 32, 15), '+', 0x36),
      _named(at(1115, 45, 32, 15), 'Program edit'),
      _named(at(1156, 45, 32, 15), 'Step seq'),
      _named(at(1196, 45, 32, 15), 'Mixer'),
      _named(at(1236, 45, 32, 15), 'Track mute'),
      _named(at(1276, 45, 32, 15), 'Automation'),
      _named(at(1156, 73, 32, 15), 'Sample edit'),
      _named(at(1196, 73, 32, 15), 'TC'),
      _named(at(1236, 73, 32, 15), 'Undo'),
      _shiftKey(at(1276, 73, 32, 15), shift),
      for (final (i, name) in const ['Rec', 'Overdub', 'Stop', 'Play', 'Play start'].indexed)
        _button(
          at(1112.0 + 40 * i, 186, 32, 22),
          name,
          transport.firstWhere((t) => t.$1 == name).$2,
        ),
    ];
  }

  List<Widget> _xl(bool shift) {
    const width = 1128.0, k = width / 654;
    Rect at(num x, num y, num w, num h) => Rect.fromLTWH(x * k, y * k, w * k, h * k);
    final knobs = mpcKnobs(_c.model);
    // The display's lit area in the photo.
    final display = at(197, 20, 259.5, 162.5);
    return [
      Positioned(
        left: 0,
        top: 0,
        width: width,
        height: 574 * k,
        child: Image.asset('assets/devices/photos/mpc_xl.png', fit: BoxFit.fill),
      ),
      // Black well into the bezel: the photo's own screen smears past its edge when enlarged.
      _black(display.inflate(4 * k)),
      Positioned.fromRect(rect: display, child: widget.screen),
      _fullScreen(const Rect.fromLTWH(820, 40, 56, 56)),
      for (var i = 0; i < 16; i++) _knob(at(24 + i * 38.6, 261, 28, 28), knobs[i]),
      _strip(at(36, 345, 40, 148)),
      for (var row = 0; row < 4; row++)
        for (var column = 0; column < 4; column++)
          _pad(
            at([244.0, 288, 332, 374][column], [465.0, 423, 380, 337][row], 38, 38),
            row * 4 + column,
          ),
      for (var i = 0; i < 4; i++) _bank(at(84.0 + 26.4 * i, 378, 22, 14), i),
      _named(at(163, 396, 22, 13), 'Browse'),
      _named(at(84, 462, 22, 13), 'Sample edit'),
      _named(at(137, 462, 22, 13), 'Track mute'),
      _named(at(137, 480, 22, 13), 'Mixer'),
      _named(at(163, 480, 22, 13), 'Program edit'),
      _named(at(202, 345, 22, 13), 'Full level'),
      _named(at(202, 362, 22, 13), '16 level'),
      _named(at(202, 396, 22, 13), 'Next seq'),
      _shiftKey(at(202, 429, 22, 13), shift),
      _named(at(202, 464, 22, 13), 'Erase'),
      _named(at(202, 481, 22, 13), 'Note repeat'),
      _button(at(431, 345, 22, 13), 'Tap tempo', 0x35),
      _named(at(431, 379, 22, 13), 'Menu'),
      _named(at(431, 396, 22, 13), 'Main'),
      _shiftKey(at(431, 429, 22, 13), shift),
      _named(at(472, 345, 22, 13), 'Copy'),
      _named(at(498, 345, 22, 13), 'Automation'),
      _named(at(523, 345, 22, 13), 'Undo'),
      _button(at(520, 410, 17, 12), 'Enter', dataWheelPress),
      _named(at(471, 430, 22, 13), 'Metronome'),
      _named(at(497, 430, 22, 13), 'TC'),
      _wheel(at(567, 333, 50, 50)),
      _button(at(569, 388, 18, 12), '−', 0x37),
      _button(at(592, 388, 18, 12), '+', 0x36),
      _button(at(581, 408, 17, 12), '↑', cursorUp.xl),
      _button(at(569, 421, 12, 15), '←', cursorLeft.xl),
      _button(at(597, 421, 12, 15), '→', cursorRight.xl),
      _button(at(581, 436, 17, 12), '↓', cursorDown.xl),
      for (final (i, name) in const ['Rec', 'Overdub', 'Stop', 'Play', 'Play start'].indexed)
        _button(
          at([471.0, 500, 530, 560, 590][i], 485, 25, 17),
          name,
          transport.firstWhere((t) => t.$1 == name).$2,
        ),
    ];
  }

  Widget _black(Rect rect) => Positioned.fromRect(
    rect: rect,
    child: const ColoredBox(color: Colors.black),
  );

  Widget _fullScreen(Rect rect) => Positioned.fromRect(
    rect: rect,
    child: IconButton.outlined(
      tooltip: 'Full screen',
      padding: EdgeInsets.zero,
      onPressed: widget.onFullScreen,
      icon: Icon(Icons.open_in_full, size: rect.width * .6, color: context.studio.accent),
    ),
  );

  Widget _hot(
    Rect rect,
    String name, {
    required VoidCallback onDown,
    required VoidCallback onUp,
    bool round = false,
    bool lit = false,
  }) => Positioned.fromRect(
    rect: rect,
    child: Held(
      tooltip: name,
      onDown: onDown,
      onUp: onUp,
      builder: (context, down) => _Spot(down: down || lit, round: round),
    ),
  );

  Widget _button(Rect rect, String name, int note) =>
      _hot(rect, name, onDown: () => _c.down(note), onUp: () => _c.up(note));

  Widget _named(Rect rect, String name) =>
      _button(rect, name, mpcButtons(_c.model).firstWhere((b) => b.$1 == name).$2);

  Widget _shiftKey(Rect rect, bool shift) =>
      _hot(rect, 'Shift', onDown: _c.toggleShift, onUp: () {}, lit: shift);

  Widget _bank(Rect rect, int i) => Positioned.fromRect(
    rect: rect,
    child: ValueListenableBuilder(
      valueListenable: _c.bank,
      builder: (context, bank, _) => Held(
        tooltip: 'Pad bank ${'ABCD'[i]}',
        onDown: () {
          _c.bank.value = i;
          _c.down(0x23 + i);
        },
        onUp: () => _c.up(0x23 + i),
        builder: (context, down) => _Spot(down: down || bank == i),
      ),
    ),
  );

  Widget _pad(Rect rect, int index) => _hot(
    rect,
    'Pad ${index + 1}',
    onDown: () => _c.padStart(index),
    onUp: () => _c.padEnd(index),
  );

  Widget _knob(Rect rect, MpcKnob knob) => Positioned.fromRect(
    rect: rect,
    child: Turned(
      tooltip: '${knob.label}: drag up or down, or scroll',
      onStart: () => _c.touch(knob),
      onTurn: (steps) => _c.turnBy(knob.cc, steps),
      onEnd: () => _c.release(knob),
      builder: (context, active) => _Spot(down: active, round: true),
    ),
  );

  Widget _wheel(Rect rect) => Positioned.fromRect(
    rect: rect,
    child: Turned(
      tooltip: 'Data wheel: drag or scroll, click to enter',
      onTurn: (steps) => _c.turnBy(dataWheelCc, steps),
      onTap: () {
        _c.down(dataWheelPress);
        _c.up(dataWheelPress);
      },
      builder: (context, active) => _Spot(down: active, round: true),
    ),
  );

  Widget _strip(Rect rect) => Positioned.fromRect(
    rect: rect,
    child: Tooltip(
      message: 'Touch strip',
      child: LayoutBuilder(
        builder: (context, bounds) {
          void move(double y) => _c.stripMove(1 - (y / bounds.maxHeight).clamp(0, 1));
          return MouseRegion(
            cursor: SystemMouseCursors.resizeUpDown,
            child: Listener(
              behavior: HitTestBehavior.opaque,
              onPointerDown: (event) {
                _c.stripStart();
                move(event.localPosition.dy);
              },
              onPointerMove: (event) => move(event.localPosition.dy),
              onPointerUp: (_) => _c.stripEnd(),
              onPointerCancel: (_) => _c.stripEnd(),
              child: const _Spot(down: false),
            ),
          );
        },
      ),
    ),
  );
}

/// The outline over a control of the picture.
class _Spot extends StatelessWidget {
  const _Spot({required this.down, this.round = false});

  final bool down, round;

  @override
  Widget build(BuildContext context) {
    final accent = context.studio.accent;
    return DecoratedBox(
      decoration: BoxDecoration(
        shape: round ? BoxShape.circle : BoxShape.rectangle,
        borderRadius: round ? null : BorderRadius.circular(5),
        color: down ? accent.withValues(alpha: .45) : null,
        border: Border.all(color: accent.withValues(alpha: down ? 1 : .6), width: 2),
        boxShadow: down ? [BoxShadow(color: accent, blurRadius: 14)] : null,
      ),
    );
  }
}
