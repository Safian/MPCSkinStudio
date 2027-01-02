// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:convert';

import 'package:flutter/foundation.dart';
import 'package:path/path.dart' as p;

import 'core/studio_log.dart';
import 'platform/skin_store_default.dart';
import 'tool_bridge.dart';

typedef LastSkin = ({String id, int opened});

/// The skin that was last open in the editor, and when (seconds since the epoch).
final lastSkin = ValueNotifier<LastSkin?>(null);

String _path() => p.posix.join(storeRoot(), 'studio-last-skin.json');

Future<void> loadLastSkin() async {
  try {
    final bytes = await appStore.read(_path());
    if (bytes == null) return;
    final saved = jsonDecode(utf8.decode(bytes)) as Map;
    lastSkin.value = (id: saved['id'] as String, opened: saved['opened'] as int);
  } catch (error) {
    StudioLog.warn('skins', 'Could not read the last edited skin: $error');
  }
}

Future<void> rememberSkin(Json record) async {
  final id = record['id'];
  if (id is! String) return;
  final entry = (id: id, opened: DateTime.now().millisecondsSinceEpoch ~/ 1000);
  lastSkin.value = entry;
  try {
    await appStore.write(_path(), utf8.encode(jsonEncode({'id': entry.id, 'opened': entry.opened})));
  } catch (error) {
    StudioLog.warn('skins', 'Could not save the last edited skin: $error');
  }
}
