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
}
