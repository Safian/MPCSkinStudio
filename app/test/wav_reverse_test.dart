// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:tuiskindeck/core/wav_processor.dart';

Uint8List _wav(List<int> samples, {List<int>? loop}) {
  final out = BytesBuilder();
  void text(String value) => out.add(value.codeUnits);
  void u32(int value) => out.add((ByteData(4)..setUint32(0, value, Endian.little)).buffer.asUint8List());
  void u16(int value) => out.add((ByteData(2)..setUint16(0, value, Endian.little)).buffer.asUint8List());
  text('RIFF');
  u32(4 + 24 + 8 + samples.length * 2 + (loop == null ? 0 : 68));
  text('WAVE');
  text('fmt ');
  u32(16);
  u16(1);
  u16(1);
  u32(44100);
  u32(88200);
  u16(2);
  u16(16);
  text('data');
  u32(samples.length * 2);
  for (final sample in samples) {
    u16(sample & 0xffff);
  }
  if (loop != null) {
    text('smpl');
    u32(60);
    for (var i = 0; i < 9; i++) {
      u32(i == 7 ? 1 : 0);
    }
    for (final value in [0, 0, loop[0], loop[1], 0, 0]) {
      u32(value);
    }
  }
  return out.toBytes();
}

List<int> _samples(WavFile wav) {
  final data = wav.findChunk('data')!.data;
  final view = ByteData.sublistView(data);
  return [for (var i = 0; i < data.length; i += 2) view.getInt16(i, Endian.little)];
}

void main() {
  test('reverse keeps every sample value and moves the loop with its audio', () {
    const samples = [-32768, 32767, 12345, -7, 1];
    final result = processWavBytes(_wav(samples, loop: [1, 2]), const [ReverseOp()]);
    final wav = WavFile.parse(result.bytes);
    expect(result.modified, isTrue);
    expect(_samples(wav), samples.reversed.toList());
    final smpl = ByteData.sublistView(wav.findChunk('smpl')!.data);
    expect([smpl.getUint32(44, Endian.little), smpl.getUint32(48, Endian.little)], [2, 3]);

    final back = processWavBytes(result.bytes, const [ReverseOp()]);
    expect(_samples(WavFile.parse(back.bytes)), samples);
  });
}
