// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:convert';
import 'dart:io';

import 'package:archive/archive.dart';
import 'package:dartssh2/dartssh2.dart';
import 'package:flutter/foundation.dart' show compute, Uint8List;
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;
import 'package:path_provider/path_provider.dart';
import 'package:share_plus/share_plus.dart';

import '../core/lossless_json.dart' show CoreError;
import '../core/studio_log.dart';
import '../core/wav_processor.dart';
import 'lan_device.dart';
import 'lan_dialog.dart';
import 'lan_sessions.dart';
import 'mpc_remote_models.dart';
import 'xl_remote_view.dart';

const bool remoteMpcSupported = true;

LanSession _requireSession(String endpoint) {
  final target = endpoint.trim().toLowerCase();
  for (final session in sessions) {
    if (session.address.endpoint == target && !session.device.isClosed) {
      return session;
    }
  }
  final active = activeSession;
  if (active != null && active.address.endpoint == target && !active.device.isClosed) {
    return active;
  }
  throw const CoreError('MPC is not connected. Connect to the device first.');
}

Widget buildMpcRemoteControlPage(String endpoint) {
  final session = _requireSession(endpoint);
  return XlRemoteView(
    endpoint: session.device.peer,
    frames: session.device.watchXlScreen,
    onTap: session.device.remoteTap,
    onDrag: session.device.remoteDrag,
    title: '${session.displayName} · Remote Control',
  );
}

Future<void> disconnectMpcEndpoint(String endpoint) async {
  final target = endpoint.trim().toLowerCase();
  final matching = [
    for (final session in sessions)
      if (session.address.endpoint == target) session,
  ];
  for (final session in matching) {
    await disconnectMpc(session);
  }
}

Future<bool> connectDiscoveredMpc(BuildContext context, String host, int port) async {
  await newFromMpcLan(
    context,
    startAdding: true,
    prefill: MpcAddress(host, port, 'root'),
  );
  final target = '${host.toLowerCase()}:$port';
  return sessions.any((s) => !s.device.isClosed && s.address.endpoint == target);
}

String _quote(String text) => "'${text.replaceAll("'", "'\"'\"'")}'";

MpcLanDevice _requireDevice(String endpoint) {
  final target = endpoint.trim().toLowerCase();
  for (final session in sessions) {
    if (session.address.endpoint == target && !session.device.isClosed) {
      return session.device;
    }
  }
  final active = activeSession;
  if (active != null && active.address.endpoint == target && !active.device.isClosed) {
    return active.device;
  }
  throw const CoreError('MPC is not connected. Connect to the device first.');
}

void _validateRemoteDir(String path) {
  if (!path.startsWith('/') || path.split('/').contains('..')) {
    throw const CoreError('Invalid remote directory path.');
  }
}

String _driveLabelFor(String xpjPath) {
  final parts = xpjPath.split('/').where((s) => s.isNotEmpty).toList();
  if (parts.isEmpty) return 'MPC';
  return switch (parts.first) {
    'sdcard' => 'SD Card',
    'nvme' => 'NVMe',
    'internal' => 'Internal',
    'media' || 'mnt' when parts.length >= 2 => parts[1],
    _ => parts.first,
  };
}

WavProcessResult _runWavOpsIsolate((Uint8List, List<SampleProcessOp>) args) =>
    processWavBytes(args.$1, args.$2);

Future<List<MpcRemoteProject>> listMpcProjects(String endpoint) async {
  final device = _requireDevice(endpoint);
  final watch = Stopwatch()..start();
  final raw = utf8.decode(
    await device.runShell(
      r'''
seen=' '
for drive in /sdcard /nvme /internal /media/* /media/*/* /mnt/* /mnt/*/*; do
  [ -d "$drive" ] && [ ! -L "$drive" ] || continue
  entry=$(stat -c '%d:%i' "$drive" 2>/dev/null) || entry=
  if [ -n "$entry" ]; then
    case "$seen" in *" $entry "*) continue ;; esac
    seen="$seen$entry "
  fi
  find "$drive" -maxdepth 5 \
    \( -name 'VST2 Plugins' -o -name 'Synths' -o -name 'Expansions' -o -name 'lost+found' -o -name '.Trash*' -o -name '.studio-*' \) -prune \
    -o -type f -iname '*.xpj' -print 2>/dev/null
done | while IFS= read -r xpj; do
  base="${xpj%.*}"
  data="${base}_[ProjectData]"
  if [ -d "$data" ]; then
    wav_count=$(find "$data" -maxdepth 4 -type f -iname '*.wav' 2>/dev/null | wc -l | tr -d ' ')
    printf '%s\t%s\t%s\n' "$xpj" "$data" "$wav_count"
  fi
done
''',
      limit: 4 * 1024 * 1024,
      operationTimeout: const Duration(seconds: 30),
    ),
    allowMalformed: true,
  );

  final projects = <MpcRemoteProject>[];
  final seenDataDirs = <String>{};
  for (final line in const LineSplitter().convert(raw)) {
    final trimmed = line.trim();
    if (trimmed.isEmpty) continue;
    final cols = trimmed.split('\t');
    if (cols.length < 3) continue;
    final xpjPath = cols[0];
    final dataDirPath = cols[1];
    final wavCount = int.tryParse(cols[2]) ?? 0;
    if (!seenDataDirs.add(dataDirPath)) continue;
    final fileName = p.posix.basename(xpjPath);
    final dot = fileName.lastIndexOf('.');
    final name = dot > 0 ? fileName.substring(0, dot) : fileName;
    projects.add(
      MpcRemoteProject(
        name: name,
        xpjPath: xpjPath,
        dataDirPath: dataDirPath,
        driveLabel: _driveLabelFor(xpjPath),
        wavCount: wavCount,
      ),
    );
  }
  projects.sort((a, b) => a.name.toLowerCase().compareTo(b.name.toLowerCase()));
  StudioLog.info(
    'remote',
    'Found ${projects.length} MPC projects on $endpoint',
    durationMs: watch.elapsedMilliseconds,
  );
  return projects;
}

Future<List<MpcRemoteSample>> listProjectSamples(
  String endpoint,
  MpcRemoteProject project,
) async {
  _validateRemoteDir(project.dataDirPath);
  final device = _requireDevice(endpoint);
  final watch = Stopwatch()..start();
  final raw = utf8.decode(
    await device.runShell(
      'find ${_quote(project.dataDirPath)} -maxdepth 4 -type f -iname \'*.wav\' '
      '-exec stat -c \'%s\t%Y\t%n\' {} + 2>/dev/null',
      limit: 8 * 1024 * 1024,
      operationTimeout: const Duration(seconds: 30),
    ),
    allowMalformed: true,
  );

  final prefix = project.dataDirPath.endsWith('/')
      ? project.dataDirPath
      : '${project.dataDirPath}/';
  final samples = <MpcRemoteSample>[];
  for (final line in const LineSplitter().convert(raw)) {
    final trimmed = line.trim();
    if (trimmed.isEmpty) continue;
    final cols = trimmed.split('\t');
    if (cols.length < 3) continue;
    final sizeBytes = int.tryParse(cols[0]) ?? 0;
    final modified = int.tryParse(cols[1]) ?? 0;
    final remotePath = cols.sublist(2).join('\t');
    final rel = remotePath.startsWith(prefix)
        ? remotePath.substring(prefix.length)
        : p.posix.basename(remotePath);
    samples.add(
      MpcRemoteSample(
        name: p.posix.basename(remotePath),
        relativePath: rel,
        remotePath: remotePath,
        sizeBytes: sizeBytes,
        modifiedEpochSec: modified,
      ),
    );
  }
  samples.sort((a, b) => a.relativePath.toLowerCase().compareTo(b.relativePath.toLowerCase()));
  StudioLog.info(
    'remote',
    'Listed ${samples.length} WAVs in ${project.name}',
    durationMs: watch.elapsedMilliseconds,
  );
  return samples;
}

Future<BatchRunProgress> batchProcessSamples({
  required String endpoint,
  required List<MpcRemoteSample> samples,
  required List<SampleProcessOp> ops,
  required BatchCancelToken cancelToken,
  void Function(BatchRunProgress)? onProgress,
}) async {
  final device = _requireDevice(endpoint);
  final sftp = await device.openSftp();
  final outcomes = <String, BatchItemOutcome>{};
  var completed = 0;
  var succeeded = 0;
  var skipped = 0;
  var failed = 0;

  BatchRunProgress snapshot(String? currentFile, {bool cancelled = false}) => BatchRunProgress(
    total: samples.length,
    completed: completed,
    succeeded: succeeded,
    skipped: skipped,
    failed: failed,
    currentFile: currentFile,
    outcomes: Map<String, BatchItemOutcome>.unmodifiable(outcomes),
    cancelled: cancelled,
  );

  try {
    for (final sample in samples) {
      if (cancelToken.isCancelled) {
        final finalProgress = snapshot(null, cancelled: true);
        onProgress?.call(finalProgress);
        return finalProgress;
      }

      outcomes[sample.remotePath] = BatchItemOutcome(
        sample: sample,
        status: BatchItemStatus.running,
        message: 'Processing…',
      );
      onProgress?.call(snapshot(sample.name));

      try {
        final Uint8List originalBytes;
        final readHandle = await sftp.open(sample.remotePath);
        try {
          originalBytes = await readHandle.readBytes();
        } finally {
          await readHandle.close();
        }

        final result = await compute(_runWavOpsIsolate, (originalBytes, ops));
        if (!result.modified) {
          skipped++;
          completed++;
          outcomes[sample.remotePath] = BatchItemOutcome(
            sample: sample,
            status: BatchItemStatus.skipped,
            message: result.summary,
          );
          onProgress?.call(snapshot(sample.name));
          continue;
        }

        final tmpPath = '${sample.remotePath}.tuiskindeck.tmp';
        try {
          final writeHandle = await sftp.open(
            tmpPath,
            mode:
                SftpFileOpenMode.create |
                SftpFileOpenMode.write |
                SftpFileOpenMode.truncate,
          );
          try {
            await writeHandle.writeBytes(result.bytes);
          } finally {
            await writeHandle.close();
          }
          await device.runShell(
            'mv -f ${_quote(tmpPath)} ${_quote(sample.remotePath)}',
            limit: 4096,
            operationTimeout: const Duration(seconds: 20),
          );
        } catch (error) {
          try {
            await sftp.remove(tmpPath);
          } catch (_) {}
          rethrow;
        }

        succeeded++;
        completed++;
        outcomes[sample.remotePath] = BatchItemOutcome(
          sample: sample,
          status: BatchItemStatus.done,
          message: result.summary,
        );
      } catch (error) {
        failed++;
        completed++;
        outcomes[sample.remotePath] = BatchItemOutcome(
          sample: sample,
          status: BatchItemStatus.error,
          message: error.toString(),
        );
      }
      onProgress?.call(snapshot(sample.name));
    }

    final finalProgress = snapshot(null);
    onProgress?.call(finalProgress);
    return finalProgress;
  } finally {
    sftp.close();
  }
}

Future<BatchRunProgress> exportProjectSamples({
  required String endpoint,
  required MpcRemoteProject project,
  required List<MpcRemoteSample> samples,
  String? destinationDir,
  required BatchCancelToken cancelToken,
  void Function(BatchRunProgress)? onProgress,
}) async {
  final device = _requireDevice(endpoint);
  final sftp = await device.openSftp();
  final outcomes = <String, BatchItemOutcome>{};
  var completed = 0;
  var succeeded = 0;
  var failed = 0;

  BatchRunProgress snapshot(String? currentFile, {bool cancelled = false}) => BatchRunProgress(
    total: samples.length,
    completed: completed,
    succeeded: succeeded,
    skipped: 0,
    failed: failed,
    currentFile: currentFile,
    outcomes: Map<String, BatchItemOutcome>.unmodifiable(outcomes),
    cancelled: cancelled,
  );

  final archive = destinationDir == null ? Archive() : null;
  if (destinationDir != null) {
    await Directory(destinationDir).create(recursive: true);
  }
  final usedNames = <String>{};

  String uniqueName(String relPath) {
    var candidate = relPath.replaceAll('/', '_');
    if (usedNames.add(candidate.toLowerCase())) return candidate;
    final ext = p.posix.extension(candidate);
    final stem = ext.isEmpty ? candidate : candidate.substring(0, candidate.length - ext.length);
    var n = 2;
    while (!usedNames.add('${stem}_$n$ext'.toLowerCase())) {
      n++;
    }
    return '${stem}_$n$ext';
  }

  try {
    for (final sample in samples) {
      if (cancelToken.isCancelled) {
        final finalProgress = snapshot(null, cancelled: true);
        onProgress?.call(finalProgress);
        return finalProgress;
      }

      onProgress?.call(snapshot(sample.name));
      try {
        final Uint8List bytes;
        final handle = await sftp.open(sample.remotePath);
        try {
          bytes = await handle.readBytes();
        } finally {
          await handle.close();
        }

        final outName = uniqueName(sample.relativePath);
        if (destinationDir != null) {
          await File(p.join(destinationDir, outName)).writeAsBytes(bytes, flush: true);
        } else {
          archive!.add(ArchiveFile.bytes('${project.name}/$outName', bytes));
        }

        succeeded++;
        completed++;
        outcomes[sample.remotePath] = BatchItemOutcome(
          sample: sample,
          status: BatchItemStatus.done,
          message: 'Exported',
        );
      } catch (error) {
        failed++;
        completed++;
        outcomes[sample.remotePath] = BatchItemOutcome(
          sample: sample,
          status: BatchItemStatus.error,
          message: error.toString(),
        );
      }
      onProgress?.call(snapshot(sample.name));
    }

    if (archive != null && !cancelToken.isCancelled && succeeded > 0) {
      final tmpDir = await getTemporaryDirectory();
      final safeProject = project.name.replaceAll(RegExp(r'[^A-Za-z0-9._-]+'), '_');
      final zipPath = p.join(tmpDir.path, '${safeProject}_samples.zip');
      final zipBytes = ZipEncoder().encodeBytes(archive);
      await File(zipPath).writeAsBytes(zipBytes, flush: true);
      await SharePlus.instance.share(
        ShareParams(files: [XFile(zipPath, mimeType: 'application/zip')]),
      );
    }

    final finalProgress = snapshot(null);
    onProgress?.call(finalProgress);
    return finalProgress;
  } finally {
    sftp.close();
  }
}

void _validateSingleName(String name) {
  final trimmed = name.trim();
  if (trimmed.isEmpty ||
      trimmed == '.' ||
      trimmed == '..' ||
      trimmed.contains('/') ||
      trimmed.contains('\x00')) {
    throw const CoreError('Enter a valid file or folder name without slashes.');
  }
}

Future<List<MpcDrive>> listMpcDrives(String endpoint) async {
  final device = _requireDevice(endpoint);
  final raw = utf8.decode(
    await device.runShell(
      r'''
seen=' '
for drive in /sdcard /nvme /internal /media/* /media/*/* /mnt/* /mnt/*/*; do
  [ -d "$drive" ] && [ ! -L "$drive" ] || continue
  entry=$(stat -c '%d:%i' "$drive" 2>/dev/null) || entry=
  if [ -n "$entry" ]; then
    case "$seen" in *" $entry "*) continue ;; esac
    seen="$seen$entry "
  fi
  printf '%s\n' "$drive"
done
''',
      limit: 64 * 1024,
      operationTimeout: const Duration(seconds: 12),
    ),
    allowMalformed: true,
  );

  final drives = <MpcDrive>[];
  for (final line in const LineSplitter().convert(raw)) {
    final path = line.trim();
    if (path.isEmpty) continue;
    drives.add(MpcDrive(path: path, label: _driveLabelFor(path)));
  }
  return drives;
}

Future<List<MpcFileEntry>> listMpcDirectory(
  String endpoint,
  String directoryPath,
) async {
  _validateRemoteDir(directoryPath);
  final device = _requireDevice(endpoint);
  final sftp = await device.openSftp();
  try {
    final items = await sftp.listdir(directoryPath);
    final entries = <MpcFileEntry>[];
    for (final item in items) {
      final name = item.filename;
      if (name == '.' || name == '..') continue;
      final fullPath = directoryPath == '/'
          ? '/$name'
          : p.posix.join(directoryPath, name);
      entries.add(
        MpcFileEntry(
          name: name,
          remotePath: fullPath,
          isDirectory: item.attr.isDirectory,
          sizeBytes: item.attr.size ?? 0,
          modifiedEpochSec: item.attr.modifyTime ?? 0,
        ),
      );
    }
    entries.sort((a, b) {
      if (a.isDirectory != b.isDirectory) return a.isDirectory ? -1 : 1;
      return a.name.toLowerCase().compareTo(b.name.toLowerCase());
    });
    return entries;
  } finally {
    sftp.close();
  }
}

Future<void> createMpcDirectory(
  String endpoint,
  String parentDir,
  String folderName,
) async {
  _validateRemoteDir(parentDir);
  _validateSingleName(folderName);
  final device = _requireDevice(endpoint);
  final sftp = await device.openSftp();
  try {
    final fullPath = p.posix.join(parentDir, folderName.trim());
    await sftp.mkdir(fullPath);
  } finally {
    sftp.close();
  }
}

Future<void> renameMpcEntry(
  String endpoint,
  String remotePath,
  String newName,
) async {
  _validateRemoteDir(remotePath);
  _validateSingleName(newName);
  final parent = p.posix.dirname(remotePath);
  final newPath = p.posix.join(parent, newName.trim());
  if (newPath == remotePath) return;
  final device = _requireDevice(endpoint);
  final sftp = await device.openSftp();
  try {
    await sftp.rename(remotePath, newPath);
  } catch (_) {
    await device.runShell(
      'mv ${_quote(remotePath)} ${_quote(newPath)}',
      limit: 4096,
      operationTimeout: const Duration(seconds: 15),
    );
  } finally {
    sftp.close();
  }
}

Future<void> deleteMpcEntry(
  String endpoint,
  MpcFileEntry entry,
) async {
  _validateRemoteDir(entry.remotePath);
  final segments = entry.remotePath.split('/').where((s) => s.isNotEmpty).toList();
  if (segments.length < 2) {
    throw const CoreError('Refusing to delete a top-level MPC mount root.');
  }
  final device = _requireDevice(endpoint);
  if (entry.isDirectory) {
    await device.runShell(
      'rm -rf ${_quote(entry.remotePath)}',
      limit: 4096,
      operationTimeout: const Duration(seconds: 30),
    );
  } else {
    final sftp = await device.openSftp();
    try {
      await sftp.remove(entry.remotePath);
    } finally {
      sftp.close();
    }
  }
}

Future<int> uploadMpcFiles({
  required String endpoint,
  required String targetDir,
  required List<({String name, String localPath})> files,
  void Function(int done, int total, String current)? onProgress,
}) async {
  _validateRemoteDir(targetDir);
  if (files.isEmpty) return 0;
  final device = _requireDevice(endpoint);
  final sftp = await device.openSftp();
  var uploaded = 0;
  try {
    for (var i = 0; i < files.length; i++) {
      final item = files[i];
      _validateSingleName(item.name);
      onProgress?.call(i, files.length, item.name);
      final bytes = await File(item.localPath).readAsBytes();
      final destPath = p.posix.join(targetDir, item.name);
      final tmpPath = '$destPath.tuiskindeck.tmp';
      try {
        final handle = await sftp.open(
          tmpPath,
          mode:
              SftpFileOpenMode.create |
              SftpFileOpenMode.write |
              SftpFileOpenMode.truncate,
        );
        try {
          await handle.writeBytes(bytes);
        } finally {
          await handle.close();
        }
        await device.runShell(
          'mv -f ${_quote(tmpPath)} ${_quote(destPath)}',
          limit: 4096,
          operationTimeout: const Duration(seconds: 20),
        );
      } catch (_) {
        try {
          await sftp.remove(tmpPath);
        } catch (_) {}
        rethrow;
      }
      uploaded++;
      onProgress?.call(i + 1, files.length, item.name);
    }
    return uploaded;
  } finally {
    sftp.close();
  }
}

Future<int> downloadMpcFiles({
  required String endpoint,
  required List<MpcFileEntry> files,
  String? destinationDir,
  void Function(int done, int total, String current)? onProgress,
}) async {
  final regularFiles = files.where((f) => !f.isDirectory).toList();
  if (regularFiles.isEmpty) return 0;
  final device = _requireDevice(endpoint);
  final sftp = await device.openSftp();
  final archive = (destinationDir == null && regularFiles.length > 1) ? Archive() : null;
  if (destinationDir != null) {
    await Directory(destinationDir).create(recursive: true);
  }
  String? singleMobilePath;
  var downloaded = 0;

  try {
    for (var i = 0; i < regularFiles.length; i++) {
      final entry = regularFiles[i];
      onProgress?.call(i, regularFiles.length, entry.name);
      final handle = await sftp.open(entry.remotePath);
      final Uint8List bytes;
      try {
        bytes = await handle.readBytes();
      } finally {
        await handle.close();
      }
      if (destinationDir != null) {
        await File(p.join(destinationDir, entry.name)).writeAsBytes(bytes, flush: true);
      } else if (archive != null) {
        archive.add(ArchiveFile.bytes(entry.name, bytes));
      } else {
        final tmpDir = await getTemporaryDirectory();
        singleMobilePath = p.join(tmpDir.path, entry.name);
        await File(singleMobilePath).writeAsBytes(bytes, flush: true);
      }
      downloaded++;
      onProgress?.call(i + 1, regularFiles.length, entry.name);
    }

    if (destinationDir == null && downloaded > 0) {
      if (archive != null) {
        final tmpDir = await getTemporaryDirectory();
        final zipPath = p.join(tmpDir.path, 'mpc_files.zip');
        await File(zipPath).writeAsBytes(ZipEncoder().encodeBytes(archive), flush: true);
        await SharePlus.instance.share(
          ShareParams(files: [XFile(zipPath, mimeType: 'application/zip')]),
        );
      } else if (singleMobilePath != null) {
        await SharePlus.instance.share(ShareParams(files: [XFile(singleMobilePath)]));
      }
    }
    return downloaded;
  } finally {
    sftp.close();
  }
}
