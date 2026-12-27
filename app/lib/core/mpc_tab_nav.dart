// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'bridge_types.dart';

/// MPC 1280x800 bottom function-key bar geometry (`y = 738..799`).
const int mpcTabBarY = 770;
const int mpcTabBarSlots = 6;
const List<int> mpcTabBarSlotCentersX = [106, 320, 533, 747, 960, 1173];

int mpcTabBarSlotX(int slot) => mpcTabBarSlotCentersX[slot.clamp(0, mpcTabBarSlots - 1)];

/// One visible bank page of the MPC bottom function-key bar.
class MpcTabBarPage {
  const MpcTabBarPage({
    required this.pageIndex,
    required this.tabIndices,
    required this.hasPrev,
    required this.hasNext,
  });

  final int pageIndex;
  final List<int> tabIndices;
  final bool hasPrev;
  final bool hasNext;

  int? slotForTab(int fnKeyIndex) {
    final pos = tabIndices.indexOf(fnKeyIndex);
    if (pos < 0) return null;
    return pos + (hasPrev ? 1 : 0);
  }
}

/// One remote touch tap to send to the MPC bottom tab bar.
class MpcTabTap {
  const MpcTabTap(this.x, this.y, this.reason);

  final int x;
  final int y;
  final String reason;
}

/// Planned sequence of bottom-bar taps to navigate from current MPC screen to target.
class MpcTabTapPlan {
  const MpcTabTapPlan({
    required this.taps,
    required this.nextBarPage,
    required this.targetSlotX,
    required this.needsSubSyncAfterLand,
  });

  final List<MpcTabTap> taps;
  final int nextBarPage;
  final int? targetSlotX;
  final bool needsSubSyncAfterLand;
}

/// Models the MPC host's 6-slot sliding-window bottom function-key bar and
/// sub-tab cycling order for any skin's `screens` list.
class MpcTabBarModel {
  MpcTabBarModel._(this.pages, this._subTabsByTab);

  factory MpcTabBarModel.fromScreens(List<Json> screens) {
    final grouped = <int, Set<int>>{};
    for (final item in screens) {
      final tab = item['tab'] ?? item['fnKeyIndex'];
      final sub = item['screen'] ?? item['fnKeySubIndex'];
      if (tab is num && sub is num) {
        grouped.putIfAbsent(tab.toInt(), () => <int>{}).add(sub.toInt());
      }
    }
    final sortedTabs = grouped.keys.toList()..sort();
    final subTabsByTab = <int, List<int>>{
      for (final tab in sortedTabs) tab: (grouped[tab]!.toList()..sort()),
    };

    final pages = <MpcTabBarPage>[];
    if (sortedTabs.isEmpty) {
      return MpcTabBarModel._(pages, subTabsByTab);
    }
    if (sortedTabs.length <= mpcTabBarSlots) {
      pages.add(
        MpcTabBarPage(
          pageIndex: 0,
          tabIndices: List.unmodifiable(sortedTabs),
          hasPrev: false,
          hasNext: false,
        ),
      );
      return MpcTabBarModel._(List.unmodifiable(pages), subTabsByTab);
    }

    // Page 0: 5 tabs + '>' in slot 5.
    var start = 0;
    pages.add(
      MpcTabBarPage(
        pageIndex: 0,
        tabIndices: List.unmodifiable(sortedTabs.sublist(0, 5)),
        hasPrev: false,
        hasNext: true,
      ),
    );
    start += 4;

    // Middle pages: '<' in slot 0, 4 tabs in slots 1..4, '>' in slot 5.
    while (sortedTabs.length - start > 5) {
      pages.add(
        MpcTabBarPage(
          pageIndex: pages.length,
          tabIndices: List.unmodifiable(sortedTabs.sublist(start, start + 4)),
          hasPrev: true,
          hasNext: true,
        ),
      );
      start += 4;
    }

    // Final page: '<' in slot 0 + last 5 tabs in slots 1..5.
    final tailStart = sortedTabs.length - 5;
    pages.add(
      MpcTabBarPage(
        pageIndex: pages.length,
        tabIndices: List.unmodifiable(sortedTabs.sublist(tailStart)),
        hasPrev: true,
        hasNext: false,
      ),
    );
    return MpcTabBarModel._(List.unmodifiable(pages), subTabsByTab);
  }

  final List<MpcTabBarPage> pages;
  final Map<int, List<int>> _subTabsByTab;

  List<int> subTabsFor(int fnKeyIndex) => _subTabsByTab[fnKeyIndex] ?? const [];
  int subTabCount(int fnKeyIndex) => _subTabsByTab[fnKeyIndex]?.length ?? 0;

  int bestPageForTab(int fnKeyIndex, {int? preferredPage}) {
    if (pages.isEmpty) return 0;
    if (preferredPage != null &&
        preferredPage >= 0 &&
        preferredPage < pages.length &&
        pages[preferredPage].slotForTab(fnKeyIndex) != null) {
      return preferredPage;
    }
    final anchor = preferredPage ?? 0;
    int? best;
    var bestDist = 1 << 30;
    for (final page in pages) {
      if (page.slotForTab(fnKeyIndex) == null) continue;
      final dist = (page.pageIndex - anchor).abs();
      if (dist < bestDist) {
        bestDist = dist;
        best = page.pageIndex;
      }
    }
    return best ?? 0;
  }

  int subTabTapsNeeded({
    required int fnKeyIndex,
    required int fromSub,
    required int toSub,
  }) {
    final subs = subTabsFor(fnKeyIndex);
    if (subs.length <= 1) return 0;
    final fromIdx = subs.indexOf(fromSub);
    final toIdx = subs.indexOf(toSub);
    if (fromIdx < 0 || toIdx < 0) return 0;
    return (toIdx - fromIdx + subs.length) % subs.length;
  }

  MpcTabTapPlan planNavigation({
    required int currentTab,
    required int currentSub,
    required int targetTab,
    required int targetSub,
    int? currentBarPage,
    int? knownTargetSub,
  }) {
    if (pages.isEmpty) {
      return const MpcTabTapPlan(
        taps: [],
        nextBarPage: 0,
        targetSlotX: null,
        needsSubSyncAfterLand: false,
      );
    }

    final startPage = bestPageForTab(currentTab, preferredPage: currentBarPage);
    final endPage = bestPageForTab(targetTab, preferredPage: startPage);
    final taps = <MpcTabTap>[];

    if (endPage > startPage) {
      for (var p = startPage; p < endPage; p++) {
        taps.add(MpcTabTap(mpcTabBarSlotX(5), mpcTabBarY, 'tab bar > (page ${p + 1})'));
      }
    } else if (endPage < startPage) {
      for (var p = startPage; p > endPage; p--) {
        taps.add(MpcTabTap(mpcTabBarSlotX(0), mpcTabBarY, 'tab bar < (page ${p - 1})'));
      }
    }

    final slot = pages[endPage].slotForTab(targetTab);
    if (slot == null) {
      return MpcTabTapPlan(
        taps: taps,
        nextBarPage: endPage,
        targetSlotX: null,
        needsSubSyncAfterLand: false,
      );
    }
    final slotX = mpcTabBarSlotX(slot);

    if (currentTab == targetTab) {
      final count = subTabTapsNeeded(fnKeyIndex: targetTab, fromSub: currentSub, toSub: targetSub);
      for (var i = 0; i < count; i++) {
        taps.add(MpcTabTap(slotX, mpcTabBarY, 'sub-tab step ${i + 1}/$count on tab $targetTab'));
      }
      return MpcTabTapPlan(
        taps: List.unmodifiable(taps),
        nextBarPage: endPage,
        targetSlotX: slotX,
        needsSubSyncAfterLand: false,
      );
    }

    taps.add(MpcTabTap(slotX, mpcTabBarY, 'switch to tab $targetTab (slot $slot)'));
    final subCount = subTabCount(targetTab);
    if (subCount <= 1) {
      return MpcTabTapPlan(
        taps: List.unmodifiable(taps),
        nextBarPage: endPage,
        targetSlotX: slotX,
        needsSubSyncAfterLand: false,
      );
    }
    if (knownTargetSub != null) {
      final extra = subTabTapsNeeded(
        fnKeyIndex: targetTab,
        fromSub: knownTargetSub,
        toSub: targetSub,
      );
      for (var i = 0; i < extra; i++) {
        taps.add(
          MpcTabTap(slotX, mpcTabBarY, 'sub-tab step ${i + 1}/$extra on tab $targetTab'),
        );
      }
      return MpcTabTapPlan(
        taps: List.unmodifiable(taps),
        nextBarPage: endPage,
        targetSlotX: slotX,
        needsSubSyncAfterLand: false,
      );
    }

    return MpcTabTapPlan(
      taps: List.unmodifiable(taps),
      nextBarPage: endPage,
      targetSlotX: slotX,
      needsSubSyncAfterLand: true,
    );
  }
}
