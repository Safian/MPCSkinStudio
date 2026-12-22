// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:ui';

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/canvas.dart';

void main() {
  const size = Size(100, 40);

  test('meter clips follow the SDK direction (Up, Down, Left, Right, UpDown, LeftRight)', () {
    expect(const MeterClip(0.5, 'Up').getClip(size), const Rect.fromLTWH(0, 20, 100, 20));
    expect(const MeterClip(0.5, 'Down').getClip(size), const Rect.fromLTWH(0, 0, 100, 20));
    expect(const MeterClip(0.5, 'Right').getClip(size), const Rect.fromLTWH(0, 0, 50, 40));
    expect(const MeterClip(0.5, 'Left').getClip(size), const Rect.fromLTWH(50, 0, 50, 40));
    expect(const MeterClip(0.5, 'UpDown').getClip(size), const Rect.fromLTWH(0, 10, 100, 20));
    expect(const MeterClip(0.5, 'LeftRight').getClip(size), const Rect.fromLTWH(25, 0, 50, 40));
  });

  test('slider span clips grow from the minimum end; vertical tracks grow upward', () {
    expect(const SpanClip(0, 0.25, false).getClip(size), const Rect.fromLTRB(0, 0, 25, 40));
    expect(const SpanClip(0.5, 0.75, false).getClip(size), const Rect.fromLTRB(50, 0, 75, 40));
    expect(const SpanClip(0, 0.25, true).getClip(size), const Rect.fromLTRB(0, 30, 100, 40));
    expect(const SpanClip(0.5, 1.5, true).getClip(size), const Rect.fromLTRB(0, 0, 100, 20));
  });
}
