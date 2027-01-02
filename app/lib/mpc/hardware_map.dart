/// The MIDI messages of an MPC's control surface, as MPC software reads them
/// (Akai's control-surface MIDI maps, one for each model).
library;

enum MpcHardwareModel { key61, xl, one, onePlus, live, live2, live3, x, key37, force }

MpcHardwareModel? mpcHardwareModel(String? name) => switch (name?.toLowerCase()) {
  'mpc key 61' => MpcHardwareModel.key61,
  'mpc xl' => MpcHardwareModel.xl,
  'mpc one' => MpcHardwareModel.one,
  'mpc one+' => MpcHardwareModel.onePlus,
  'mpc live' => MpcHardwareModel.live,
  'mpc live ii' => MpcHardwareModel.live2,
  'mpc live iii' => MpcHardwareModel.live3,
  'mpc x' || 'mpc x se' => MpcHardwareModel.x,
  'mpc key 37' => MpcHardwareModel.key37,
  'force' => MpcHardwareModel.force,
  _ => null,
};

/// Whether the app's controls were tried on this model; on the others they follow Akai's maps
/// and pictures only.
bool mpcHardwareTried(MpcHardwareModel model) =>
    model == MpcHardwareModel.key61 || model == MpcHardwareModel.xl;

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

/// Force's crossfader at [position], from 0 at A to 1 at B.
List<int> crossfader(double position) => [0xB0, 0x20, (position.clamp(0, 1) * 127).round()];

const dataWheelCc = 0x64;
const dataWheelPress = 0x6F;
const dataMinus = 0x37;
const dataPlus = 0x36;
const shiftNote = 0x31;

/// The note that says the touch strip is touched, or null without a strip.
int? mpcStripNote(MpcHardwareModel model) => switch (model) {
  MpcHardwareModel.xl || MpcHardwareModel.live3 => 0x41,
  MpcHardwareModel.key61 => 0x4E,
  _ => null,
};

/// Pads 1 to 16; pad 1 is bottom left.
const padNotes = [
  0x25, 0x24, 0x2A, 0x52, 0x28, 0x26, 0x2E, 0x2C, //
  0x30, 0x2F, 0x2D, 0x2B, 0x31, 0x37, 0x33, 0x35,
];

/// Force's 64 pads, row by row from the bottom left.
final forcePadNotes = List<int>.unmodifiable([for (var i = 0; i < 64; i++) 0x36 + i]);

List<int> mpcPads(MpcHardwareModel model) =>
    model == MpcHardwareModel.force ? forcePadNotes : padNotes;

/// How many pad banks the model's buttons choose between.
int mpcPadBanks(MpcHardwareModel model) => model == MpcHardwareModel.force ? 0 : 4;

class MpcKnob {
  const MpcKnob(this.label, this.cc, this.touchNote);
  final String label;
  final int cc, touchNote;
}

List<MpcKnob> mpcKnobs(MpcHardwareModel model) => switch (model) {
  MpcHardwareModel.xl => [
    for (var i = 0; i < 16; i++) MpcKnob('Q${i + 1}', 0x10 + i, 0x0E + i),
    const MpcKnob('Q17', 0x65, 0x42),
  ],
  MpcHardwareModel.x => [for (var i = 0; i < 16; i++) MpcKnob('Q${i + 1}', 0x10 + i, 0x54 + i)],
  MpcHardwareModel.force => [for (var i = 0; i < 8; i++) MpcKnob('Q${i + 1}', 0x10 + i, 0x53 + i)],
  // One column, which MPC software numbers from the bottom.
  _ => [for (var i = 0; i < 4; i++) MpcKnob('Q${4 - i}', 0x10 + i, 0x54 + i)],
};

const _transport = <(String, int)>[
  ('Play start', 0x53),
  ('Play', 0x52),
  ('Stop', 0x51),
  ('Rec', 0x49),
  ('Overdub', 0x50),
  ('Tap tempo', 0x35),
];

/// The transport buttons the model has.
List<(String, int)> mpcTransport(MpcHardwareModel model) => model == MpcHardwareModel.force
    ? const [('Play', 0x52), ('Stop', 0x51), ('Rec', 0x49), ('Tap tempo', 0x35)]
    : _transport;

/// The cursor buttons, or null where the model has none.
({int up, int down, int left, int right})? mpcCursor(MpcHardwareModel model) => switch (model) {
  MpcHardwareModel.key61 || MpcHardwareModel.x => (up: 0x38, down: 0x39, left: 0x41, right: 0x42),
  MpcHardwareModel.xl => (up: 0x4C, down: 0x4D, left: 0x4E, right: 0x4F),
  MpcHardwareModel.force => (up: 0x70, down: 0x71, left: 0x72, right: 0x73),
  _ => null,
};

/// The buttons of the model besides transport, cursor, data and Shift, by what MPC software does
/// with them.
List<(String, int)> mpcButtons(MpcHardwareModel model) => switch (model) {
  MpcHardwareModel.key61 => const [
    ('Menu', 0x7B),
    ('Main', 0x34),
    ('Browse', 0x79), // Sounds
    ('Program edit', 0x02),
    ('Mixer', 0x74),
    ('Sample edit', 0x06),
    ('Grid', 0x75),
    ('Track mute', 0x2B),
    ('Touch FX', 0x2A), // No Next Seq button on this model.
    ('Q-Link bank', 0x00),
    ('Note repeat', 0x0B),
    ('Full level', 0x27),
    ('16 level', 0x28),
    ('Undo', 0x43),
    ('Copy', 0x7A),
    ('Delete', 0x7C),
    ('Erase', 0x09),
    ('Metronome', 0x70),
    ('TC', 0x0C),
    ('Automation', 0x4B),
  ],
  MpcHardwareModel.xl => const [
    ('Menu', 0x7B),
    ('Main', 0x34),
    ('Browse', 0x29),
    ('Program edit', 0x0C),
    ('Mixer', 0x21),
    ('Sample edit', 0x2B),
    ('Grid', 0x33),
    ('Track mute', 0x3A),
    ('Next seq', 0x1F),
    ('Q-Link bank', 0x00),
    ('Note repeat', 0x0B),
    ('Full level', 0x27),
    ('16 level', 0x28),
    ('Undo', 0x43),
    ('Copy', 0x7A),
    ('Delete', 0x7C),
    ('Erase', 0x09),
    ('Metronome', 0x3D),
    ('TC', 0x2D),
    ('Automation', 0x4B),
  ],
  MpcHardwareModel.one || MpcHardwareModel.onePlus => const [
    ('Menu', 0x7B),
    ('Main', 0x34),
    ('Browse', 0x32),
    ('Mixer', 0x74), // Track Mix
    ('Track mute', 0x2B),
    ('Next seq', 0x2A),
    ('Step seq', 0x29),
    ('TC', 0x0C),
    ('Sampler', 0x7D),
    ('Sample edit', 0x06),
    ('Program edit', 0x02),
    ('Q-Link bank', 0x00),
    ('Full level', 0x27),
    ('16 level', 0x28),
    ('Copy', 0x7A),
    ('Erase', 0x09),
    ('Note repeat', 0x0B),
    ('Undo', 0x43),
  ],
  MpcHardwareModel.live => const [
    ('Menu', 0x7B),
    ('Main', 0x34),
    ('Undo', 0x43),
    ('Copy', 0x7A),
    ('Q-Link bank', 0x00),
    ('Note repeat', 0x0B),
    ('Full level', 0x27),
    ('16 level', 0x28),
    ('Erase', 0x09),
  ],
  MpcHardwareModel.live2 => const [
    ('Menu', 0x7B),
    ('Main', 0x34),
    ('Mixer', 0x74),
    ('Track mute', 0x4C), // Mute
    ('Next seq', 0x2A),
    ('Step seq', 0x29),
    ('TC', 0x7D),
    ('Undo', 0x43),
    ('Copy', 0x7A),
    ('Q-Link bank', 0x00),
    ('Note repeat', 0x0B),
    ('Full level', 0x27),
    ('16 level', 0x28),
    ('Erase', 0x09),
  ],
  MpcHardwareModel.live3 => [
    ('Menu', 0x7B),
    ('Main', 0x34),
    ('Sounds', 0x79),
    ('Program edit', 0x02), // Edit
    ('Arrange', 0x70),
    ('Mixer', 0x21),
    ('Browse', 0x29), // Load
    ('Save', 0x32),
    ('Sample edit', 0x06),
    ('Track mute', 0x2C),
    ('Notes', 0x72),
    ('TC', 0x2D),
    ('Undo', 0x43),
    ('Copy', 0x7A),
    ('Note repeat', 0x0B),
    ('Full level', 0x27),
    ('16 level', 0x28),
    ('Erase', 0x09),
    ('Q-Link bank', 0x00),
    ('Set', 0x0A),
    ('Previous', 0x6D),
    ('Next', 0x6C),
    ('Loop', 0x4A),
    ('Step back', 0x44),
    ('Step forward', 0x45),
    ('Locate', 0x46),
    ('Bar back', 0x47),
    ('Bar forward', 0x48),
    ('Mic', 0x22),
    ('Rec to arrange', 0x20),
    ('Strip mode', 0x04),
    for (var i = 0; i < 16; i++) ('Step ${i + 1}', 0x5C + i),
  ],
  MpcHardwareModel.x => const [
    ('Menu', 0x7B),
    ('Browse', 0x32),
    ('Step seq', 0x29),
    ('Sampler', 0x7D),
    ('XY FX', 0x7E),
    ('Pad perform', 0x7F),
    ('Main', 0x34),
    ('Program edit', 0x02),
    ('Sample edit', 0x06),
    ('Pad mixer', 0x73),
    ('Mixer', 0x74), // Channel mixer
    ('Track mute', 0x2B),
    ('Next seq', 0x2A),
    ('Full level', 0x27),
    ('16 level', 0x28),
    ('Q-Link project', 0x3B),
    ('Q-Link program', 0x3C),
    ('Q-Link pad scene', 0x3D),
    ('Q-Link pad param', 0x3E),
    ('Q-Link screen', 0x3F),
    ('Record arm', 0x4A),
    ('Automation', 0x4B),
    ('Mute', 0x4C),
    ('Solo', 0x4D),
    ('Erase', 0x09),
    ('Undo', 0x43),
    ('Copy', 0x7A),
    ('F-key', 0x4E),
    ('Note repeat', 0x0B),
    ('Step back', 0x44),
    ('Step forward', 0x45),
    ('Locate', 0x46),
    ('Bar back', 0x47),
    ('Bar forward', 0x48),
    ('Keypad 1', 0x64),
    ('Keypad 2', 0x65),
    ('Keypad 3', 0x66),
    ('Keypad 4', 0x67),
    ('Keypad 5', 0x68),
    ('Keypad 6', 0x69),
    ('Keypad 7', 0x6A),
    ('Keypad 8', 0x6B),
    ('Keypad 9', 0x6C),
    ('Keypad 0', 0x6D),
    ('Keypad ±', 0x6E),
  ],
  MpcHardwareModel.key37 => const [
    ('Menu', 0x7B),
    ('Main', 0x34),
    ('Sounds', 0x79),
    ('Program edit', 0x02), // Edit
    ('Grid', 0x75),
    ('Mixer', 0x74),
    ('Browse', 0x32), // Load
    ('Save', 0x2A),
    ('Sample edit', 0x06),
    ('Track mute', 0x2B),
    ('Q-Link bank', 0x00),
    ('Undo', 0x43),
    ('Automation', 0x4B),
    ('TC', 0x0C),
    ('Arp', 0x76),
    ('Latch', 0x77),
    ('Metronome', 0x70),
    ('Keyboard', 0x78),
    ('Octave down', 0x07),
    ('Octave up', 0x0A),
    ('Copy', 0x7A),
    ('Full level', 0x27),
    ('16 level', 0x28),
    ('Erase', 0x09),
    ('Note repeat', 0x0B),
  ],
  MpcHardwareModel.force => [
    ('Menu', 0x02),
    ('Browse', 0x23), // Load
    ('Save', 0x24),
    ('Matrix', 0x03),
    ('Clip', 0x09),
    ('Mixer', 0x0B),
    ('Navigate', 0x00),
    ('Knobs', 0x01),
    ('Undo', 0x43),
    ('Assign A', 0x7B),
    ('Assign B', 0x7C),
    ('Launch', 0x74),
    ('Notes', 0x04),
    ('Step seq', 0x75),
    ('Select', 0x34),
    ('Edit', 0x25),
    ('Copy', 0x7A),
    ('Delete', 0x26), // Erase
    ('Arp', 0x76),
    ('Mute', 0x5B),
    ('Solo', 0x5C),
    ('Record arm', 0x5D),
    ('Clip stop', 0x5E),
    ('Master', 0x05),
    ('Stop all', 0x5F),
    for (var i = 0; i < 8; i++) ('Launch ${i + 1}', 0x38 + i),
    for (var i = 0; i < 8; i++) ('Track select ${i + 1}', 0x60 + i),
    for (var i = 0; i < 8; i++) ('Track assign ${i + 1}', 0x29 + i),
  ],
};

/// The note of every button of the model but Shift and the pad banks, by name.
Map<String, int> mpcNotes(MpcHardwareModel model) {
  final cursor = mpcCursor(model);
  return {
    for (final (name, note) in mpcButtons(model)) name: note,
    for (final (name, note) in mpcTransport(model)) name: note,
    'Enter': dataWheelPress,
    '−': dataMinus,
    '+': dataPlus,
    if (cursor != null) ...{'↑': cursor.up, '↓': cursor.down, '←': cursor.left, '→': cursor.right},
  };
}
