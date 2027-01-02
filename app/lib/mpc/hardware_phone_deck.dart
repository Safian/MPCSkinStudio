import 'package:material_ui/material_ui.dart';

import '../studio_theme.dart';
import 'hardware_controls.dart';
import 'hardware_map.dart';
import 'hardware_widgets.dart';

/// The phone's screen with the MPC's controls: everything used often is visible at once, upright
/// and sideways. Both layouts are drawn at a fixed size and scaled to the phone.
class PhoneDeck extends StatelessWidget {
  const PhoneDeck({
    super.key,
    required this.controls,
    required this.screen,
    required this.deviceName,
    required this.onClose,
    required this.onFullScreen,
    required this.onMore,
  });

  final HardwareControls controls;
  final Widget screen;
  final String deviceName;
  final VoidCallback onClose, onFullScreen;

  /// Opens what has no place on the page.
  final VoidCallback onMore;

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, bounds) {
      final sideways = bounds.maxWidth > bounds.maxHeight;
      return Center(
        child: FittedBox(
          child: SizedBox(
            width: sideways ? 820 : 430,
            height: sideways ? 398 : 848,
            child: ValueListenableBuilder(
              valueListenable: controls.shift,
              builder: (context, shift, _) => ValueListenableBuilder(
                valueListenable: controls.bank,
                builder: (context, bank, _) =>
                    sideways ? _sideways(context, shift, bank) : _upright(context, shift, bank),
              ),
            ),
          ),
        ),
      );
    },
  );

  bool get _xl => controls.model == MpcHardwareModel.xl;

  Widget _upright(BuildContext context, bool shift, int bank) => Column(
    children: [
      SizedBox(height: 269, child: _screen(context)),
      const SizedBox(height: 5),
      Padding(
        padding: const EdgeInsets.symmetric(horizontal: 6),
        child: Column(
          children: _spaced(6, [
            _nav(context),
            if (_xl) ...[
              _knobRow(0, 8, 44),
              _knobRow(8, 16, 44),
              _row(5, [..._cursor(40), _data(40)]),
            ] else ...[
              Row(
                mainAxisAlignment: MainAxisAlignment.spaceBetween,
                children: [..._key61Knobs(64), _data(84)],
              ),
              _row(5, _cursor(40)),
            ],
            _row(5, [
              _shiftKey(shift, 40),
              for (final (label, name) in const [
                ('Menu', 'Menu'),
                ('Main', 'Main'),
                ('Browse', 'Browse'),
                ('Program', 'Program edit'),
                ('Mixer', 'Mixer'),
              ])
                _named(label, name, 40),
            ]),
            _row(5, [
              for (final (label, name) in [
                ('Sample', 'Sample edit'),
                ('Grid', 'Grid'),
                ('Mute', 'Track mute'),
                _xl ? ('Next seq', 'Next seq') : ('Touch FX', 'Touch FX'),
                ('Undo', 'Undo'),
                ('Erase', 'Erase'),
              ])
                _named(label, name, 40),
            ]),
            Row(
              children: [
                Expanded(child: _pads(_xl ? 48 : 59, 5)),
                const SizedBox(width: 6),
                SizedBox(
                  width: 48,
                  child: Column(
                    children: _spaced(5, [
                      for (var i = 0; i < 4; i++) _bankKey(i, bank, _xl ? 48 : 59),
                    ]),
                  ),
                ),
              ],
            ),
            _transport(48),
          ]),
        ),
      ),
    ],
  );

  Widget _sideways(BuildContext context, bool shift, int bank) => Row(
    crossAxisAlignment: CrossAxisAlignment.start,
    children: [
      SizedBox(
        width: 248,
        child: Column(
          children: _spaced(6, [
            _pads(57, 5),
            _row(4, [
              for (var i = 0; i < 4; i++) _bankKey(i, bank, 34),
              _named('Full', 'Full level', 34),
              _named('16', '16 level', 34),
            ]),
            _row(5, [
              for (final (label, name) in [
                ('Undo', 'Undo'),
                ('Erase', 'Erase'),
                ('Mute', 'Track mute'),
                _xl ? ('Next', 'Next seq') : ('Touch FX', 'Touch FX'),
              ])
                _named(label, name, 40),
            ]),
            _transport(44),
          ]),
        ),
      ),
      const SizedBox(width: 8),
      SizedBox(
        width: 400,
        child: Column(
          children: _spaced(6, [
            SizedBox(height: 250, child: _screen(context)),
            _row(5, [
              _shiftKey(shift, 40),
              for (final (label, name) in const [
                ('Menu', 'Menu'),
                ('Main', 'Main'),
                ('Browse', 'Browse'),
                ('Program', 'Program edit'),
                ('Mixer', 'Mixer'),
              ])
                _named(label, name, 40),
            ]),
            _row(5, [
              for (final (label, name) in const [
                ('Sample', 'Sample edit'),
                ('Grid', 'Grid'),
                ('Q bank', 'Q-Link bank'),
                ('Copy', 'Copy'),
                ('Delete', 'Delete'),
                ('TC', 'TC'),
              ])
                _named(label, name, 40),
            ]),
            _row(5, _cursor(40)),
          ]),
        ),
      ),
      const SizedBox(width: 8),
      SizedBox(
        width: 156,
        child: Column(
          children: _spaced(6, [
            if (_xl) ...[
              for (var row = 0; row < 4; row++) _knobRow(row * 4, row * 4 + 4, 36),
              Center(child: _data(76)),
            ] else ...[
              Wrap(spacing: 10, runSpacing: 10, children: _key61Knobs(70)),
              Center(child: _data(112)),
            ],
            _row(6, [_named('Repeat', 'Note repeat', 36), _named('Metron.', 'Metronome', 36)]),
            _row(6, [_named('Autom.', 'Automation', 36), _key('Enter', dataWheelPress, 36)]),
            _nav(context),
          ]),
        ),
      ),
    ],
  );

  static List<Widget> _spaced(double gap, List<Widget> children) => [
    for (final (i, child) in children.indexed) ...[
      if (i > 0) SizedBox(width: gap, height: gap),
      child,
    ],
  ];

  Widget _row(double gap, List<Widget> children) =>
      Row(children: _spaced(gap, [for (final child in children) Expanded(child: child)]));

  Widget _screen(BuildContext context) => Stack(
    fit: StackFit.expand,
    children: [
      screen,
      Positioned(
        right: 4,
        bottom: 4,
        child: IconButton(
          tooltip: 'Full screen',
          onPressed: onFullScreen,
          style: IconButton.styleFrom(
            backgroundColor: const Color(0xcc000000),
            side: BorderSide(color: context.studio.accent),
            shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(12)),
            minimumSize: const Size.square(44),
          ),
          icon: Icon(Icons.open_in_full, color: context.studio.accent),
        ),
      ),
    ],
  );

  Widget _nav(BuildContext context) {
    final tokens = context.studio;
    Widget pill(Widget child, VoidCallback? onTap, String name) => Semantics(
      button: onTap != null,
      label: name,
      child: InkWell(
        onTap: onTap,
        borderRadius: BorderRadius.circular(18),
        child: Container(
          height: 34,
          padding: const EdgeInsets.symmetric(horizontal: 12),
          alignment: Alignment.center,
          decoration: BoxDecoration(
            border: Border.all(color: tokens.borderSubtle),
            borderRadius: BorderRadius.circular(18),
          ),
          child: child,
        ),
      ),
    );
    return Row(
      mainAxisAlignment: MainAxisAlignment.spaceBetween,
      children: [
        pill(const Icon(Icons.close, size: 18), onClose, 'Close the controls'),
        const SizedBox(width: 4),
        Flexible(
          child: pill(
            Text(deviceName, maxLines: 1, overflow: TextOverflow.ellipsis, style: tokens.caption),
            null,
            deviceName,
          ),
        ),
        const SizedBox(width: 4),
        pill(const Icon(Icons.more_horiz, size: 18), onMore, 'More controls'),
      ],
    );
  }

  List<Widget> _key61Knobs(double size) {
    final knobs = mpcKnobs(controls.model);
    // The list runs from the top knob, Q4, down to Q1.
    return [for (final knob in knobs.reversed) _knob(knob, size)];
  }

  Widget _knobRow(int from, int to, double size) => Row(
    mainAxisAlignment: MainAxisAlignment.spaceBetween,
    children: [for (final knob in mpcKnobs(controls.model).sublist(from, to)) _knob(knob, size)],
  );

  Widget _knob(MpcKnob knob, double size) => DeckKnob(
    label: knob.label,
    size: size,
    onStart: () => controls.touch(knob),
    onTurn: (steps) => controls.turnBy(knob.cc, steps),
    onEnd: () => controls.release(knob),
  );

  Widget _data(double size) => DeckKnob(
    label: 'DATA',
    size: size,
    onTurn: (steps) => controls.turnBy(dataWheelCc, steps),
    onTap: () {
      controls.down(dataWheelPress);
      controls.up(dataWheelPress);
    },
  );

  List<Widget> _cursor(double height) => [
    _key('Left', _xl ? cursorLeft.xl : cursorLeft.key61, height, icon: Icons.arrow_back),
    _key('Up', _xl ? cursorUp.xl : cursorUp.key61, height, icon: Icons.arrow_upward),
    _key('Down', _xl ? cursorDown.xl : cursorDown.key61, height, icon: Icons.arrow_downward),
    _key('Right', _xl ? cursorRight.xl : cursorRight.key61, height, icon: Icons.arrow_forward),
    _key('−', 0x37, height),
    _key('+', 0x36, height),
  ];

  Widget _key(String label, int note, double height, {IconData? icon}) => DeckKey(
    label: label,
    icon: icon,
    height: height,
    onDown: () => controls.down(note),
    onUp: () => controls.up(note),
  );

  Widget _named(String label, String name, double height) =>
      _key(label, mpcButtons(controls.model).firstWhere((b) => b.$1 == name).$2, height);

  Widget _shiftKey(bool shift, double height) => DeckKey(
    label: 'Shift',
    height: height,
    selected: shift,
    onDown: controls.toggleShift,
    onUp: () {},
  );

  Widget _bankKey(int i, int bank, double height) => DeckKey(
    label: 'ABCD'[i],
    height: height,
    selected: bank == i,
    onDown: () {
      controls.bank.value = i;
      controls.down(0x23 + i);
    },
    onUp: () => controls.up(0x23 + i),
  );

  Widget _transport(double height) => _row(5, [
    for (final (name, icon, color) in const [
      ('Play start', Icons.skip_previous, null),
      ('Play', Icons.play_arrow, Color(0xff6fd39a)),
      ('Stop', Icons.stop, null),
      ('Rec', Icons.fiber_manual_record, Color(0xffff5d5d)),
      ('Overdub', Icons.radio_button_checked, Color(0xffff5d5d)),
      ('Tap tempo', null, null),
    ])
      DeckKey(
        label: icon == null ? 'TAP' : name,
        icon: icon,
        color: color,
        height: height,
        onDown: () => controls.down(transport.firstWhere((t) => t.$1 == name).$2),
        onUp: () => controls.up(transport.firstWhere((t) => t.$1 == name).$2),
      ),
  ]);

  Widget _pads(double height, double gap) => Column(
    children: _spaced(gap, [
      // Pad 1 is bottom left.
      for (final row in [3, 2, 1, 0])
        _row(gap, [for (var column = 0; column < 4; column++) _pad(row * 4 + column, height)]),
    ]),
  );

  Widget _pad(int index, double height) => Held(
    onDown: () => controls.padStart(index),
    onUp: () => controls.padEnd(index),
    builder: (context, down) {
      final tokens = context.studio;
      return Container(
        height: height,
        padding: const EdgeInsets.all(5),
        alignment: Alignment.bottomLeft,
        decoration: BoxDecoration(
          color: down ? tokens.accent : tokens.surface2,
          border: Border.all(color: down ? tokens.accent : tokens.borderStrong, width: 2),
          borderRadius: BorderRadius.circular(9),
        ),
        child: Text(
          '${index + 1}',
          style: tokens.caption.copyWith(color: down ? tokens.surface0 : tokens.textMuted),
        ),
      );
    },
  );
}
