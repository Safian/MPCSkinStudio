// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';

import '../core/bridge_types.dart';
import '../core/plugin_export_layout.dart';
import '../core/skin_store.dart';
import '../platform/skin_store_default.dart';
import 'xl_plan.dart' show digest;

String mpcSkinRevision(PluginFiles input) {
  final files = nativePluginLayout(input);
  final names = files.keys.toList()..sort();
  return digest(
    utf8.encode(
      jsonEncode([
        for (final name in names) [name, digest(files[name]!)],
      ]),
    ),
  );
}

class MpcProjectLink {
  const MpcProjectLink(this.device, this.path, this.revision);
  final String device, path, revision;

  Json get json => {'device': device, 'path': path, 'revision': revision};
}

String _linkFile(String skin) => storeJoin(skin, '../mpc-skins.json');

Future<List<MpcProjectLink>> readMpcLinks(String skin) async {
  final bytes = await appStore.read(_linkFile(skin));
  if (bytes == null) return [];
  final rows = jsonDecode(utf8.decode(bytes)) as List;
  return [
    for (final row in rows.cast<Json>())
      MpcProjectLink(row['device'] as String, row['path'] as String, row['revision'] as String),
  ];
}

Future<void> saveMpcLink(String skin, MpcProjectLink link) =>
    appStore.withProjectLock(skin, () async {
      final current = await readMpcLinks(skin);
      await appStore.write(
        _linkFile(skin),
        utf8.encode(
          jsonEncode([
            for (final row in current)
              if (row.device != link.device) row.json,
            link.json,
          ]),
        ),
      );
    });
