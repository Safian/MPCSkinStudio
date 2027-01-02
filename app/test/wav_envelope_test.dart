// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:tuiskindeck/core/wav_envelope.dart';

void main() {
  test('each column holds the lowest, highest and RMS value of its samples', () {
    final columns = WaveColumns.of(Float32List.fromList([0.5, -0.5, 1, 0, 0.25, 0.25]), 3);
    expect(columns.min, [-0.5, 0, 0.25]);
    expect(columns.max, [0.5, 1, 0.25]);
    expect(columns.rms[0], closeTo(0.5, 1e-6));
    expect(columns.rms[1], closeTo(0.70710678, 1e-6));
    expect(columns.rms[2], closeTo(0.25, 1e-6));
    expect(columns.processed(gain: 2, reversed: true).max, [0.5, 1, 1]);

    // More columns than samples: no gaps.
    expect(WaveColumns.of(Float32List.fromList([1, -1]), 4).max, [1, 1, -1, -1]);
  });
}
