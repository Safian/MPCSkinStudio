// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/midi_cc_map.dart';

void main() {
  group('MidiCcBinding', () {
    test('encodes normalized values with clamping and channel encoding', () {
      const ch1 = MidiCcBinding(parameterId: 10, channel: 1, cc: 74);
      expect(ch1.encodeNormalized(0.0), [0xB0, 74, 0]);
      expect(ch1.encodeNormalized(0.5), [0xB0, 74, 64]);
      expect(ch1.encodeNormalized(1.0), [0xB0, 74, 127]);
      expect(ch1.encodeNormalized(-0.4), [0xB0, 74, 0]);
      expect(ch1.encodeNormalized(1.8), [0xB0, 74, 127]);
      expect(ch1.encodeHex(64), 'B0 4A 40');

      const ch16 = MidiCcBinding(parameterId: 11, channel: 16, cc: 7);
      expect(ch16.encodeValue(100), [0xBF, 7, 100]);
      expect(ch16.encodeHex(100), 'BF 07 64');
    });
  });

  group('MidiCcMap', () {
    test('supports immutable add/remove and JSON round-trip', () {
      const initial = MidiCcMap({});
      final added = initial
          .withBinding(const MidiCcBinding(parameterId: 42, channel: 2, cc: 71, label: 'Reso'))
          .withBinding(const MidiCcBinding(parameterId: 7, channel: 1, cc: 74, label: 'Cutoff'));
      expect(added.length, 2);
      expect(added.bindingFor(42)?.cc, 71);

      final parsed = MidiCcMap.fromJsonString(added.toJsonString());
      expect(parsed.length, 2);
      expect(parsed.bindingFor(42)?.channel, 2);
      expect(parsed.bindingFor(42)?.label, 'Reso');
      expect(parsed.bindingFor(7)?.cc, 74);

      final removed = parsed.withoutBinding(42);
      expect(removed.length, 1);
      expect(removed.bindingFor(42), isNull);
    });

    test('synthyBoyStarterPreset maps matching parameters without duplicating CCs', () {
      final preset = MidiCcMap.synthyBoyStarterPreset([
        {'index': 100, 'name': 'Filter 1 Cutoff'},
        {'index': 101, 'name': 'Filter 1 Resonance'},
        {'index': 102, 'name': 'Env 1 Attack'},
        {'index': 103, 'name': 'Master Volume'},
        {'index': 104, 'name': 'Unrelated Control'},
      ]);
      expect(preset.length, 4);
      expect(preset.bindingFor(100)?.cc, 74);
      expect(preset.bindingFor(101)?.cc, 71);
      expect(preset.bindingFor(102)?.cc, 73);
      expect(preset.bindingFor(103)?.cc, 7);
      expect(preset.bindingFor(104), isNull);
    });
  });

  group('LiveControlConfig', () {
    test('round-trips transport, tab sync, custom port, and CC map', () {
      final config = LiveControlConfig(
        transport: LiveControlTransport.midi,
        syncTabsToMpc: false,
        customMidiPort: 'hw:1,0',
        midiCcMap: const MidiCcMap({}).withBinding(
          const MidiCcBinding(parameterId: 5, channel: 3, cc: 20, label: 'Macro 1'),
        ),
      );
      final restored = LiveControlConfig.fromJsonString(config.toJsonString());
      expect(restored.transport, LiveControlTransport.midi);
      expect(restored.syncTabsToMpc, isFalse);
      expect(restored.customMidiPort, 'hw:1,0');
      expect(restored.midiCcMap.bindingFor(5)?.cc, 20);
      expect(LiveControlTransport.parse('touch'), LiveControlTransport.touch);
      expect(LiveControlTransport.parse('unknown'), LiveControlTransport.auto);
    });
  });
}
