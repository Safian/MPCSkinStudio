// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';

import 'package:synthyboy_skin_studio/mpc/xl_frames.dart';

Uint8List plane(String fourcc, List<int> pixel) {
  final header = ascii.encode('800 1280 3200 $fourcc 0\n');
  final data = Uint8List(header.length + 1280 * 3200);
  data.setAll(0, header);
  // Raw (799 - 20, 10) corresponds to upright (10, 20).
  data.setAll(header.length + 10 * 3200 + 779 * 4, pixel);
  return data;
}

List<int> packet(List<int> host, List<int> overlay) {
  final body = gzip.encode([...host, ...overlay]);
  return [
    ...ascii.encode('${body.length} ${host.length} ${overlay.isEmpty ? 0 : 46} 50\n'),
    ...body,
  ];
}

void main() {
  test('uses the cached primary and composites each new GPU frame', () async {
    final primary = plane('XR24', [100, 80, 60, 0]);
    final first = plane('AR24', [50, 0, 0, 128]);
    final second = plane('AR24', [0, 20, 0, 128]);
    final bytes = Uint8List.fromList([
      ...packet(primary, first),
      ...ascii.encode('0 0 0 -1\n'),
      ...packet([], second),
      ...packet([], []),
    ]);
    final frames = XlFrames(
      Stream.fromIterable([
        Uint8List.sublistView(bytes, 0, 5),
        Uint8List.sublistView(bytes, 5, 510),
        Uint8List.sublistView(bytes, 510),
      ]),
    );
    addTearDown(frames.close);
    const offset = (20 * 1280 + 10) * 4;
    expect((await frames.next())!.pixels.sublist(offset, offset + 4), [100, 40, 30, 255]);
    expect(await frames.next(), isNull);
    expect((await frames.next())!.pixels.sublist(offset, offset + 4), [50, 60, 30, 255]);
    expect((await frames.next())!.pixels.sublist(offset, offset + 4), [100, 80, 60, 255]);
  });
}
