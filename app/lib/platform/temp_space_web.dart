// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math';

import 'skin_store_default.dart';

/// A fresh scratch folder for this tab, including when browser timers are
/// rounded and multiple editors start within the same clock tick.
Future<String> createTempFolder(String prefix) async {
  final random = Random.secure();
  while (true) {
    final id = List.generate(
      16,
      (_) => random.nextInt(256).toRadixString(16).padLeft(2, '0'),
    ).join();
    final root = '${storeRoot()}/tmp/$prefix$id';
    if (!await appStore.exists(root)) return root;
  }
}
