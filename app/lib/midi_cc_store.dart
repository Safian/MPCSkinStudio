// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:convert';

import 'core/midi_cc_map.dart';
import 'core/skin_store.dart';
import 'platform/skin_store_default.dart';

const _liveControlFile = 'live-control-settings.json';

String _configPath() => storeJoin(storeRoot(), _liveControlFile);

Future<LiveControlConfig> loadLiveControlConfig() async {
  try {
    final bytes = await appStore.read(_configPath());
    if (bytes == null) return const LiveControlConfig();
    return LiveControlConfig.fromJsonString(utf8.decode(bytes, allowMalformed: true));
  } catch (_) {
    return const LiveControlConfig();
  }
}

Future<void> saveLiveControlConfig(LiveControlConfig config) async {
  await appStore.write(_configPath(), utf8.encode(config.toJsonString()));
}
