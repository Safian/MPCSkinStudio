/// Where each model's controls are on its picture, and how the picture and the MPC's screen share
/// the desktop window.
library;

import 'dart:ui';

import 'hardware_map.dart';

/// A button's place: its name in [mpcNotes] (or `Shift`) and its rectangle.
typedef ButtonPlace = (String, double, double, double, double);

/// A place on the picture.
typedef Box = (double, double, double, double);

/// The screen large beside or above the MPC.
class LargeLayout {
  const LargeLayout({required this.canvas, required this.screen, required this.device});
  final Size canvas;
  final Rect screen;

  /// What the picture is fitted into.
  final Rect device;
}

class DeckLayout {
  const DeckLayout({
    required this.asset,
    required this.units,
    required this.display,
    required this.canvas,
    required this.device,
    required this.fullScreen,
    this.large,
    this.bezel = 0,
    this.keys = const [],
    this.pads,
    this.banks = const [],
    this.knobs = const [],
    this.wheel,
    this.strip,
    this.fader,
  });

  final String asset;

  /// The picture's size in the units its places are given in.
  final Size units;

  /// The lit area of the display.
  final Box display;

  /// The window with the screen in the MPC, and what the picture is fitted into on it.
  final Size canvas;
  final Rect device;

  /// Where the full screen button is on [canvas].
  final Rect fullScreen;

  /// The large screen, which the window opens with; null where there is none.
  final LargeLayout? large;

  /// Black painted around the display, in units, where the photo's own screen smears past it.
  final double bezel;

  final List<ButtonPlace> keys;

  /// The bottom left and the top right pad.
  final (Box, Box)? pads;

  /// Pad banks A to D.
  final List<Box> banks;

  /// In the order of [mpcKnobs]; null for one the picture does not show.
  final List<Box?> knobs;

  final Box? wheel, strip, fader;
}

Box _square(double x, double y, double r) => (x - r, y - r, 2 * r, 2 * r);

List<ButtonPlace> _line(List<String> names, List<double> x, double y, double w, double h) => [
  for (final (i, name) in names.indexed) (name, x[i], y, w, h),
];

const _transportOrder = ['Rec', 'Overdub', 'Stop', 'Play', 'Play start'];

/// One column of four knobs; [mpcKnobs] starts at the bottom one.
List<Box> _column(double x, List<double> topToBottom, double r) =>
    [for (final y in topToBottom) _square(x, y, r)].reversed.toList();

/// The large screen above a wide MPC.
const _above = LargeLayout(
  canvas: Size(1680, 1050),
  screen: Rect.fromLTWH(376, 20, 928, 580),
  device: Rect.fromLTWH(24, 620, 1632, 410),
);

/// The large screen beside a tall MPC.
const _beside = LargeLayout(
  canvas: Size(1680, 1050),
  screen: Rect.fromLTWH(24, 200, 1040, 650),
  device: Rect.fromLTWH(1088, 24, 568, 1002),
);

DeckLayout _standard({
  required String asset,
  required Size units,
  required Box display,
  required LargeLayout large,
  List<ButtonPlace> keys = const [],
  (Box, Box)? pads,
  List<Box> banks = const [],
  List<Box?> knobs = const [],
  Box? wheel,
  Box? strip,
  Box? fader,
}) => DeckLayout(
  asset: asset,
  units: units,
  display: display,
  canvas: const Size(1680, 1050),
  device: const Rect.fromLTWH(24, 96, 1632, 930),
  fullScreen: const Rect.fromLTWH(292, 24, 56, 56),
  large: large,
  keys: keys,
  pads: pads,
  banks: banks,
  knobs: knobs,
  wheel: wheel,
  strip: strip,
  fader: fader,
);

const _photos = 'assets/devices/photos';
const _deck = 'assets/devices/deck';

DeckLayout deckLayout(MpcHardwareModel model) => switch (model) {
  MpcHardwareModel.key61 => _key61(),
  MpcHardwareModel.xl => _xl(),
  MpcHardwareModel.one => _one(),
  MpcHardwareModel.onePlus => _onePlus(),
  MpcHardwareModel.live => _live(),
  MpcHardwareModel.live2 => _live2(),
  MpcHardwareModel.live3 => _live3(),
  MpcHardwareModel.x => _x(),
  MpcHardwareModel.key37 => _key37(),
  MpcHardwareModel.force => _force(),
};

DeckLayout _key61() => DeckLayout(
  asset: '$_photos/mpc_key_61.png',
  units: const Size(1560, 484),
  display: (666, 51.4, 236, 148),
  bezel: 4,
  canvas: const Size(1920, 700),
  device: const Rect.fromLTWH(40, 96, 1840, 571),
  fullScreen: const Rect.fromLTWH(292, 24, 56, 56),
  large: const LargeLayout(
    canvas: Size(1920, 1180),
    screen: Rect.fromLTWH(512, 12, 896, 560),
    device: Rect.fromLTWH(40, 596, 1840, 571),
  ),
  keys: [
    ('Tap tempo', 50, 137, 34, 16),
    ('Metronome', 90, 137, 34, 16),
    ('Note repeat', 229, 193, 34, 16),
    ('Full level', 554, 43, 33, 15),
    ('16 level', 594, 43, 33, 15),
    ('Erase', 554, 72, 33, 15),
    ('Copy', 594, 72, 33, 15),
    ('Shift', 555, 165, 32, 15),
    ('Menu', 595, 165, 32, 15),
    ('Browse', 555, 193, 32, 15),
    ('Main', 595, 193, 32, 15),
    ('Q-Link bank', 1028, 58, 33, 15),
    ('−', 1006, 171, 32, 15),
    ('+', 1046, 171, 32, 15),
    ..._line(
      ['Program edit', 'Grid', 'Mixer', 'Track mute', 'Automation'],
      [1115, 1156, 1196, 1236, 1276],
      45,
      32,
      15,
    ),
    ..._line(['Sample edit', 'TC', 'Undo', 'Shift'], [1156, 1196, 1236, 1276], 73, 32, 15),
    ..._line(_transportOrder, [1112, 1152, 1192, 1232, 1272], 186, 32, 22),
  ],
  pads: ((357, 177, 40, 39), (497, 36, 40, 39)),
  banks: [(183, 44, 33, 15), (223, 44, 33, 15), (183, 72, 33, 15), (223, 72, 33, 15)],
  knobs: [
    for (final y in const <double>[177.0, 131, 82, 34]) (938, y, 40, 40),
  ],
  wheel: (1013, 96, 66, 66),
  strip: (282, 33, 34, 182),
);

DeckLayout _xl() => DeckLayout(
  asset: '$_photos/mpc_xl.png',
  units: const Size(654, 574),
  display: (197, 20, 259.5, 162.5),
  bezel: 4,
  canvas: const Size(1128, 990),
  device: const Rect.fromLTWH(0, 0, 1128, 990),
  fullScreen: const Rect.fromLTWH(820, 40, 56, 56),
  keys: [
    ('Browse', 163, 396, 22, 13),
    ('Sample edit', 84, 462, 22, 13),
    ('Track mute', 137, 462, 22, 13),
    ('Mixer', 137, 480, 22, 13),
    ('Program edit', 163, 480, 22, 13),
    ('Full level', 202, 345, 22, 13),
    ('16 level', 202, 362, 22, 13),
    ('Next seq', 202, 396, 22, 13),
    ('Shift', 202, 429, 22, 13),
    ('Erase', 202, 464, 22, 13),
    ('Note repeat', 202, 481, 22, 13),
    ('Tap tempo', 431, 345, 22, 13),
    ('Menu', 431, 379, 22, 13),
    ('Main', 431, 396, 22, 13),
    ('Shift', 431, 429, 22, 13),
    ('Copy', 472, 345, 22, 13),
    ('Automation', 498, 345, 22, 13),
    ('Undo', 523, 345, 22, 13),
    ('Enter', 520, 410, 17, 12),
    ('Metronome', 471, 430, 22, 13),
    ('TC', 497, 430, 22, 13),
    ('−', 569, 388, 18, 12),
    ('+', 592, 388, 18, 12),
    ('↑', 581, 408, 17, 12),
    ('←', 569, 421, 12, 15),
    ('→', 597, 421, 12, 15),
    ('↓', 581, 436, 17, 12),
    ..._line(['Rec'], [471], 485, 25, 17),
    ..._line(['Overdub', 'Stop', 'Play', 'Play start'], [500, 530, 560, 590], 485, 25, 17),
  ],
  pads: ((244, 465, 38, 38), (374, 337, 38, 38)),
  banks: [for (var i = 0; i < 4; i++) (84 + 26.4 * i, 378, 22, 14)],
  // The seventeenth knob is not outlined.
  knobs: [for (var i = 0; i < 16; i++) (24 + i * 38.6, 261, 28, 28), null],
  wheel: (567, 333, 50, 50),
  strip: (36, 345, 40, 148),
);

/// The panel the MPC One and One+ share, [dx] and [dy] apart on their two pictures.
DeckLayout _onePanel({
  required String asset,
  required Size units,
  required Box display,
  required List<double> knobY,
  required double knobX,
  required (Box, Box) pads,
  required List<Box> banks,
  required Box qlink,
  required List<Box> left,
  required List<double> columns,
  required List<double> rows,
  required Box wheel,
  required List<Box> data,
}) {
  final [main, menu, shift, actions, transport] = rows;
  const w = 48.0, h = 22.0;
  return _standard(
    asset: asset,
    units: units,
    display: display,
    large: _beside,
    keys: [
      ('Q-Link bank', qlink.$1, qlink.$2, qlink.$3, qlink.$4),
      for (final (i, name) in const [
        'Full level',
        '16 level',
        'Copy',
        'Erase',
        'Note repeat',
      ].indexed)
        (name, left[i].$1, left[i].$2, left[i].$3, left[i].$4),
      ..._line(['Main', 'Browse', 'Mixer', 'Track mute', 'Next seq'], columns, main, w, h),
      ('Menu', columns[0], menu, w, h),
      ('Tap tempo', columns[4], menu, w, h),
      ('Shift', columns[0], shift, w, h),
      ('Undo', columns[4], shift, w, h),
      ('−', data[0].$1, data[0].$2, data[0].$3, data[0].$4),
      ('+', data[1].$1, data[1].$2, data[1].$3, data[1].$4),
      ..._line(
        ['Step seq', 'TC', 'Sampler', 'Sample edit', 'Program edit'],
        columns,
        actions,
        w,
        36,
      ),
      ..._line(_transportOrder, columns, transport, w, 37),
    ],
    pads: pads,
    banks: banks,
    knobs: _column(knobX, knobY, 35),
    wheel: wheel,
  );
}

DeckLayout _onePlus() => _onePanel(
  asset: '$_photos/mpc_one_plus.png',
  units: const Size(1000, 1015),
  display: (27.5, 101.5, 631, 392),
  knobX: 737,
  knobY: [130, 240, 350, 462],
  qlink: (871, 240, 46, 20),
  banks: [(830, 390, 50, 22), (911, 390, 48, 22), (830, 460, 50, 22), (911, 460, 48, 22)],
  left: [
    (44, 541, 48, 20),
    (44, 623, 48, 20),
    (44, 705, 48, 20),
    (43, 818, 50, 38),
    (43, 922, 50, 36),
  ],
  pads: ((135, 867, 90, 90), (461, 540, 90, 90)),
  columns: [589, 670, 751, 832, 913],
  rows: [539, 621, 701, 816, 920],
  wheel: (722, 610, 106, 106),
  data: [(716, 750, 40, 21), (796, 750, 41, 21)],
);

DeckLayout _one() => _onePanel(
  asset: '$_deck/mpc_one.png',
  units: const Size(1000, 1026),
  display: (37.4, 117.5, 618.6, 383.5),
  knobX: 737,
  knobY: [147, 257, 366, 475],
  qlink: (869, 255, 48, 22),
  banks: [(830, 404, 48, 22), (909, 404, 48, 22), (830, 472, 48, 22), (909, 472, 48, 22)],
  left: [
    (55, 551, 45, 22),
    (55, 630, 45, 22),
    (55, 711, 45, 22),
    (55, 820, 46, 40),
    (55, 921, 46, 40),
  ],
  pads: ((142, 868, 90, 90), (462, 550, 90, 90)),
  columns: [590, 669, 749, 829, 909],
  rows: [550, 630, 710, 821, 922],
  wheel: (722, 622, 100, 100),
  data: [(714, 757, 40, 22), (793, 757, 40, 22)],
);

DeckLayout _live() => _standard(
  asset: '$_deck/mpc_live.png',
  units: const Size(1000, 544),
  display: (446.8, 139.7, 415.4, 259),
  large: _above,
  keys: [
    ('Q-Link bank', 899, 58, 35, 22),
    ..._line(['Note repeat', 'Full level', '16 level', 'Erase'], [79, 169, 259, 349], 96, 36, 22),
    ..._line(
      ['Shift', 'Menu', 'Main', 'Undo', 'Copy', '+'],
      [478, 543, 636, 682, 728, 793],
      416,
      38,
      28,
    ),
    ..._line(
      ['Tap tempo', ..._transportOrder, '−'],
      [478, 543, 589, 636, 682, 728, 793],
      459,
      38,
      30,
    ),
  ],
  pads: ((59, 412, 75, 75), (330, 143, 75, 75)),
  banks: [
    for (final x in const <double>[79.0, 169, 259, 349]) (x, 58, 36, 22),
  ],
  knobs: _column(915, [148, 220, 292, 366], 30),
  wheel: (870, 415, 90, 90),
);

DeckLayout _live2() => _standard(
  asset: '$_deck/mpc_live_2.png',
  units: const Size(1000, 617),
  display: (446, 96.4, 424.8, 266),
  large: _above,
  keys: [
    ('Q-Link bank', 906, 43, 42, 22),
    ('Undo', 316, 44, 38, 21),
    ('Copy', 364, 44, 38, 21),
    ..._line(
      ['Note repeat', 'Full level', '16 level', 'Erase', 'Step seq', 'TC'],
      [107, 155, 203, 250, 316, 364],
      83,
      37,
      21,
    ),
    ..._line(
      ['Shift', 'Menu', 'Main', 'Mixer', 'Track mute', 'Next seq', '+'],
      [477, 544, 593, 640, 688, 735, 803],
      410,
      38,
      30,
    ),
    ..._line(
      ['Tap tempo', ..._transportOrder, '−'],
      [477, 544, 593, 640, 688, 735, 803],
      457,
      38,
      30,
    ),
  ],
  pads: ((45, 409, 77, 76), (325, 132, 77, 76)),
  banks: [
    for (final x in const <double>[106.0, 154, 202, 249]) (x, 44, 38, 21),
  ],
  knobs: _column(930, [137, 212, 286, 361], 26),
  wheel: (894, 422, 76, 76),
);

DeckLayout _live3() => _standard(
  asset: '$_deck/mpc_live_3.png',
  units: const Size(1000, 600),
  display: (485.3, 119.2, 397.4, 251.3),
  large: _above,
  keys: [
    ('Set', 99, 40, 21, 16),
    for (final (i, x) in const [
      155.5, 200, 246, 292, 344, 390, 436, 483, //
      534, 581, 627, 673, 725, 771, 817, 865,
    ].indexed)
      ('Step ${i + 1}', x - 14, 40, 28, 17),
    ('Previous', 901, 40, 29, 17),
    ('Next', 939, 40, 29, 17),
    ..._line(
      [
        'Note repeat', 'Full level', '16 level', 'Erase', //
        'Copy', 'Notes', 'TC', 'Undo', 'Browse', 'Save', 'Sample edit', 'Track mute',
      ],
      [135, 181, 228, 272, 516, 562, 609, 654, 706, 753, 800, 846],
      73,
      38,
      24,
    ),
    ('Q-Link bank', 919, 77, 31, 19),
    ('Strip mode', 36, 454, 40, 22),
    ..._line(
      ['Menu', 'Main', 'Shift', 'Sounds', 'Program edit', 'Arrange', 'Mixer'],
      [497, 544, 605, 653, 700, 747, 795],
      389,
      40,
      23,
    ),
    ..._line(
      ['Tap tempo', 'Loop', 'Step back', 'Step forward', 'Locate', 'Bar back', 'Bar forward'],
      [497, 544, 605, 653, 700, 747, 795],
      426,
      40,
      18,
    ),
    ..._line(
      ['Mic', 'Rec to arrange', ..._transportOrder],
      [497, 544, 605, 653, 700, 747, 795],
      451,
      40,
      23,
    ),
    ('+', 845, 427, 32, 17),
    ('−', 845, 452, 32, 17),
  ],
  pads: ((135, 374, 73, 73), (388, 122, 73, 73)),
  banks: [
    for (final x in const <double>[325.0, 371, 418, 464]) (x, 73, 38, 24),
  ],
  knobs: _column(940, [148, 218, 288, 358], 28),
  wheel: (907, 410, 76, 76),
  strip: (36, 137, 42, 290),
);

DeckLayout _x() => _standard(
  asset: '$_deck/mpc_x.png',
  units: const Size(1000, 859),
  display: (261, 25, 474, 302.3),
  large: _beside,
  keys: [
    ..._line(
      ['Full level', '16 level', 'Track mute', 'Next seq'],
      [50, 102, 153, 204],
      252,
      24,
      13,
    ),
    ..._line(
      ['Program edit', 'Sample edit', 'Pad mixer', 'Mixer'],
      [50, 102, 153, 204],
      297,
      24,
      13,
    ),
    ..._line(
      ['Q-Link project', 'Q-Link program', 'Q-Link pad scene', 'Q-Link pad param', 'Q-Link screen'],
      [50, 90, 127, 165, 204],
      342,
      24,
      13,
    ),
    ('Record arm', 767, 295, 24, 13),
    ('Automation', 807, 295, 24, 13),
    ('Mute', 767, 339, 24, 15),
    ('Solo', 808, 339, 24, 15),
    ..._line(
      ['Menu', 'Browse', 'Step seq', 'Sampler', 'XY FX', 'Pad perform'],
      [353, 405, 458, 510, 563, 615],
      393,
      28,
      20,
    ),
    ..._line(['Erase', 'Undo', 'Copy'], [721, 772, 823], 392, 28, 20),
    ('F-key', 724, 449, 23, 13),
    ('Tap tempo', 724, 485, 23, 13),
    ('Main', 722, 546, 27, 22),
    ('Note repeat', 722, 601, 28, 21),
    ('Shift', 797, 599, 27, 14),
    ..._line(['Keypad 1', 'Keypad 2', 'Keypad 3'], [768, 798, 828], 449, 23, 13),
    ..._line(['Keypad 4', 'Keypad 5', 'Keypad 6'], [768, 798, 828], 485, 23, 13),
    ..._line(['Keypad 7', 'Keypad 8', 'Keypad 9'], [768, 798, 828], 520, 23, 13),
    ..._line(['Keypad ±', 'Keypad 0', 'Enter'], [768, 798, 828], 555, 23, 13),
    ('−', 875, 490, 22, 12),
    ('+', 919, 490, 22, 12),
    ('↑', 890, 563, 38, 14),
    ('←', 872, 573, 18, 35),
    ('→', 929, 573, 18, 35),
    ('↓', 890, 603, 38, 16),
    ('Enter', 895, 581, 28, 18),
    ..._line(
      ['Step back', 'Step forward', 'Locate', 'Bar back', 'Bar forward'],
      [722, 769, 815, 861, 908],
      651,
      40,
      24,
    ),
    ..._line(_transportOrder, [722, 769, 815, 861, 908], 699, 40, 32),
  ],
  pads: ((353, 669, 62, 62), (583, 438, 62, 62)),
  banks: [
    for (final x in const <double>[50.0, 102, 153, 204]) (x, 207, 24, 13),
  ],
  // Four columns, each numbered from the bottom.
  knobs: [
    for (final x in const <double>[67.0, 132, 197, 262])
      for (final y in const <double>[715.0, 624, 535, 445]) _square(x, y, 22),
  ],
  wheel: (871, 399, 76, 76),
);

DeckLayout _key37() => _standard(
  asset: '$_photos/mpc_key_37.png',
  units: const Size(1000, 526),
  display: (427.6, 33.3, 294, 184.6),
  large: _above,
  keys: [
    ('Octave down', 34, 69, 23, 11),
    ('Octave up', 96, 69, 23, 11),
    ('Track mute', 147, 56, 23, 11),
    ('Copy', 148, 89, 23, 11),
    ('Full level', 148, 122, 23, 11),
    ('16 level', 149, 155, 23, 11),
    ('Erase', 149, 189, 24, 18),
    ('Note repeat', 149, 229, 24, 18),
    ('Q-Link bank', 794, 48, 22, 12),
    ('Undo', 793, 81, 24, 12),
    ('Automation', 792, 115, 24, 11),
    ('TC', 792, 148, 23, 11),
    ('−', 846, 149, 18, 10),
    ('+', 895, 149, 18, 10),
    ('Browse', 947, 49, 22, 11),
    ('Save', 946, 83, 22, 11),
    ('Sample edit', 946, 116, 22, 11),
    ('Shift', 945, 148, 23, 11),
    ..._line(['Arp', 'Latch', 'Metronome'], [790, 828, 866], 182, 24, 19),
    ('Keyboard', 904, 182, 22, 19),
    ('Tap tempo', 944, 182, 23, 19),
    ..._line(
      ['Sounds', 'Menu', 'Main', 'Program edit', 'Grid', 'Mixer'],
      [451, 496, 539, 584, 627, 671],
      237,
      23,
      11,
    ),
    ..._line(_transportOrder, [791, 828, 866, 905, 942], 231, 23, 18),
  ],
  pads: ((204, 207, 42, 42), (356, 53, 42, 42)),
  banks: [
    for (final x in const <double>[212.0, 264, 316, 367]) (x, 19, 23, 11),
  ],
  knobs: [
    for (final (x, y) in const <(double, double)>[(750, 205), (751, 153), (752, 100), (753, 47)])
      _square(x, y, 16),
  ],
  wheel: (856, 75, 54, 54),
);

DeckLayout _force() => _standard(
  asset: '$_deck/force.png',
  units: const Size(1000, 1079),
  display: (249, 78.7, 491, 304.5),
  large: _beside,
  keys: [
    ('Menu', 169, 80, 58, 36),
    ..._line(['Play', 'Stop', 'Rec'], [36, 102, 169], 158, 58, 36),
    ..._line(['Undo', 'Browse', 'Save'], [36, 102, 169], 206, 58, 36),
    ..._line(['Matrix', 'Clip', 'Mixer'], [36, 102, 169], 254, 58, 36),
    ('Navigate', 36, 302, 58, 36),
    ('Shift', 36, 348, 58, 36),
    ('↑', 142, 302, 46, 40),
    ('←', 104, 318, 32, 50),
    ('→', 194, 318, 32, 50),
    ('↓', 142, 348, 46, 40),
    ('−', 795, 205, 58, 36),
    ('+', 862, 205, 58, 36),
    ('Assign A', 795, 254, 58, 36),
    ('Assign B', 862, 254, 58, 36),
    ('Knobs', 44, 507, 66, 40),
    for (final (name, y, h) in const <(String, double, double)>[
      ('Launch', 568.0, 40.0),
      ('Notes', 618, 40),
      ('Step seq', 668, 40),
      ('Select', 718, 26),
      ('Edit', 746, 25),
      ('Copy', 773, 26),
      ('Delete', 806, 24),
      ('Arp', 838, 30),
      ('Tap tempo', 878, 30),
      ('Mute', 916, 28),
      ('Solo', 945, 27),
      ('Record arm', 973, 26),
      ('Clip stop', 1002, 24),
    ])
      (name, 44.0, y, 66.0, h),
    for (var i = 0; i < 8; i++) ('Launch ${i + 1}', 875, 568.0 + 50 * i, 68, 38),
    ('Master', 875, 968, 68, 28),
    ('Stop all', 875, 1003, 68, 24),
    for (var i = 0; i < 8; i++) ('Track select ${i + 1}', 135 + 90.7 * i, 967, 82, 27),
    for (var i = 0; i < 8; i++) ('Track assign ${i + 1}', 135 + 90.7 * i, 1004, 82, 22),
  ],
  pads: ((135, 917, 82, 41), (770, 568, 82, 41)),
  knobs: [
    for (final x in const <double>[176.0, 266, 357, 447, 538, 628, 719, 810]) _square(x, 525, 27),
  ],
  wheel: _square(857, 122, 40),
  fader: (785, 338, 150, 50),
);
