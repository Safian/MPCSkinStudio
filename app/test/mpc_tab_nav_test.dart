// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/mpc_tab_nav.dart';

void main() {
  final synthyBoyScreens = <Map<String, dynamic>>[
    {'name': 'Play', 'tab': 0, 'screen': 0},
    {'name': 'Macros', 'tab': 0, 'screen': 1},
    {'name': 'Osc A', 'tab': 1, 'screen': 0},
    {'name': 'Osc B', 'tab': 1, 'screen': 1},
    {'name': 'Osc C', 'tab': 1, 'screen': 2},
    {'name': 'Osc D', 'tab': 1, 'screen': 3},
    {'name': 'Noise', 'tab': 1, 'screen': 4},
    {'name': 'Env 1', 'tab': 2, 'screen': 0},
    {'name': 'LFO 1', 'tab': 3, 'screen': 0},
    {'name': 'LFO 9', 'tab': 4, 'screen': 0},
    {'name': 'FX', 'tab': 5, 'screen': 0},
    {'name': 'Mix', 'tab': 6, 'screen': 0},
    {'name': 'Filter 1', 'tab': 7, 'screen': 0},
    {'name': 'Filter 2', 'tab': 7, 'screen': 1},
    {'name': 'Note', 'tab': 7, 'screen': 2},
    {'name': 'Velo', 'tab': 7, 'screen': 3},
    {'name': 'Mod', 'tab': 8, 'screen': 0},
    {'name': 'Master', 'tab': 9, 'screen': 0},
    {'name': 'Tuning', 'tab': 9, 'screen': 1},
    {'name': 'Voice', 'tab': 9, 'screen': 2},
  ];

  test('small skin <= 6 tabs uses single page with no arrows', () {
    final model = MpcTabBarModel.fromScreens([
      {'name': 'Main', 'tab': 0, 'screen': 0},
      {'name': 'Filter', 'tab': 1, 'screen': 0},
      {'name': 'FX', 'tab': 2, 'screen': 0},
    ]);
    expect(model.pages.length, 1);
    expect(model.pages.first.hasPrev, isFalse);
    expect(model.pages.first.hasNext, isFalse);
    expect(model.pages.first.slotForTab(0), 0);
    expect(model.pages.first.slotForTab(2), 2);
  });

  test('10-tab SynthyBoy bottom bar matches hardware sliding-window pages', () {
    final model = MpcTabBarModel.fromScreens(synthyBoyScreens);
    expect(model.pages.length, 3);

    // Page 0: Play(0), Osc(1), Env(2), LFO1(3), LFO9(4), '>'
    expect(model.pages[0].tabIndices, [0, 1, 2, 3, 4]);
    expect(model.pages[0].hasPrev, isFalse);
    expect(model.pages[0].hasNext, isTrue);
    expect(model.pages[0].slotForTab(1), 1);

    // Page 1: '<', LFO9(4), FX(5), Mix(6), Filter(7), '>'
    expect(model.pages[1].tabIndices, [4, 5, 6, 7]);
    expect(model.pages[1].hasPrev, isTrue);
    expect(model.pages[1].hasNext, isTrue);
    expect(model.pages[1].slotForTab(7), 4);

    // Page 2: '<', FX(5), Mix(6), Filter(7), Mod(8), Master(9)
    expect(model.pages[2].tabIndices, [5, 6, 7, 8, 9]);
    expect(model.pages[2].hasPrev, isTrue);
    expect(model.pages[2].hasNext, isFalse);
    expect(model.pages[2].slotForTab(9), 5);
  });

  test('plans same-tab sub-tab cycling including wrap-around', () {
    final model = MpcTabBarModel.fromScreens(synthyBoyScreens);

    final forward = model.planNavigation(
      currentTab: 1,
      currentSub: 0,
      targetTab: 1,
      targetSub: 3,
      currentBarPage: 0,
    );
    expect(forward.taps.length, 3);
    expect(forward.taps.every((t) => t.x == mpcTabBarSlotX(1) && t.y == mpcTabBarY), isTrue);
    expect(forward.needsSubSyncAfterLand, isFalse);

    final wrap = model.planNavigation(
      currentTab: 1,
      currentSub: 3,
      targetTab: 1,
      targetSub: 0,
      currentBarPage: 0,
    );
    expect(wrap.taps.length, 2); // 3 -> 4 -> 0
  });

  test('plans cross-bank forward and backward navigation', () {
    final model = MpcTabBarModel.fromScreens(synthyBoyScreens);

    // Osc A (tab 1, page 0) -> Master (tab 9, page 2): 2x '>' + slot 5
    final toMaster = model.planNavigation(
      currentTab: 1,
      currentSub: 0,
      targetTab: 9,
      targetSub: 2,
      currentBarPage: 0,
      knownTargetSub: 0,
    );
    expect(toMaster.nextBarPage, 2);
    expect(toMaster.taps[0].x, mpcTabBarSlotX(5)); // '>'
    expect(toMaster.taps[1].x, mpcTabBarSlotX(5)); // '>'
    expect(toMaster.taps[2].x, mpcTabBarSlotX(5)); // Master
    expect(toMaster.taps.length, 5); // 2 arrows + 1 switch + 2 sub-taps (0 -> 2)
    expect(toMaster.needsSubSyncAfterLand, isFalse);

    // Master (tab 9, page 2) -> Play (tab 0, page 0): 2x '<' + slot 0
    final toPlay = model.planNavigation(
      currentTab: 9,
      currentSub: 0,
      targetTab: 0,
      targetSub: 0,
      currentBarPage: 2,
    );
    expect(toPlay.nextBarPage, 0);
    expect(toPlay.taps[0].x, mpcTabBarSlotX(0)); // '<'
    expect(toPlay.taps[1].x, mpcTabBarSlotX(0)); // '<'
    expect(toPlay.taps[2].x, mpcTabBarSlotX(0)); // Play
    expect(toPlay.needsSubSyncAfterLand, isTrue); // Play has 2 sub-tabs and knownTargetSub was null
  });
}
