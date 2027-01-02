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

  test('every model is known by name and names each button once', () {
    for (final name in const [
      'MPC Key 61', 'MPC XL', 'MPC One', 'MPC One+', 'MPC Live', 'MPC Live II', //
      'MPC Live III', 'MPC X', 'MPC X SE', 'MPC Key 37', 'Force',
    ]) {
      expect(mpcHardwareModel(name), isNotNull, reason: name);
    }
    for (final model in MpcHardwareModel.values) {
      final names = [for (final (name, _) in mpcButtons(model)) name];
      expect(names.toSet().length, names.length, reason: model.name);
    }
    expect(mpcPads(MpcHardwareModel.force), hasLength(64));
    expect(crossfader(1), [0xB0, 0x20, 127]);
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
