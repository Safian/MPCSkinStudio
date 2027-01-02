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

  bool get _force => controls.model == MpcHardwareModel.force;

  /// A key's label and the name of its button; a model shows those it has.
  static const _modes = [
    ('Menu', 'Menu'),
    ('Main', 'Main'),
    ('Browse', 'Browse'),
    ('Program', 'Program edit'),
    ('Mixer', 'Mixer'),
  ];
  static const _forceModes = [
    ('Menu', 'Menu'),
    ('Load', 'Browse'),
    ('Matrix', 'Matrix'),
    ('Clip', 'Clip'),
    ('Mixer', 'Mixer'),
  ];

  List<(String, String)> get _modeKeys => _force ? _forceModes : _modes;

  /// The keys of [wanted] that the model has.
  List<Widget> _has(List<(String, String)> wanted, double height) {
    final notes = mpcNotes(controls.model);
    return [
      for (final (label, name) in wanted)
        if (notes[name] case final note?) _key(label, note, height),
    ];
  }

  /// A row of [keys], or nothing where the model has none of them.
  List<Widget> _maybeRow(double gap, List<Widget> keys) => [if (keys.isNotEmpty) _row(gap, keys)];

  Widget _upright(BuildContext context, bool shift, int bank) => Column(
    children: [
      SizedBox(height: 269, child: screen),
      const SizedBox(height: 5),
      Padding(
        padding: const EdgeInsets.symmetric(horizontal: 6),
        child: Column(
          children: _spaced(6, [
            _nav(context, named: true),
            if (_knobs > 4) ...[
              for (var from = 0; from + 8 <= _knobs; from += 8) _knobRow(from, from + 8, 44),
              _row(5, [..._cursor(40), _data(40)]),
            ] else ...[
              Row(
                mainAxisAlignment: MainAxisAlignment.spaceBetween,
                children: [..._columnKnobs(64), _data(84)],
              ),
              _row(5, _cursor(40)),
            ],
            _row(5, [_shiftKey(shift, 40), ..._has(_modeKeys, 40)]),
            ..._maybeRow(
              5,
              _has(
                _force
                    ? const [
                        ('Navig.', 'Navigate'),
                        ('Knobs', 'Knobs'),
                        ('Launch', 'Launch'),
                        ('Notes', 'Notes'),
                        ('Step', 'Step seq'),
                        ('Undo', 'Undo'),
                      ]
                    : const [
                        ('Sample', 'Sample edit'),
                        ('Grid', 'Grid'),
                        ('Mute', 'Track mute'),
                        ('Next seq', 'Next seq'),
                        ('Touch FX', 'Touch FX'),
                        ('Undo', 'Undo'),
                        ('Erase', 'Erase'),
                      ],
                40,
              ),
            ),
            Row(
              children: [
                Expanded(child: _pads(_force ? 29 : _padHeight, _force ? 3 : 5)),
                if (mpcPadBanks(controls.model) > 0) ...[
                  const SizedBox(width: 6),
                  SizedBox(
                    width: 48,
                    child: Column(
                      children: _spaced(5, [
                        for (var i = 0; i < 4; i++) _bankKey(i, bank, _padHeight),
                      ]),
                    ),
                  ),
                ],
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
            _pads(_force ? 27 : 55, _force ? 3 : 5),
            ..._maybeRow(4, [
              for (var i = 0; i < mpcPadBanks(controls.model); i++) _bankKey(i, bank, 34),
              ..._has(const [('Full', 'Full level'), ('16', '16 level')], 34),
            ]),
            ..._maybeRow(
              5,
              _has(
                _force
                    ? const [
                        ('Mute', 'Mute'),
                        ('Solo', 'Solo'),
                        ('Arm', 'Record arm'),
                        ('Stop clip', 'Clip stop'),
                      ]
                    : const [
                        ('Undo', 'Undo'),
                        ('Erase', 'Erase'),
                        ('Mute', 'Track mute'),
                        ('Next', 'Next seq'),
                        ('Touch FX', 'Touch FX'),
                      ],
                40,
              ),
            ),
            _transport(44),
            // Here there is room for the whole name.
            Text(
              deviceName,
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
              style: context.studio.caption,
            ),
          ]),
        ),
      ),
      const SizedBox(width: 8),
      SizedBox(
        width: 400,
        child: Column(
          children: _spaced(6, [
            SizedBox(height: 250, child: screen),
            _row(5, [_shiftKey(shift, 40), ..._has(_modeKeys, 40)]),
            ..._maybeRow(
              5,
              _has(
                _force
                    ? const [
                        ('Navig.', 'Navigate'),
                        ('Step', 'Step seq'),
                        ('Edit', 'Edit'),
                        ('Copy', 'Copy'),
                        ('Delete', 'Delete'),
                        ('Undo', 'Undo'),
                      ]
                    : const [
                        ('Sample', 'Sample edit'),
                        ('Grid', 'Grid'),
                        ('Q bank', 'Q-Link bank'),
                        ('Copy', 'Copy'),
                        ('Delete', 'Delete'),
                        ('TC', 'TC'),
                      ],
                40,
              ),
            ),
            _row(5, _cursor(40)),
          ]),
        ),
      ),
      const SizedBox(width: 8),
      SizedBox(
        width: 156,
        child: Column(
          children: _spaced(6, [
            if (_knobs > 4) ...[
              for (var from = 0; from + 4 <= _knobs; from += 4) _knobRow(from, from + 4, 36),
              Center(child: _data(_knobs >= 16 ? 76 : 112)),
            ] else ...[
              Wrap(spacing: 10, runSpacing: 10, children: _columnKnobs(70)),
              Center(child: _data(112)),
            ],
            ..._maybeRow(6, _has(const [('Repeat', 'Note repeat'), ('Metron.', 'Metronome')], 36)),
            _row(6, [
              ..._has(const [('Autom.', 'Automation')], 36),
              _key('Enter', dataWheelPress, 36),
            ]),
            _nav(context, named: false),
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

  /// Close, full screen and the rest, beside the picture so that nothing covers it.
  Widget _nav(BuildContext context, {required bool named}) {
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
        if (named) ...[
          Expanded(
            child: pill(
              Text(deviceName, maxLines: 1, overflow: TextOverflow.ellipsis, style: tokens.caption),
              null,
              deviceName,
            ),
          ),
          const SizedBox(width: 4),
        ],
        Tooltip(
          message: 'Full screen',
          child: pill(
            Icon(Icons.open_in_full, size: 18, color: tokens.accent),
            onFullScreen,
            'Full screen',
          ),
        ),
        const SizedBox(width: 4),
        pill(const Icon(Icons.more_horiz, size: 18), onMore, 'More controls'),
      ],
    );
  }

  int get _knobs => mpcKnobs(controls.model).length;

  double get _padHeight => _knobs > 8 ? 48 : 59;

  List<Widget> _columnKnobs(double size) {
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
    if (mpcCursor(controls.model) case final cursor?) ...[
      _key('Left', cursor.left, height, icon: Icons.arrow_back),
      _key('Up', cursor.up, height, icon: Icons.arrow_upward),
      _key('Down', cursor.down, height, icon: Icons.arrow_downward),
      _key('Right', cursor.right, height, icon: Icons.arrow_forward),
    ],
    _key('−', dataMinus, height),
    _key('+', dataPlus, height),
  ];

  Widget _key(String label, int note, double height, {IconData? icon}) => DeckKey(
    label: label,
    icon: icon,
    height: height,
    onDown: () => controls.down(note),
    onUp: () => controls.up(note),
  );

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
    for (final (name, note) in mpcTransport(controls.model))
      DeckKey(
        label: name == 'Tap tempo' ? 'TAP' : name,
        icon: _transportIcons[name]?.$1,
        color: _transportIcons[name]?.$2,
        height: height,
        onDown: () => controls.down(note),
        onUp: () => controls.up(note),
      ),
  ]);

  static const _transportIcons = <String, (IconData, Color?)>{
    'Play start': (Icons.skip_previous, null),
    'Play': (Icons.play_arrow, Color(0xff6fd39a)),
    'Stop': (Icons.stop, null),
    'Rec': (Icons.fiber_manual_record, Color(0xffff5d5d)),
    'Overdub': (Icons.radio_button_checked, Color(0xffff5d5d)),
  };

  Widget _pads(double height, double gap) {
    final side = _force ? 8 : 4;
    return Column(
      children: _spaced(gap, [
        // Pad 1 is bottom left.
        for (var row = side - 1; row >= 0; row--)
          _row(gap, [
            for (var column = 0; column < side; column++) _pad(row * side + column, height),
          ]),
      ]),
    );
  }

  Widget _pad(int index, double height) => Held(
    onDown: () => controls.padStart(index),
    onUp: () => controls.padEnd(index),
    builder: (context, down) {
      final tokens = context.studio;
      return Container(
        height: height,
        padding: EdgeInsets.all(_force ? 2 : 5),
        alignment: Alignment.bottomLeft,
        decoration: BoxDecoration(
          color: down ? tokens.accent : tokens.surface2,
          border: Border.all(color: down ? tokens.accent : tokens.borderStrong, width: 2),
          borderRadius: BorderRadius.circular(9),
        ),
        child: Text(
          '${index + 1}',
          style: tokens.caption.copyWith(
            fontSize: _force ? 9 : null,
            color: down ? tokens.surface0 : tokens.textMuted,
          ),
        ),
      );
    },
  );
}
