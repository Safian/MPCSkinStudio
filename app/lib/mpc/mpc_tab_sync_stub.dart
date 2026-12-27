// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import '../core/bridge_types.dart';
import '../document.dart';

/// Web no-op stub for [MpcTabSync].
class MpcTabSync {
  void observeMpcScreen(int tab, int sub, List<Json> screens) {}

  Future<bool> syncToScreen({
    required StudioDocument doc,
    required Json? previousScreen,
    required Json targetScreen,
  }) async => false;

  void reset() {}
}
