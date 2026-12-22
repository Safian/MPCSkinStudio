// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:typed_data';

import 'package:archive/archive.dart';

import '../core/bridge_types.dart';
import '../core/lossless_json.dart';
import '../core/plugin_export_layout.dart';
import '../core/skin_projects.dart';
import '../core/skin_store.dart';
import '../platform/skin_store_default.dart';
import 'xl_plan.dart' show digest;

String get _folder => storeJoin(storeRoot(), 'mpc-backups/lan');

Future<Uint8List> _verified(String path, String id) async {
  final bytes = await appStore.read(path);
  if (bytes == null || digest(bytes) != id) {
    throw const CoreError('Local MPC backup verification failed.');
  }
  return bytes;
}

Future<void> backupInstalledSkin(String label, PluginFiles files) async {
  // Stable order and timestamp let identical downloads share a verified ZIP.
  final archive = Archive();
  for (final name in files.keys.toList()..sort()) {
    archive.add(ArchiveFile.bytes('Plugin Skins/$name', files[name]!));
  }
  final bytes = ZipEncoder().encodeBytes(archive, modified: DateTime.utc(2000));
  final id = digest(bytes);
  final path = storeJoin(_folder, '$id.zip');
  if (!await appStore.exists(path)) await appStore.writeNew(path, bytes);
  await _verified(path, id);
  if (!await appStore.exists('$path.txt')) {
    await appStore.writeNew(
      '$path.txt',
      utf8.encode('${DateTime.now().toUtc().toIso8601String()}\n$label'),
    );
  }
}

class LanBackup {
  LanBackup._(this._path, this._id, this.label, this._saved);
  final String _path, _id, label;
  final DateTime? _saved;

  String get timestamp => _saved?.toLocal().toString().substring(0, 19) ?? _id.substring(0, 12);

  Future<Json> open(String projects) async => importSkin(
    appStore,
    projects,
    await _verified(_path, _id),
    name: '$label · MPC backup · $timestamp',
  );
}

Future<List<LanBackup>> listLanBackups() async {
  final pattern = RegExp(r'^([0-9a-f]{64})\.zip$');
  final backups = <LanBackup>[];
  for (final path in await appStore.list(_folder)) {
    final id = pattern.firstMatch(storeRelative(_folder, path))?.group(1);
    if (id == null) continue;
    final metadata = await appStore.read('$path.txt');
    final lines = utf8.decode(metadata ?? const <int>[], allowMalformed: true).split('\n');
    final label = lines.length == 2 && lines.last.isNotEmpty ? lines.last : 'MPC skin';
    backups.add(LanBackup._(path, id, label, DateTime.tryParse(lines.first)));
  }
  return backups..sort((a, b) => b.timestamp.compareTo(a.timestamp));
}
