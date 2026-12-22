// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/lossless_json.dart';
import 'package:synthyboy_skin_studio/core/skin_kit.dart';

void main() {
  test('nested arrays preserve escaped keys, duplicate members and number tokens', () {
    const input = r'{"\u0061":[[1.00,-0,2e+2],{"b":"\u0041"}],"a":[]}';
    final output = dumps(parseLossless(input));
    expect(output.replaceAll(RegExp(r'\s+'), ''), input);
    expect(() => loads(input), throwsA(isA<CoreError>()));
  });

  test('unfinished objects and arrays are rejected', () {
    for (final input in ['{', '{"a":1', '{"a":[[]}', '[1,]', '{"a":true}x']) {
      expect(() => parseLossless(input), throwsA(isA<CoreError>()), reason: input);
    }
  });

  test('custom radio names avoid existing names without changing the caller set', () {
    final kit = SdkKit.parse(File('assets/sdk_widgets.json').readAsStringSync());
    final used = {'Pad', 'Pad 3'};
    final entries = kit.sdkEntries('button-radio', [0, 0, 10, 10], used, 'Pad');
    expect(
      [for (final e in entries) get(get(e, 'componentData'), 'name')],
      ['Pad 2', 'Pad 4', 'Pad 5', 'Pad 6'],
    );
    expect(used, {'Pad', 'Pad 3'});
  });
}
