// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:io';

import 'package:path/path.dart' as p;
import 'package:path_provider/path_provider.dart';

import '../../core/lossless_json.dart' show CoreError;
import '../../mpc/mpc_remote_models.dart';
import '../../mpc/mpc_remote_projects.dart' as remote_mpc;

Future<List<MpcFileEntry>> _expandLinkedProjectData(
  String endpoint,
  List<MpcFileEntry> entries,
) async {
  final result = <MpcFileEntry>[...entries];
  final seen = <String>{for (final e in entries) e.remotePath};
  for (final entry in entries) {
    if (entry.isDirectory || !entry.name.toLowerCase().endsWith('.xpj')) continue;
    final parent = p.posix.dirname(entry.remotePath);
    final stem = p.posix.basenameWithoutExtension(entry.name);
    final dataPath = p.posix.join(parent, '${stem}_[ProjectData]');
    if (seen.contains(dataPath)) continue;
    // A missing folder reads as null. Any other failure stops the transfer: a move must not
    // go on to delete data that was never copied.
    final stat = await remote_mpc.statMpcEntry(endpoint, dataPath);
    if (stat != null && stat.isDirectory && seen.add(stat.remotePath)) {
      result.add(stat);
    }
  }
  return result;
}

Future<int> transferBetweenMpcDevices({
  required String sourceEndpoint,
  required String targetEndpoint,
  required List<MpcFileEntry> entries,
  required String destinationDir,
  bool move = false,
  bool includeProjectData = true,
  void Function(String status)? onStatus,
}) async {
  if (entries.isEmpty) return 0;

  if (sourceEndpoint.trim().toLowerCase() == targetEndpoint.trim().toLowerCase()) {
    if (move) {
      onStatus?.call('Moving ${entries.length} item(s) on MPC…');
      await remote_mpc.moveMpcEntries(
        sourceEndpoint,
        entries,
        destinationDir,
        includeProjectData: includeProjectData,
      );
    } else {
      onStatus?.call('Copying ${entries.length} item(s) on MPC…');
      await remote_mpc.copyMpcEntries(sourceEndpoint, entries, destinationDir);
    }
    return entries.length;
  }

  final transferEntries = includeProjectData
      ? await _expandLinkedProjectData(sourceEndpoint, entries)
      : entries;

  final tmp = await getTemporaryDirectory();
  final stamp = DateTime.now().microsecondsSinceEpoch;
  final stageDir = Directory(p.join(tmp.path, 'tuiskindeck_xdev_$stamp'));
  await stageDir.create(recursive: true);

  try {
    onStatus?.call('Downloading ${transferEntries.length} item(s) from $sourceEndpoint…');
    final downloaded = await remote_mpc.downloadMpcEntriesToLocal(
      endpoint: sourceEndpoint,
      entries: transferEntries,
      destinationDir: stageDir.path,
      requireComplete: move,
      onProgress: (progress) {
        onStatus?.call(
          'Downloading (${progress.filesDone}/${progress.filesTotal}): ${progress.currentName}',
        );
      },
    );
    if (downloaded <= 0) {
      throw const CoreError('No files were downloaded from the source MPC.');
    }

    final stagedTopLevel = <String>[];
    await for (final entity in stageDir.list(followLinks: false)) {
      stagedTopLevel.add(entity.path);
    }
    if (stagedTopLevel.isEmpty) {
      throw const CoreError('Staged transfer directory is empty.');
    }

    onStatus?.call('Uploading ${stagedTopLevel.length} item(s) to $targetEndpoint…');
    final uploaded = await remote_mpc.uploadLocalPathsToMpc(
      endpoint: targetEndpoint,
      targetDir: destinationDir,
      localPaths: stagedTopLevel,
      onProgress: (progress) {
        onStatus?.call(
          'Uploading (${progress.filesDone}/${progress.filesTotal}): ${progress.currentName}',
        );
      },
    );
    if (uploaded <= 0) {
      throw const CoreError('No files were uploaded to the target MPC.');
    }

    if (move) {
      onStatus?.call('Removing source item(s) from $sourceEndpoint…');
      // Delete exactly what was copied.
      await remote_mpc.deleteMpcEntries(sourceEndpoint, transferEntries);
    }

    return uploaded;
  } finally {
    try {
      if (await stageDir.exists()) {
        await stageDir.delete(recursive: true);
      }
    } catch (_) {
      // Best-effort temp cleanup.
    }
  }
}
