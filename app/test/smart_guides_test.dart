// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:ui';

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/canvas/smart_guides.dart';

void main() {
  const artboard = Rect.fromLTWH(0, 0, 800, 600);

  test('edge snap aligns to peer edge and reports pixel gap', () {
    const peer = Rect.fromLTWH(100, 120, 60, 30);
    final result = computeSmartGuides(
      proposed: const {'a': Rect.fromLTWH(103, 50, 40, 20)},
      peerRects: const [peer],
      artboard: artboard,
    );

    expect(result.snapped['a'], const Rect.fromLTWH(100, 50, 40, 20));
    expect(result.guides, hasLength(1));
    final guide = result.guides.single;
    expect(guide.vertical, isTrue);
    expect(guide.position, 100);
    expect(guide.start, 50);
    expect(guide.end, 150);
    expect(guide.distanceLabel, '50px');
  });

  test('center snap aligns moving center to peer center', () {
    const peer = Rect.fromLTWH(100, 150, 40, 20); // center (120, 160)
    final result = computeSmartGuides(
      proposed: const {'a': Rect.fromLTWH(112, 50, 20, 20)}, // center (122, 60)
      peerRects: const [peer],
      artboard: artboard,
    );

    expect(result.snapped['a'], const Rect.fromLTWH(110, 50, 20, 20));
    expect(result.guides, hasLength(1));
    final guide = result.guides.single;
    expect(guide.vertical, isTrue);
    expect(guide.position, 120);
    expect(guide.start, 50);
    expect(guide.end, 170);
    expect(guide.distanceLabel, '80px');
  });

  test('artboard center snap aligns both axes to artboard center', () {
    final result = computeSmartGuides(
      proposed: const {'a': Rect.fromLTWH(388, 287, 20, 20)},
      peerRects: const [],
      artboard: artboard,
    );

    expect(result.snapped['a'], const Rect.fromLTWH(390, 290, 20, 20));
    expect(result.guides, hasLength(2));
    final vGuide = result.guides.firstWhere((g) => g.vertical);
    final hGuide = result.guides.firstWhere((g) => !g.vertical);
    expect(vGuide.position, 400);
    expect(vGuide.start, 0);
    expect(vGuide.end, 600);
    expect(vGuide.distanceLabel, isNull);
    expect(hGuide.position, 300);
    expect(hGuide.start, 0);
    expect(hGuide.end, 800);
    expect(hGuide.distanceLabel, isNull);
  });

  test('multi-rect group snap shifts all selected rects by union offset', () {
    const peer = Rect.fromLTWH(100, 200, 50, 20);
    final result = computeSmartGuides(
      proposed: const {
        'a': Rect.fromLTWH(103, 50, 20, 20),
        'b': Rect.fromLTWH(133, 80, 20, 20),
      }, // union: (103, 50, 50, 50)
      peerRects: const [peer],
      artboard: artboard,
    );

    expect(result.snapped['a'], const Rect.fromLTWH(100, 50, 20, 20));
    expect(result.snapped['b'], const Rect.fromLTWH(130, 80, 20, 20));
    expect(result.guides, hasLength(1));
    final guide = result.guides.single;
    expect(guide.vertical, isTrue);
    expect(guide.position, 100);
    expect(guide.start, 50);
    expect(guide.end, 220);
    expect(guide.distanceLabel, '100px');
  });

  test('snapEnabled false bypasses snapping and emits no guides', () {
    const proposed = {'a': Rect.fromLTWH(102, 50, 40, 20)};
    const peer = Rect.fromLTWH(100, 120, 60, 30);
    final result = computeSmartGuides(
      proposed: proposed,
      peerRects: const [peer],
      artboard: artboard,
      snapEnabled: false,
    );

    expect(result.snapped, proposed);
    expect(result.guides, isEmpty);
  });

  test('outside threshold does not snap or emit guides', () {
    const proposed = {'a': Rect.fromLTWH(250, 50, 40, 20)};
    const peer = Rect.fromLTWH(100, 120, 60, 30);
    final result = computeSmartGuides(
      proposed: proposed,
      peerRects: const [peer],
      artboard: artboard,
      threshold: 6.0,
    );

    expect(result.snapped, proposed);
    expect(result.guides, isEmpty);
  });
}
