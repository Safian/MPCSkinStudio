// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter/services.dart';

import '../core/lossless_json.dart' show CoreError;
import '../mpc/mpc_remote_models.dart';

class CommanderAudioState {
  const CommanderAudioState({
    this.playing = false,
    this.positionMs = 0,
    this.durationMs = 0,
    this.filePath,
  });

  final bool playing;
  final int positionMs;
  final int durationMs;
  final String? filePath;
}

const _channel = MethodChannel('tuiskindeck/commander');

bool get _nativeChannel => Platform.isMacOS || Platform.isIOS;

/// Host integration for the MPC File Commander: audio editors, "Open With"
/// and audio preview. macOS and iOS use a native channel; Windows and Linux
/// fall back to the shell.
class CommanderHostBridge {
  CommanderHostBridge();

  bool get audioPreviewSupported => true;
  bool get canOpenWithApps => Platform.isMacOS;

  Future<List<MpcEditorApp>> listAudioEditors() async {
    const systemDefault = MpcEditorApp(
      name: 'System default',
      subtitle: 'Opens with the app your system uses for this file type',
      isDefault: true,
    );
    if (Platform.isMacOS) {
      try {
        final raw = await _channel.invokeListMethod<Map<Object?, Object?>>('listAudioEditors') ?? const [];
        return [
          for (final row in raw)
            MpcEditorApp(
              name: '${row['name']}',
              path: row['path'] as String?,
              subtitle: row['subtitle'] as String?,
              isAkaiMpc: row['isAkaiMpc'] == true,
              isBuiltInTrimmer: row['isBuiltInTrimmer'] == true,
            ),
          systemDefault,
        ];
      } on PlatformException {
        return const [systemDefault];
      }
    }
    return const [systemDefault];
  }

  Future<MpcEditorApp?> chooseApplication() async {
    if (!Platform.isMacOS) return null;
    final row = await _channel.invokeMapMethod<Object?, Object?>('chooseApplication');
    if (row == null) return null;
    return MpcEditorApp(name: '${row['name']}', path: row['path'] as String?);
  }

  Future<bool> openFileWithApp(String filePath, {String? appPath}) async {
    try {
      if (Platform.isMacOS) {
        return await _channel.invokeMethod<bool>('openFileWithApp', {
              'filePath': filePath,
              'appPath': appPath,
            }) ??
            false;
      }
      if (Platform.isWindows) {
        final result = appPath == null
            ? await Process.run('rundll32', ['url.dll,FileProtocolHandler', filePath])
            : await Process.run(appPath, [filePath]);
        return result.exitCode == 0;
      }
      if (Platform.isLinux) {
        final result = await Process.run(appPath ?? 'xdg-open', [filePath]);
        return result.exitCode == 0;
      }
    } on PlatformException catch (error) {
      throw CoreError('Could not open the file: ${error.message ?? error.code}');
    } catch (error) {
      throw CoreError('Could not open the file: $error');
    }
    return false;
  }

  Future<void> revealInFinder(String filePath) async {
    if (Platform.isMacOS) {
      await _channel.invokeMethod<void>('revealInFinder', {'filePath': filePath});
    } else if (Platform.isWindows) {
      await Process.run('explorer', ['/select,', filePath]);
    } else if (Platform.isLinux) {
      await Process.run('xdg-open', [File(filePath).parent.path]);
    }
  }

  // -- Audio preview --------------------------------------------------------

  Process? _process;
  final Stopwatch _clock = Stopwatch();
  int _fallbackDurationMs = 0;
  String? _fallbackPath;

  Future<int> audioPlay(String filePath) async {
    if (_nativeChannel) {
      try {
        final map = await _channel.invokeMapMethod<String, Object?>('audioPlay', {'filePath': filePath});
        return (map?['durationMs'] as int?) ?? 0;
      } on PlatformException catch (error) {
        throw CoreError(error.message ?? 'This audio file cannot be previewed.');
      }
    }
    await audioStop();
    try {
      if (Platform.isLinux) {
        for (final player in const [
          ['ffplay', '-nodisp', '-autoexit', '-loglevel', 'quiet'],
          ['paplay'],
          ['aplay', '-q'],
        ]) {
          try {
            _process = await Process.start(player.first, [...player.skip(1), filePath]);
            break;
          } on ProcessException {
            continue;
          }
        }
        if (_process == null) {
          throw const CoreError('Install ffmpeg (ffplay) or PulseAudio (paplay) to preview audio on Linux.');
        }
      } else if (Platform.isWindows) {
        if (!filePath.toLowerCase().endsWith('.wav')) {
          throw const CoreError('Audio preview on Windows supports WAV files only.');
        }
        // The path goes in through the environment: PowerShell also reads typographic quotes
        // as string delimiters, so a file name inside the script could run as code.
        _process = await Process.start(
          'powershell',
          ['-NoProfile', '-Command', r'(New-Object Media.SoundPlayer $env:TSD_WAV).PlaySync()'],
          environment: {'TSD_WAV': filePath},
        );
      } else {
        throw const CoreError('Audio preview is not available on this platform.');
      }
    } on ProcessException {
      throw const CoreError('No audio player is available on this computer.');
    }
    _fallbackPath = filePath;
    _fallbackDurationMs = _wavDurationMs(filePath);
    _clock
      ..reset()
      ..start();
    final started = _process!;
    unawaited(
      started.exitCode.then((_) {
        // A player that was replaced may exit after the next one started.
        if (!identical(_process, started)) return;
        _clock.stop();
        _process = null;
      }),
    );
    return _fallbackDurationMs;
  }

  int _wavDurationMs(String path) {
    try {
      final file = File(path);
      final fileLength = file.lengthSync();
      if (fileLength < 12) return 0;
      final raf = file.openSync();
      try {
        final riffHead = raf.readSync(12);
        if (riffHead.length < 12 ||
            String.fromCharCodes(riffHead.sublist(0, 4)) != 'RIFF' ||
            String.fromCharCodes(riffHead.sublist(8, 12)) != 'WAVE') {
          return 0;
        }
        var byteRate = 0;
        int? dataSize;
        var offset = 12;
        while (offset + 8 <= fileLength) {
          raf.setPositionSync(offset);
          final chunkHead = raf.readSync(8);
          if (chunkHead.length < 8) break;
          final chunkId = String.fromCharCodes(chunkHead.sublist(0, 4));
          final chunkSize = ByteData.sublistView(chunkHead).getUint32(4, Endian.little);
          final chunkDataOffset = offset + 8;
          final available = fileLength - chunkDataOffset;
          if (chunkId == 'fmt ' && chunkSize >= 16 && available >= 16) {
            final fmtBytes = raf.readSync(16);
            if (fmtBytes.length >= 16) {
              byteRate = ByteData.sublistView(fmtBytes).getUint32(8, Endian.little);
            }
          } else if (chunkId == 'data') {
            dataSize = chunkSize <= available ? chunkSize : available;
          }
          if (byteRate > 0 && dataSize != null) break;
          final nextOffset = chunkDataOffset + chunkSize + (chunkSize.isOdd ? 1 : 0);
          if (nextOffset <= offset || nextOffset > fileLength) break;
          offset = nextOffset;
        }
        if (byteRate == 0) return 0;
        final effectiveDataBytes = dataSize ?? (fileLength > 44 ? fileLength - 44 : 0);
        if (effectiveDataBytes <= 0) return 0;
        return (effectiveDataBytes * 1000 / byteRate).round();
      } finally {
        raf.closeSync();
      }
    } catch (_) {
      return 0;
    }
  }

  Future<void> audioPause() async {
    if (_nativeChannel) return _channel.invokeMethod<void>('audioPause');
  }

  Future<void> audioResume() async {
    if (_nativeChannel) return _channel.invokeMethod<void>('audioResume');
  }

  Future<void> audioStop() async {
    if (_nativeChannel) return _channel.invokeMethod<void>('audioStop');
    _process?.kill();
    _process = null;
    _clock
      ..stop()
      ..reset();
    _fallbackPath = null;
  }

  Future<void> audioSeek(int positionMs) async {
    if (_nativeChannel) {
      await _channel.invokeMethod<void>('audioSeek', {'positionMs': positionMs});
    }
  }

  Future<CommanderAudioState> audioState() async {
    if (_nativeChannel) {
      final map = await _channel.invokeMapMethod<String, Object?>('audioState');
      if (map == null) return const CommanderAudioState();
      return CommanderAudioState(
        playing: map['playing'] == true,
        positionMs: (map['positionMs'] as int?) ?? 0,
        durationMs: (map['durationMs'] as int?) ?? 0,
        filePath: map['filePath'] as String?,
      );
    }
    final running = _process != null;
    return CommanderAudioState(
      playing: running,
      positionMs: _clock.elapsedMilliseconds.clamp(0, _fallbackDurationMs == 0 ? 1 << 30 : _fallbackDurationMs),
      durationMs: _fallbackDurationMs,
      filePath: _fallbackPath,
    );
  }
}

final CommanderHostBridge commanderBridge = CommanderHostBridge();
