/// The MIDI messages of an MPC's control surface, as MPC software reads them
/// (Akai's control-surface MIDI maps for MPC Key 61 and MPC XL).
library;

enum MpcHardwareModel { key61, xl }

MpcHardwareModel? mpcHardwareModel(String? name) => switch (name?.toLowerCase()) {
  'mpc key 61' => MpcHardwareModel.key61,
  'mpc xl' => MpcHardwareModel.xl,
  _ => null,
};

/// Buttons: note on channel 1.
List<int> buttonDown(int note) => [0x90, note, 0x7F];
List<int> buttonUp(int note) => [0x90, note, 0x00];

/// Pads: notes on channel 10.
List<int> padDown(int note, [int velocity = 100]) => [0x99, note, velocity.clamp(1, 127)];
List<int> padUp(int note) => [0x89, note, 0x00];

/// A knob or the data wheel turned by [steps], one message a step as the knob itself sends them.
List<int> turn(int cc, int steps) => [
  for (var i = 0; i < steps.abs(); i++) ...[0xB0, cc, steps > 0 ? 0x01 : 0x7F],
];

/// The touch strip at [position] from 0 to 1: 14 bits, high half first.
List<int> strip(double position) {
  final value = (position.clamp(0, 1) * 0x3FFF).round();
  return [0xB0, 0x21, value >> 7, 0xB0, 0x22, value & 0x7F];
}

const dataWheelCc = 0x64;
const dataWheelPress = 0x6F;
const shiftNote = 0x31;

/// Pads 1 to 16; pad 1 is bottom left.
const padNotes = [
  0x25, 0x24, 0x2A, 0x52, 0x28, 0x26, 0x2E, 0x2C, //
  0x30, 0x2F, 0x2D, 0x2B, 0x31, 0x37, 0x33, 0x35,
];

class MpcKnob {
  const MpcKnob(this.label, this.cc, this.touchNote);
  final String label;
  final int cc, touchNote;
}

List<MpcKnob> mpcKnobs(MpcHardwareModel model) => switch (model) {
  // One column, which MPC software numbers from the bottom.
  MpcHardwareModel.key61 => [for (var i = 0; i < 4; i++) MpcKnob('Q${4 - i}', 0x10 + i, 0x54 + i)],
  MpcHardwareModel.xl => [
    for (var i = 0; i < 16; i++) MpcKnob('Q${i + 1}', 0x10 + i, 0x0E + i),
    const MpcKnob('Q17', 0x65, 0x42),
  ],
};

const transport = <(String, int)>[
  ('Play start', 0x53),
  ('Play', 0x52),
  ('Stop', 0x51),
  ('Rec', 0x49),
  ('Overdub', 0x50),
  ('Tap tempo', 0x35),
];

const cursorUp = (key61: 0x38, xl: 0x4C);
const cursorDown = (key61: 0x39, xl: 0x4D);
const cursorLeft = (key61: 0x41, xl: 0x4E);
const cursorRight = (key61: 0x42, xl: 0x4F);

/// The buttons beside the screen, by what MPC software does with them.
List<(String, int)> mpcButtons(MpcHardwareModel model) {
  final xl = model == MpcHardwareModel.xl;
  return [
    ('Menu', 0x7B),
    ('Main', 0x34),
    ('Browse', xl ? 0x29 : 0x79 /* Key 61: Sounds */),
    ('Program edit', xl ? 0x0C : 0x02),
    ('Mixer', xl ? 0x21 : 0x74),
    ('Sample edit', xl ? 0x2B : 0x06),
    ('Grid', xl ? 0x33 : 0x75),
    ('Track mute', xl ? 0x3A : 0x2B),
    // The Key 61 has no Next Seq button: 0x2A is its Touch FX.
    xl ? ('Next seq', 0x1F) : ('Touch FX', 0x2A),
    ('Q-Link bank', 0x00),
    ('Note repeat', 0x0B),
    ('Full level', 0x27),
    ('16 level', 0x28),
    ('Undo', 0x43),
    ('Copy', 0x7A),
    ('Delete', 0x7C),
    ('Erase', 0x09),
    ('Metronome', xl ? 0x3D : 0x70),
    ('TC', xl ? 0x2D : 0x0C),
    ('Automation', 0x4B),
  ];
}
