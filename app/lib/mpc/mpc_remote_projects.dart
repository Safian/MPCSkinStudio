// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:convert';
import 'dart:io';

import 'package:archive/archive.dart';
import 'package:archive/archive_io.dart' show ZipFileEncoder;
import 'package:file_picker/file_picker.dart';
import 'package:flutter/foundation.dart' show compute, Uint8List;
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;
import 'package:path_provider/path_provider.dart';
import 'package:share_plus/share_plus.dart';

import '../core/lossless_json.dart' show CoreError;
import '../core/studio_log.dart';
import '../core/wav_envelope.dart';
import '../core/wav_processor.dart';
import '../core/wav_summary.dart';
import 'lan_device.dart';
import 'lan_dialog.dart';
import 'lan_sessions.dart';
import 'mpc_file_transport.dart' as transport;
import 'mpc_remote_models.dart';
import 'remote_screen_page.dart';
import 'remote_screen_settings.dart';
import 'hardware_panel.dart';
import 'xl_remote_view.dart';

export 'remote_screen_page.dart' show showRemoteScreen;
export 'mpc_file_transport.dart'
    show
        checkMpcOpenFiles,
        copyMpcEntries,
        createMpcDirectory,
        deleteMpcEntries,
        downloadMpcEntriesToLocal,
        downloadMpcFileToLocal,
        formatMpcRemoteError,
        getMpcTransportMode,
        listMpcDirectory,
        listMpcDrives,
        moveMpcEntries,
        probeMpcTransport,
        renameMpcEntry,
        resolveMpcStartDir,
        searchMpcDirectory,
        statMpcEntry,
        uploadLocalFileToMpc,
        uploadLocalPathsToMpc,
        validateMpcName;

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

Widget buildMpcRemoteControlPage(
  String endpoint, {
  String? deviceName,
  List<Widget> headerActions = const [],
}) {
  final session = _requireSession(endpoint);
  Widget hardware(
    Widget screen, {
    required VoidCallback onFullScreen,
    required VoidCallback onClose,
    required ValueChanged<bool> onActive,
  }) => HardwarePanel(
    key: ValueKey(session.address.endpoint),
    device: session.device,
    screen: screen,
    deviceName: deviceName ?? session.displayName,
    onFullScreen: onFullScreen,
    onClose: onClose,
    onActive: onActive,
  );
  // The MPC's own screen sharing first; the SSH capture stays for MPCs where it is off or missing.
  return RemoteScreenPage(
    key: ValueKey('remote-screen-${session.address.endpoint}'),
    host: session.address.host,
    shared: session.screenFor,
    deviceName: deviceName ?? session.displayName,
    headerActions: headerActions,
    settings: () async => parseRemoteScreenSettings(
      utf8.decode(
        await session.device.runShell(
          remoteScreenSettingsCommand,
          limit: 4096,
          operationTimeout: const Duration(seconds: 8),
        ),
        allowMalformed: true,
      ),
    ),
    overlay: session.device.watchOverlay,
    pluginTap: session.device.remoteTap,
    pluginDrag: session.device.remoteDrag,
    hardware: hardware,
    switchOn: () async {
      await session.device.runShell(
        remoteScreenEnableCommand,
        limit: 4096,
        operationTimeout: const Duration(seconds: 60),
      );
    },
    fallback: (back, notice) => XlRemoteView(
      notice: notice,
      endpoint: session.device.peer,
      frames: session.device.watchXlScreen,
      onTap: session.device.remoteTap,
      onDrag: session.device.remoteDrag,
      deviceName: deviceName ?? session.displayName,
      headerActions: headerActions,
      hardware: hardware,
      actions: [back],
    ),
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
  await newFromMpcLan(context, startAdding: true, prefill: MpcAddress(host, port, 'root'));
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

Future<List<MpcRemoteSample>> listProjectSamples(String endpoint, MpcRemoteProject project) async {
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

/// Length and root note of one sample, read from its chunk headers only.
Future<WavSummary?> readMpcSampleSummary(String endpoint, MpcRemoteSample sample) =>
    transport.withMpcFileReader(
      endpoint,
      sample.remotePath,
      (read) => readWavSummary(sample.sizeBytes, read),
    );

Future<BatchRunProgress> batchProcessSamples({
  required String endpoint,
  required List<MpcRemoteSample> samples,
  required List<SampleProcessOp> ops,
  required BatchCancelToken cancelToken,
  bool keepOriginals = true,
  void Function(BatchRunProgress)? onProgress,
}) async {
  _requireDevice(endpoint);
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

  final work = await Directory.systemTemp.createTemp('tuiskindeck_batch_');
  final workFile = p.join(work.path, 'sample.wav');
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
        final originalBytes = await _readSample(endpoint, sample, workFile);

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

        await File(workFile).writeAsBytes(result.bytes, flush: true);
        // A failed copy throws, so a file without its copy is left untouched.
        if (keepOriginals) await transport.keepMpcOriginal(endpoint, sample.remotePath);
        await transport.uploadLocalFileToMpc(
          endpoint: endpoint,
          localPath: workFile,
          remotePath: sample.remotePath,
        );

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
    await _deleteQuietly(work);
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
  _requireDevice(endpoint);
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

  final work = await Directory.systemTemp.createTemp('tuiskindeck_export_');
  final workFile = p.join(work.path, 'sample.wav');
  try {
    for (final sample in samples) {
      if (cancelToken.isCancelled) {
        final finalProgress = snapshot(null, cancelled: true);
        onProgress?.call(finalProgress);
        return finalProgress;
      }

      onProgress?.call(snapshot(sample.name));
      try {
        final bytes = await _readSample(endpoint, sample, workFile);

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
    await _deleteQuietly(work);
  }
}

Future<Uint8List> _readSample(String endpoint, MpcRemoteSample sample, String workFile) async {
  await transport.downloadMpcFileToLocal(
    endpoint: endpoint,
    entry: MpcFileEntry(
      name: sample.name,
      remotePath: sample.remotePath,
      isDirectory: false,
      sizeBytes: sample.sizeBytes,
      modifiedEpochSec: sample.modifiedEpochSec,
    ),
    localPath: workFile,
  );
  return File(workFile).readAsBytes();
}

Future<void> _deleteQuietly(Directory directory) async {
  try {
    await directory.delete(recursive: true);
  } catch (_) {
    // Best-effort temporary file cleanup.
  }
}

Future<({String path, String suggestedName, int count})?> _prepareMpcDownloadBundle({
  required String endpoint,
  required List<MpcFileEntry> entries,
  void Function(MpcTransferProgress progress)? onProgress,
  BatchCancelToken? cancelToken,
}) async {
  final tmp = await getTemporaryDirectory();
  final stamp = DateTime.now().millisecondsSinceEpoch;
  final dir = Directory(p.join(tmp.path, 'mpc_share_$stamp'));
  final count = await transport.downloadMpcEntriesToLocal(
    endpoint: endpoint,
    entries: entries,
    destinationDir: dir.path,
    onProgress: onProgress,
    cancelToken: cancelToken,
  );
  if (count == 0) return null;
  if (entries.length == 1 && !entries.first.isDirectory) {
    final name = entries.first.name;
    return (path: p.join(dir.path, name), suggestedName: name, count: count);
  }
  final zipName = entries.length == 1 ? '${entries.first.name}.zip' : 'mpc_files_$stamp.zip';
  final zipPath = p.join(tmp.path, zipName);
  await ZipFileEncoder().zipDirectory(dir, filename: zipPath);
  return (path: zipPath, suggestedName: zipName, count: count);
}

/// Mobile: downloads into a temporary folder and opens the share sheet
/// (one file as is, several files or folders as a ZIP).
Future<int> downloadMpcEntriesForSharing({
  required String endpoint,
  required List<MpcFileEntry> entries,
  void Function(MpcTransferProgress progress)? onProgress,
  BatchCancelToken? cancelToken,
}) async {
  final bundle = await _prepareMpcDownloadBundle(
    endpoint: endpoint,
    entries: entries,
    onProgress: onProgress,
    cancelToken: cancelToken,
  );
  if (bundle == null) return 0;
  await SharePlus.instance.share(ShareParams(files: [XFile(bundle.path)]));
  return bundle.count;
}

/// Mobile: downloads into a temporary folder and opens the OS "Save to Files"
/// picker so the user can save directly to Files / iCloud Drive / Downloads.
Future<bool> saveMpcEntriesToFiles({
  required String endpoint,
  required List<MpcFileEntry> entries,
  void Function(MpcTransferProgress progress)? onProgress,
  BatchCancelToken? cancelToken,
}) async {
  final bundle = await _prepareMpcDownloadBundle(
    endpoint: endpoint,
    entries: entries,
    onProgress: onProgress,
    cancelToken: cancelToken,
  );
  if (bundle == null) return false;
  final bytes = await File(bundle.path).readAsBytes();
  final saved = await FilePicker.platform.saveFile(
    dialogTitle: 'Save ${bundle.suggestedName}',
    fileName: bundle.suggestedName,
    bytes: bytes,
  );
  return saved != null;
}

/// Downloads [entry] into a cache folder for audio preview and returns the
/// local path. A repeated preview of an unchanged file reuses the cache.
Future<String> prepareMpcPreviewFile({
  required String endpoint,
  required MpcFileEntry entry,
  void Function(MpcTransferProgress progress)? onProgress,
  BatchCancelToken? cancelToken,
}) async {
  const maxBytes = 256 * 1024 * 1024;
  if (entry.sizeBytes > maxBytes) {
    throw const CoreError('This file is larger than 256 MB. Download it to preview it.');
  }
  final tmp = await getTemporaryDirectory();
  final key =
      '${entry.remotePath.hashCode.toUnsigned(32).toRadixString(16)}_${entry.sizeBytes}_${entry.modifiedEpochSec}';
  final path = p.join(tmp.path, 'mpc_preview', key, entry.name);
  if (await File(path).exists()) return path;
  final previewRoot = Directory(p.join(tmp.path, 'mpc_preview'));
  if (await previewRoot.exists()) {
    try {
      await previewRoot.delete(recursive: true);
    } catch (_) {}
  }
  await transport.downloadMpcFileToLocal(
    endpoint: endpoint,
    entry: entry,
    localPath: path,
    onProgress: onProgress,
    cancelToken: cancelToken,
  );
  return path;
}

/// Best-effort read of an existing MPC WAV file's format, BPM, and Root Note
/// metadata (reusing the preview cache so repeated opens are instant).
Future<WavFormatInfo?> inspectMpcWavInfo(String endpoint, MpcRemoteSample sample) async {
  final analyzed = await analyzeMpcWav(endpoint, sample);
  return analyzed?.info;
}

({WavFormatInfo info, WavAnalysisResult analysis, WavSamples? samples}) _parseAndAnalyzeWavBytes(
  (Uint8List, bool) request,
) {
  final (bytes, withSamples) = request;
  final wav = WavFile.parse(bytes);
  final analysis = analyzeWavBytes(bytes);
  final samples = withSamples ? decodeWavSamples(bytes) : null;
  return (info: wav.info, analysis: analysis, samples: samples);
}

/// Reads an MPC WAV file's existing metadata AND runs pure-Dart BPM/Key
/// detection off the UI thread (reusing the preview cache when unchanged).
/// [withSamples] also returns the audio, for a waveform.
Future<({WavFormatInfo info, WavAnalysisResult analysis, WavSamples? samples})?> analyzeMpcWav(
  String endpoint,
  MpcRemoteSample sample, {
  bool withSamples = false,
}) async {
  const maxInspectBytes = 32 * 1024 * 1024;
  if (sample.sizeBytes > maxInspectBytes) return null;
  try {
    final stat = await transport.statMpcEntry(endpoint, sample.remotePath);
    if (stat != null && stat.sizeBytes > maxInspectBytes) return null;
    final entry =
        stat ??
        MpcFileEntry(
          name: sample.name,
          remotePath: sample.remotePath,
          isDirectory: false,
          sizeBytes: sample.sizeBytes,
          modifiedEpochSec: DateTime.now().millisecondsSinceEpoch ~/ 1000,
        );
    final localPath = await prepareMpcPreviewFile(endpoint: endpoint, entry: entry);
    final bytes = await File(localPath).readAsBytes();
    return await compute(_parseAndAnalyzeWavBytes, (bytes, withSamples));
  } catch (_) {
    return null;
  }
}
