// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:ui';

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/geometry.dart';

void main() {
  const a = Rect.fromLTWH(3, 5, 20, 10);
  const b = Rect.fromLTWH(42, 34, 12, 20);
  const c = Rect.fromLTWH(90, 15, 10, 30);

  test('GPU geometry clamps to runtime-declared bounds, size and permissions', () {
    final view = {
      'rect': [20, 30, 40, 30],
      'placement': {
        'move': true,
        'resize': true,
        'bounds': [0, 0, 100, 100],
        'minSize': [20, 20],
      },
    };
    expect(
      gpuDragRect(view, const Offset(300, -300), resize: false),
      const Rect.fromLTWH(60, 0, 40, 30),
    );
    expect(
      gpuDragRect(view, const Offset(-300, -300), resize: true),
      const Rect.fromLTWH(20, 30, 20, 20),
    );
    expect(
      gpuDragRect(view, const Offset(300, 300), resize: true),
      const Rect.fromLTWH(20, 30, 80, 70),
    );
    final fixedMove = {
      ...view,
      'placement': {...view['placement'] as Map<String, dynamic>, 'move': false},
    };
    expect(gpuDragRect(fixedMove, const Offset(30, 30), resize: false), nodeRect(view));
  });

  test('drag moves the selection by the exact offset as one group', () {
    final moved = moveRects({'a': a, 'b': b}, const Offset(10, 10));
    expect(moved['a']!.topLeft, const Offset(13, 15));
    expect(moved['b']!.topLeft - moved['a']!.topLeft, b.topLeft - a.topLeft);
  });

  test('resize clamps minimum dimensions', () {
    final result = resizeRect(a, const Offset(-100, -100));
    expect(result.width, 1);
    expect(result.height, 1);
    expect(result.topLeft, a.topLeft);
  });

  test('align and distribute preserve sizes', () {
    final aligned = alignRects({'a': a, 'b': b}, AlignEdge.right);
    expect(aligned['a']!.right, aligned['b']!.right);
    expect(aligned['a']!.size, a.size);
    final spread = distributeRects({'a': a, 'b': b, 'c': c}, horizontal: true);
    expect(
      spread['b']!.left - spread['a']!.right,
      closeTo(spread['c']!.left - spread['b']!.right, 0.0001),
    );
    expect(spread['a']!.left, a.left);
    expect(spread['c']!.right, c.right);
  });

  test('integer geometry and local coordinates', () {
    expect(integerRect(const Rect.fromLTWH(1.3, 2.8, 0.1, 4.7)), [1, 3, 1, 5]);
    expect(
      nodeRect({
        'rect': [100, 100, 10, 10],
        'localRect': [5, 6, 10, 10],
      }).topLeft,
      const Offset(5, 6),
    );
  });
}
