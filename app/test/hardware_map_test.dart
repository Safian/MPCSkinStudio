import 'package:flutter_test/flutter_test.dart';
import 'package:tuiskindeck/mpc/hardware_map.dart';

void main() {
  test('control surface messages', () {
    expect(mpcHardwareModel('MPC Key 61'), MpcHardwareModel.key61);
    expect(turn(0x10, -2), [0xB0, 0x10, 0x7F, 0xB0, 0x10, 0x7F]);
    expect(strip(1), [0xB0, 0x21, 0x7F, 0xB0, 0x22, 0x7F]);
    expect(mpcKnobs(MpcHardwareModel.xl).first.touchNote, 0x0E);
    expect(padNotes.toSet().length, 16);
  });

  test('buttons send the note of the model in hand', () {
    int? note(MpcHardwareModel model, String name) =>
        mpcButtons(model).where((b) => b.$1 == name).firstOrNull?.$2;
    expect(note(MpcHardwareModel.key61, 'Grid'), 0x75);
    expect(note(MpcHardwareModel.xl, 'Grid'), 0x33);
    // 0x2A is Touch FX on a Key 61, which has no Next Seq button.
    expect(note(MpcHardwareModel.key61, 'Next seq'), isNull);
    expect(note(MpcHardwareModel.key61, 'Touch FX'), 0x2A);
    expect(note(MpcHardwareModel.xl, 'Next seq'), 0x1F);
  });
}
