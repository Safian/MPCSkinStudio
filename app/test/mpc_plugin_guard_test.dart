// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter_test/flutter_test.dart';
import 'package:tuiskindeck/mpc/mpc_plugin_guard.dart';

void main() {
  test('paths map to the plug-in entry they would change', () {
    expect(
      pluginEntries([
        '/media/card/VST2 Plugins/Synth/Synth.so',
        '/media/card/VST2 Plugins/Synth/Data/x.json',
        '/media/card/synths/Other',
        '/media/card/Synths',
        '/media/card/Samples/VST2 Plugins.wav',
        '/media/card/Samples/../VST2 Plugins/Third',
      ]),
      [
        '/media/card/VST2 Plugins/Synth',
        '/media/card/synths/Other',
        '/media/card/Synths',
        '/media/card/VST2 Plugins/Third',
      ],
    );
  });
}
