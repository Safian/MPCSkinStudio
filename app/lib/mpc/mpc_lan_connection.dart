// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:typed_data';

import 'package:archive/archive.dart';

import '../core/lossless_json.dart';
import '../core/plugin_export_layout.dart';
import '../core/skin_connection.dart';
import '../core/skin_store.dart';
import '../platform/skin_store_default.dart';
import 'lan_backup.dart';
import 'lan_device.dart';
import 'xl_plan.dart' show digest;

const _mpcOriginalBackupId = 'mpc-original';
final _hex64 = RegExp(r'^[0-9a-f]{64}$');

class MpcLanConnection implements SkinConnection {
  MpcLanConnection(this.device, {String? label})
    : label = label ?? device.detectedModel ?? device.peer;

  final MpcLanDevice device;

  @override
  final String label;

  @override
  SkinConnectionKind get kind => SkinConnectionKind.mpcLan;

  @override
  bool get supportsBackup => true;

  final Map<String, MpcLanTarget> _targetsByPath = {};

  MpcLanTarget _resolveTarget(SkinTarget target) =>
      _targetsByPath[target.location] ?? MpcLanTarget(target.location, target.supportsPush);

  @override
  Future<List<SkinTarget>> listTargets() async {
    final discovered = await device.targets();
    _targetsByPath
      ..clear()
      ..addEntries(discovered.map((t) => MapEntry(t.path, t)));
    return [
      for (final target in discovered)
        SkinTarget(
          id: target.path,
          name: target.label,
          location: target.path,
          layout: 'runtime',
          supportsPush: target.previewSupported,
          supportsRestore: target.previewSupported,
        ),
    ];
  }

  @override
  Future<PluginFiles> pull(SkinTarget target) => device.readSkin(_resolveTarget(target));

  @override
  Future<SkinDiff> diff(SkinTarget target, PluginFiles local) async =>
      SkinDiff.compute(local, await pull(target));

  @override
  Future<void> push(SkinTarget target, PluginFiles files, {bool createBackup = true}) async {
    final lanTarget = _resolveTarget(target);
    final installed = await device.readSkin(lanTarget);
    if (MpcLanDevice.matchesStudioSkin(installed, files)) return;
    if (createBackup) {
      await backupInstalledSkin(lanTarget.label, installed);
    }
    await device.switchSkin(lanTarget, installed, preview: files);
    final actual = await device.readSkin(lanTarget);
    if (!MpcLanDevice.matchesStudioSkin(actual, files)) {
      throw const CoreError('The installed skin could not be verified.');
    }
  }

  @override
  Future<List<SkinBackupRecord>> listBackups(SkinTarget target) async {
    final folder = storeJoin(storeRoot(), 'mpc-backups/lan');
    final lanBackups = await listLanBackups();
    final pattern = RegExp(r'^([0-9a-f]{64})\.zip$');
    final records = <SkinBackupRecord>[];
    var index = 0;
    for (final path in await appStore.list(folder)) {
      final id = pattern.firstMatch(storeRelative(folder, path))?.group(1);
      if (id == null) continue;
      final metadata = await appStore.read('$path.txt');
      final lines = utf8.decode(metadata ?? const <int>[], allowMalformed: true).split('\n');
      final entryLabel = lines.length == 2 && lines.last.isNotEmpty ? lines.last : 'MPC skin';
      final saved = DateTime.tryParse(lines.first);
      var fileCount = 0;
      final bytes = await appStore.read(path);
      if (bytes != null) {
        try {
          final dir = ZipDirectory()..read(InputMemoryStream(bytes));
          fileCount = dir.fileHeaders.where((h) => !h.filename.endsWith('/')).length;
        } catch (_) {
          fileCount = 0;
        }
      }
      records.add(
        SkinBackupRecord(
          id: id,
          label: entryLabel,
          timestamp: saved ?? DateTime.fromMillisecondsSinceEpoch(0, isUtc: true),
          fileCount: fileCount,
        ),
      );
      index++;
    }
    // Keep lanBackups aligned in case local backups were listed without metadata.
    if (records.isEmpty && lanBackups.isNotEmpty && index == 0) {
      return [
        for (var i = 0; i < lanBackups.length; i++)
          SkinBackupRecord(
            id: '$_mpcOriginalBackupId-$i',
            label: target.name,
            timestamp: DateTime.tryParse(lanBackups[i].timestamp) ??
                DateTime.fromMillisecondsSinceEpoch(0, isUtc: true),
            fileCount: 0,
          ),
      ];
    }
    records.sort((a, b) => b.timestamp.compareTo(a.timestamp));
    return records;
  }

  @override
  Future<PluginFiles> restoreBackup(SkinTarget target, String backupId) async {
    final lanTarget = _resolveTarget(target);
    final installed = await device.readSkin(lanTarget);
    if (backupId == _mpcOriginalBackupId) {
      await backupInstalledSkin(lanTarget.label, installed);
      await device.switchSkin(lanTarget, installed);
      return device.readSkin(lanTarget);
    }
    if (!_hex64.hasMatch(backupId)) {
      throw const CoreError('Invalid MPC backup identifier.');
    }
    final zipPath = storeJoin(storeRoot(), 'mpc-backups/lan/$backupId.zip');
    final bytes = await appStore.read(zipPath);
    if (bytes == null || digest(bytes) != backupId) {
      throw const CoreError('Local MPC backup verification failed.');
    }
    final archive = ZipDecoder().decodeBytes(bytes);
    final files = <String, Uint8List>{};
    for (final file in archive) {
      if (!file.isFile) continue;
      final name = file.name.startsWith('Plugin Skins/')
          ? file.name.substring('Plugin Skins/'.length)
          : file.name;
      if (name.isEmpty || name.contains('..') || name.contains('\\')) {
        throw const CoreError('Invalid file inside MPC backup.');
      }
      files[name] = file.readBytes()!;
    }
    if (!files.containsKey('TUI.json')) {
      throw const CoreError('The MPC backup has no TUI.json.');
    }
    await backupInstalledSkin(lanTarget.label, installed);
    await device.switchSkin(lanTarget, installed, preview: files);
    final actual = await device.readSkin(lanTarget);
    if (!MpcLanDevice.matchesStudioSkin(actual, files)) {
      throw const CoreError('The restored MPC skin could not be verified.');
    }
    return files;
  }
}
