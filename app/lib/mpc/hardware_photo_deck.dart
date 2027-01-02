import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

import '../studio_theme.dart';
import 'hardware_controls.dart';
import 'hardware_layouts.dart';
import 'hardware_map.dart';
import 'hardware_widgets.dart';

/// The controls of the desktop window: Akai's picture of the MPC with working buttons, pads
/// and knobs on it, and the screen large beside it or in the MPC's own display.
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
  /// Where the model has a large screen: that, or the screen in the MPC's own display.
  var _large = true;

  HardwareControls get _c => widget.controls;

  @override
  Widget build(BuildContext context) {
    final layout = deckLayout(_c.model);
    return ValueListenableBuilder(
      valueListenable: _c.shift,
      builder: (context, shift, _) => Stack(
        children: [
          Positioned.fill(
            child: Padding(
              padding: const EdgeInsets.all(12),
              child: FittedBox(child: _canvas(layout, shift)),
            ),
          ),
          Positioned(top: 8, right: 8, child: widget.menu),
        ],
      ),
    );
  }

  Widget _canvas(DeckLayout layout, bool shift) {
    final large = _large ? layout.large : null;
    final box = large?.device ?? layout.device;
    final units = layout.units;
    final k = math.min(box.width / units.width, box.height / units.height);
    final picture = Rect.fromCenter(
      center: box.center,
      width: units.width * k,
      height: units.height * k,
    );
    Rect at(Box b) =>
        Rect.fromLTWH(picture.left + b.$1 * k, picture.top + b.$2 * k, b.$3 * k, b.$4 * k);
    final display = at(layout.display);
    return SizedBox.fromSize(
      size: large?.canvas ?? layout.canvas,
      child: Stack(
        children: [
          Positioned.fromRect(
            rect: picture,
            child: Image.asset(layout.asset, fit: BoxFit.fill, filterQuality: FilterQuality.medium),
          ),
          if (large != null) Positioned.fromRect(rect: large.screen, child: widget.screen),
          if (large == null) ...[
            // Black into the bezel, where a photo's own screen smears past its edge.
            if (layout.bezel > 0)
              Positioned.fromRect(
                rect: display.inflate(layout.bezel * k),
                child: const ColoredBox(color: Colors.black),
              ),
            Positioned.fromRect(rect: display, child: widget.screen),
          ],
          if (layout.large != null) _switch(),
          // Beside the picture, so that it covers nothing of the MPC's screen.
          _fullScreen(layout.fullScreen),
          for (final (name, x, y, w, h) in layout.keys) _key(at((x, y, w, h)), name, shift),
          for (final (i, bank) in layout.banks.indexed) _bank(at(bank), i),
          ..._pads(layout, at),
          for (final (i, knob) in layout.knobs.indexed)
            if (knob != null) _knob(at(knob), mpcKnobs(_c.model)[i]),
          if (layout.wheel case final wheel?) _wheel(at(wheel)),
          if (layout.strip case final strip?) _strip(at(strip)),
          if (layout.fader case final fader?) _fader(at(fader)),
        ],
      ),
    );
  }

  Widget _switch() => Positioned(
    left: 24,
    top: 24,
    width: 252,
    height: 56,
    child: Tooltip(
      message: _large ? 'Show the screen in the MPC' : 'Show the screen large',
      child: OutlinedButton.icon(
        onPressed: () => setState(() => _large = !_large),
        icon: Icon(_large ? Icons.fit_screen : Icons.picture_in_picture_alt, size: 28),
        label: Text(
          _large ? 'In the MPC' : 'Large screen',
          maxLines: 1,
          style: const TextStyle(fontSize: 22),
        ),
      ),
    ),
  );

  List<Widget> _pads(DeckLayout layout, Rect Function(Box) at) {
    final corners = layout.pads;
    if (corners == null) return const [];
    final (first, last) = corners;
    final side = math.sqrt(mpcPads(_c.model).length).round();
    double step(double from, double to, int i) => from + (to - from) * i / (side - 1);
    return [
      for (var row = 0; row < side; row++)
        for (var column = 0; column < side; column++)
          _pad(
            at((step(first.$1, last.$1, column), step(first.$2, last.$2, row), first.$3, first.$4)),
            row * side + column,
          ),
    ];
  }

  Widget _key(Rect rect, String name, bool shift) {
    if (name == 'Shift') {
      return _hot(rect, 'Shift', onDown: _c.toggleShift, onUp: () {}, lit: shift);
    }
    final note = mpcNotes(_c.model)[name]!;
    return _hot(rect, name, onDown: () => _c.down(note), onUp: () => _c.up(note));
  }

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

  Widget _strip(Rect rect) => _slid(
    rect,
    'Touch strip',
    SystemMouseCursors.resizeUpDown,
    start: _c.stripStart,
    move: (at, size) => _c.stripMove(1 - (at.dy / size.height).clamp(0, 1)),
    end: _c.stripEnd,
  );

  Widget _fader(Rect rect) => _slid(
    rect,
    'Crossfader',
    SystemMouseCursors.resizeLeftRight,
    move: (at, size) => _c.crossfade((at.dx / size.width).clamp(0, 1)),
  );

  /// A control that follows where the pointer is on it.
  Widget _slid(
    Rect rect,
    String name,
    MouseCursor cursor, {
    required void Function(Offset at, Size size) move,
    VoidCallback? start,
    VoidCallback? end,
  }) => Positioned.fromRect(
    rect: rect,
    child: Tooltip(
      message: name,
      child: MouseRegion(
        cursor: cursor,
        child: Listener(
          behavior: HitTestBehavior.opaque,
          onPointerDown: (event) {
            start?.call();
            move(event.localPosition, rect.size);
          },
          onPointerMove: (event) => move(event.localPosition, rect.size),
          onPointerUp: (_) => end?.call(),
          onPointerCancel: (_) => end?.call(),
          child: const _Spot(down: false),
        ),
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
