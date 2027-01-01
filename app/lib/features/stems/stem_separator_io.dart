// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/services.dart';
import 'package:path/path.dart' as p;
import 'package:path_provider/path_provider.dart';

import '../../core/lossless_json.dart' show CoreError;
import '../../mpc/mpc_file_transport.dart' as remote_mpc;
import '../../mpc/mpc_remote_models.dart';
import 'stem_models.dart';

const _stemsChannel = MethodChannel('tuiskindeck/stems');

class _DemucsCommand {
  const _DemucsCommand({
    required this.executable,
    required this.prefixArgs,
    required this.displayPath,
  });

  final String executable;
  final List<String> prefixArgs;
  final String displayPath;
}

Future<_DemucsCommand?> _findDemucsCommand() async {
  final candidates = <String>[];
  if (!Platform.isWindows) {
    candidates.addAll(const [
      '/opt/homebrew/bin/demucs',
      '/usr/local/bin/demucs',
    ]);
    final home = Platform.environment['HOME'];
    if (home != null && home.isNotEmpty) {
      candidates.add(p.join(home, '.local', 'bin', 'demucs'));
      final pyRoot = Directory(p.join(home, 'Library', 'Python'));
      if (await pyRoot.exists()) {
        try {
          final versions = await pyRoot
              .list(followLinks: false)
              .where((e) => e is Directory)
              .map((e) => e.path)
              .toList();
          versions.sort((a, b) => b.compareTo(a));
          for (final dir in versions) {
            candidates.add(p.join(dir, 'bin', 'demucs'));
          }
        } catch (_) {}
      }
    }
  }

  for (final candidate in candidates) {
    if (await File(candidate).exists()) {
      return _DemucsCommand(
        executable: candidate,
        prefixArgs: const [],
        displayPath: candidate,
      );
    }
  }

  try {
    final locator = Platform.isWindows ? 'where' : 'which';
    final res = await Process.run(locator, const ['demucs']);
    if (res.exitCode == 0) {
      final firstLine = (res.stdout as String)
          .split(RegExp(r'\r?\n'))
          .map((line) => line.trim())
          .firstWhere((line) => line.isNotEmpty, orElse: () => '');
      if (firstLine.isNotEmpty && await File(firstLine).exists()) {
        return _DemucsCommand(
          executable: firstLine,
          prefixArgs: const [],
          displayPath: firstLine,
        );
      }
    }
  } catch (_) {}

  final pythonBin = Platform.isWindows ? 'python' : 'python3';
  try {
    final res = await Process.run(pythonBin, const ['-m', 'demucs', '--help']);
    if (res.exitCode == 0) {
      return _DemucsCommand(
        executable: pythonBin,
        prefixArgs: const ['-m', 'demucs'],
        displayPath: '$pythonBin -m demucs',
      );
    }
  } catch (_) {}

  return null;
}

Future<StemEngineStatus> checkStemEngine() async {
  if (Platform.isIOS || Platform.isAndroid) {
    try {
      final result = await _stemsChannel.invokeMapMethod<String, dynamic>('status');
      if (result != null && result['available'] == true) {
        return StemEngineStatus(
          available: true,
          engineName: (result['engineName'] as String?) ?? 'On-Device CoreML',
          detail: (result['detail'] as String?) ?? 'CoreML stem model ready.',
          installHint: null,
        );
      }
    } on MissingPluginException {
      // Native mobile stem plugin is not registered yet.
    } on PlatformException {
      // Native mobile stem plugin reported unavailable.
    }
    return const StemEngineStatus(
      available: false,
      engineName: 'On-Device CoreML (not installed)',
      detail:
          'Run stem separation on your Mac (Demucs) or install a CoreML stem model when available.',
      installHint: null,
    );
  }

  final cmd = await _findDemucsCommand();
  if (cmd != null) {
    final osLabel = Platform.isMacOS ? 'macOS' : Platform.operatingSystem;
    return StemEngineStatus(
      available: true,
      engineName: 'Demucs ($osLabel)',
      detail: cmd.displayPath,
      installHint: null,
    );
  }

  return StemEngineStatus(
    available: false,
    engineName: 'Demucs not installed',
    detail:
        'Install Demucs on this computer to split WAV/MP3 files into Vocals, Drums, Bass & Other '
        'and upload them straight back to your MPC.',
    installHint: Platform.isMacOS
        ? 'brew install pipx ffmpeg && pipx install demucs'
        : 'pip install demucs',
  );
}

void _checkCancelled(BatchCancelToken? cancelToken) {
  if (cancelToken?.isCancelled ?? false) {
    throw const MpcTransferCancelled();
  }
}

final RegExp _tqdmPercentPattern = RegExp(r'(\d{1,3})%\|');

Future<void> _runDemucs({
  required _DemucsCommand cmd,
  required String inputPath,
  required String outDir,
  required StemQuality quality,
  required double progressStart,
  required double progressSpan,
  void Function(String status, double? progress)? onProgress,
  BatchCancelToken? cancelToken,
}) async {
  _checkCancelled(cancelToken);
  onProgress?.call('Separating stems with ${quality.modelName}…', progressStart);

  final args = <String>[
    ...cmd.prefixArgs,
    '-n',
    quality.modelName,
    '--out',
    outDir,
    inputPath,
  ];

  final process = await Process.start(cmd.executable, args);
  final recentLines = <String>[];
  var cancelled = false;

  void handleChunk(String chunk) {
    for (final raw in chunk.split(RegExp(r'[\r\n]+'))) {
      final line = raw.trim();
      if (line.isEmpty) continue;
      recentLines.add(line);
      if (recentLines.length > 20) {
        recentLines.removeAt(0);
      }
      final match = _tqdmPercentPattern.firstMatch(line);
      if (match != null) {
        final pct = int.tryParse(match.group(1) ?? '');
        if (pct != null) {
          final clamped = (pct / 100.0).clamp(0.0, 1.0);
          onProgress?.call(
            'Separating stems (${pct.clamp(0, 100)}%)…',
            progressStart + clamped * progressSpan,
          );
        }
      }
    }
  }

  final stdoutSub = process.stdout.transform(utf8.decoder).listen(handleChunk);
  final stderrSub = process.stderr.transform(utf8.decoder).listen(handleChunk);

  final cancelPoller = Timer.periodic(const Duration(milliseconds: 250), (timer) {
    if (cancelToken?.isCancelled ?? false) {
      cancelled = true;
      timer.cancel();
      process.kill(ProcessSignal.sigterm);
    }
  });

  try {
    final exitCode = await process.exitCode;
    if (cancelled || (cancelToken?.isCancelled ?? false)) {
      throw const MpcTransferCancelled();
    }
    if (exitCode != 0) {
      final detail = recentLines.isEmpty ? 'exit code $exitCode' : recentLines.last;
      throw CoreError('Demucs separation failed ($detail).');
    }
  } finally {
    cancelPoller.cancel();
    await stdoutSub.cancel();
    await stderrSub.cancel();
  }
}

Future<Directory> _locateDemucsOutputDir(
  String outDir,
  StemQuality quality,
  String inputPath,
) async {
  final modelDir = Directory(p.join(outDir, quality.modelName));
  final expected = Directory(p.join(modelDir.path, p.basenameWithoutExtension(inputPath)));
  if (await expected.exists()) {
    return expected;
  }
  if (await modelDir.exists()) {
    await for (final entity in modelDir.list(followLinks: false)) {
      if (entity is Directory) {
        final hasVocals = await File(p.join(entity.path, 'vocals.wav')).exists();
        final hasDrums = await File(p.join(entity.path, 'drums.wav')).exists();
        if (hasVocals || hasDrums) {
          return entity;
        }
      }
    }
  }
  throw const CoreError('Demucs finished but no output stem files were found.');
}

Future<StemSeparationResult> separateMpcAudioToStems({
  required String endpoint,
  required MpcFileEntry entry,
  Set<StemTrack> selectedStems = const {
    StemTrack.vocals,
    StemTrack.drums,
    StemTrack.bass,
    StemTrack.other,
  },
  StemQuality quality = StemQuality.fast,
  bool createSubfolder = true,
  void Function(String status, double? progress)? onProgress,
  BatchCancelToken? cancelToken,
}) async {
  if (selectedStems.isEmpty) {
    throw const CoreError('Select at least one stem to extract.');
  }

  final status = await checkStemEngine();
  if (!status.available) {
    throw CoreError('${status.engineName}. ${status.detail}');
  }

  final cmd = await _findDemucsCommand();
  if (cmd == null) {
    throw CoreError('${status.engineName}. ${status.detail}');
  }

  final stopwatch = Stopwatch()..start();
  final tempRoot = await getTemporaryDirectory();
  final workDir = Directory(
    p.join(tempRoot.path, 'tuiskindeck_stems_${DateTime.now().millisecondsSinceEpoch}'),
  );

  try {
    await workDir.create(recursive: true);
    final inputDir = Directory(p.join(workDir.path, 'input'));
    final outDir = Directory(p.join(workDir.path, 'out'));
    final stageDir = Directory(p.join(workDir.path, 'staged'));
    await inputDir.create(recursive: true);
    await outDir.create(recursive: true);
    await stageDir.create(recursive: true);

    final localInput = p.join(inputDir.path, entry.name);
    onProgress?.call('Downloading ${entry.name} from MPC…', 0.0);
    await remote_mpc.downloadMpcFileToLocal(
      endpoint: endpoint,
      entry: entry,
      localPath: localInput,
      onProgress: (progress) {
        final frac = progress.fraction;
        onProgress?.call(
          'Downloading ${entry.name} from MPC…',
          frac == null ? null : frac * 0.25,
        );
      },
      cancelToken: cancelToken,
    );

    _checkCancelled(cancelToken);

    await _runDemucs(
      cmd: cmd,
      inputPath: localInput,
      outDir: outDir.path,
      quality: quality,
      progressStart: 0.25,
      progressSpan: 0.50,
      onProgress: onProgress,
      cancelToken: cancelToken,
    );

    _checkCancelled(cancelToken);

    final stemDir = await _locateDemucsOutputDir(outDir.path, quality, localInput);
    final baseName = p.posix.basenameWithoutExtension(entry.name);
    final parentDir = p.posix.dirname(entry.remotePath);
    final subfolderName = '${baseName}_Stems';
    final destDir = createSubfolder ? p.posix.join(parentDir, subfolderName) : parentDir;

    if (createSubfolder) {
      remote_mpc.validateMpcName(subfolderName);
    }

    final stagedPaths = <String>[];
    final stemRemotePaths = <StemTrack, String>{};
    for (final track in StemTrack.values) {
      if (!selectedStems.contains(track)) continue;
      final generated = File(p.join(stemDir.path, '${track.demucsName}.wav'));
      if (!await generated.exists()) {
        throw CoreError('Expected stem file "${track.demucsName}.wav" was not generated.');
      }
      final fileName = '$baseName${track.fileSuffix}.wav';
      remote_mpc.validateMpcName(fileName);
      final stagedPath = p.join(stageDir.path, fileName);
      await generated.copy(stagedPath);
      stagedPaths.add(stagedPath);
      stemRemotePaths[track] = p.posix.join(destDir, fileName);
    }

    _checkCancelled(cancelToken);

    if (createSubfolder) {
      onProgress?.call('Creating $subfolderName on MPC…', 0.75);
      final existing = await remote_mpc.statMpcEntry(endpoint, destDir);
      if (existing == null) {
        await remote_mpc.createMpcDirectory(endpoint, parentDir, subfolderName);
      }
    }

    onProgress?.call('Uploading stems to MPC…', 0.75);
    await remote_mpc.uploadLocalPathsToMpc(
      endpoint: endpoint,
      targetDir: destDir,
      localPaths: stagedPaths,
      onProgress: (progress) {
        final frac = progress.fraction;
        onProgress?.call(
          'Uploading stems to MPC…',
          frac == null ? null : 0.75 + frac * 0.25,
        );
      },
      cancelToken: cancelToken,
    );

    stopwatch.stop();
    onProgress?.call('Complete', 1.0);
    return StemSeparationResult(
      stemPaths: stemRemotePaths,
      destinationDir: destDir,
      durationMs: stopwatch.elapsedMilliseconds,
    );
  } finally {
    try {
      if (await workDir.exists()) {
        await workDir.delete(recursive: true);
      }
    } catch (_) {}
  }
}

Future<StemSeparationResult> separateLocalAudioToStems({
  required String localFilePath,
  Set<StemTrack> selectedStems = const {
    StemTrack.vocals,
    StemTrack.drums,
    StemTrack.bass,
    StemTrack.other,
  },
  StemQuality quality = StemQuality.fast,
  bool createSubfolder = true,
  void Function(String status, double? progress)? onProgress,
  BatchCancelToken? cancelToken,
}) async {
  if (selectedStems.isEmpty) {
    throw const CoreError('Select at least one stem to extract.');
  }

  final sourceFile = File(localFilePath);
  if (!await sourceFile.exists()) {
    throw CoreError('Audio file not found: $localFilePath');
  }

  final status = await checkStemEngine();
  if (!status.available) {
    throw CoreError('${status.engineName}. ${status.detail}');
  }

  final cmd = await _findDemucsCommand();
  if (cmd == null) {
    throw CoreError('${status.engineName}. ${status.detail}');
  }

  final stopwatch = Stopwatch()..start();
  final tempRoot = await getTemporaryDirectory();
  final workDir = Directory(
    p.join(tempRoot.path, 'tuiskindeck_stems_${DateTime.now().millisecondsSinceEpoch}'),
  );

  try {
    await workDir.create(recursive: true);
    final outDir = Directory(p.join(workDir.path, 'out'));
    await outDir.create(recursive: true);

    await _runDemucs(
      cmd: cmd,
      inputPath: localFilePath,
      outDir: outDir.path,
      quality: quality,
      progressStart: 0.0,
      progressSpan: 0.90,
      onProgress: onProgress,
      cancelToken: cancelToken,
    );

    _checkCancelled(cancelToken);

    final stemDir = await _locateDemucsOutputDir(outDir.path, quality, localFilePath);
    final parentDir = p.dirname(localFilePath);
    final baseName = p.basenameWithoutExtension(localFilePath);
    final destDir = createSubfolder ? p.join(parentDir, '${baseName}_Stems') : parentDir;
    await Directory(destDir).create(recursive: true);

    final tracks = StemTrack.values.where(selectedStems.contains).toList();
    final stemLocalPaths = <StemTrack, String>{};
    for (var i = 0; i < tracks.length; i++) {
      _checkCancelled(cancelToken);
      final track = tracks[i];
      final generated = File(p.join(stemDir.path, '${track.demucsName}.wav'));
      if (!await generated.exists()) {
        throw CoreError('Expected stem file "${track.demucsName}.wav" was not generated.');
      }
      final fileName = '$baseName${track.fileSuffix}.wav';
      final destPath = p.join(destDir, fileName);
      onProgress?.call('Saving $fileName…', 0.90 + ((i + 1) / tracks.length) * 0.10);
      await generated.copy(destPath);
      stemLocalPaths[track] = destPath;
    }

    stopwatch.stop();
    onProgress?.call('Complete', 1.0);
    return StemSeparationResult(
      stemPaths: stemLocalPaths,
      destinationDir: destDir,
      durationMs: stopwatch.elapsedMilliseconds,
    );
  } finally {
    try {
      if (await workDir.exists()) {
        await workDir.delete(recursive: true);
      }
    } catch (_) {}
  }
}
