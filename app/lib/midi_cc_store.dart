// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:convert';

import 'core/midi_cc_map.dart';
import 'core/skin_store.dart';
import 'platform/skin_store_default.dart';
import 'studio_vault.dart';

const _vaultKey = 'studio.live-control.v1';
const _legacyFile = 'live-control-settings.json';

String _legacyPath() => storeJoin(storeRoot(), _legacyFile);

Future<LiveControlConfig> loadLiveControlConfig() async {
  try {
    final vaultRaw = await StudioVault.read(_vaultKey);
    if (vaultRaw != null && vaultRaw.trim().isNotEmpty) {
      return LiveControlConfig.fromJsonString(vaultRaw);
    }
    final bytes = await appStore.read(_legacyPath());
    if (bytes == null) return const LiveControlConfig();
    final migrated = LiveControlConfig.fromJsonString(utf8.decode(bytes, allowMalformed: true));
    try {
      await StudioVault.write(_vaultKey, migrated.toJsonString());
    } catch (_) {}
    return migrated;
  } catch (_) {
    return const LiveControlConfig();
  }
}

Future<void> saveLiveControlConfig(LiveControlConfig config) async {
  await StudioVault.write(_vaultKey, config.toJsonString());
}
