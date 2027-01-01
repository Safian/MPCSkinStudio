// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:file_picker/file_picker.dart';
import 'package:path/path.dart' as p;
import 'package:path_provider/path_provider.dart';
import 'package:share_plus/share_plus.dart';

import '../core/studio_log.dart';

class _RecordedFrame {
  const _RecordedFrame(this.fileName, this.timestampMs);

  final String fileName;
  final int timestampMs;
}

class MpcScreenRecorder {
  Directory? _sessionDir;
  final Stopwatch _watch = Stopwatch();
  final List<_RecordedFrame> _frames = [];
  Future<void> _writeChain = Future<void>.value();
  bool _recording = false;
  bool _stopping = false;
  int _seq = 0;

  bool get isRecording => _recording && !_stopping;
  Duration get elapsed => _watch.elapsed;
  int get frameCount => _frames.length;

  Future<void> start() async {
    if (_recording) return;
    final tmpRoot = await getTemporaryDirectory();
    final dir = Directory(
      p.join(tmpRoot.path, 'mpc_rec_${DateTime.now().millisecondsSinceEpoch}'),
    );
    await dir.create(recursive: true);
    _sessionDir = dir;
    _frames.clear();
    _seq = 0;
    _stopping = false;
    _recording = true;
    _watch
      ..reset()
      ..start();
    StudioLog.info('remote', 'MpcScreenRecorder started in ${dir.path}');
  }

  Future<void> addFrame(Uint8List pngBytes) {
    if (!isRecording || _sessionDir == null) return Future<void>.value();
    final dir = _sessionDir!;
    final tsMs = _watch.elapsedMilliseconds;
    final idx = ++_seq;
    final fileName = 'frame_${idx.toString().padLeft(6, '0')}.png';
    final run = _writeChain.then((_) async {
      if (_stopping && !_recording) return;
      await File(p.join(dir.path, fileName)).writeAsBytes(pngBytes, flush: false);
      _frames.add(_RecordedFrame(fileName, tsMs));
    });
    _writeChain = run.catchError((Object _) {});
    return run;
  }

  Future<({String path, String extension})?> stopAndFinalize() async {
    if (!_recording) return null;
    _stopping = true;
    _recording = false;
    _watch.stop();
    final totalMs = _watch.elapsedMilliseconds;
    await _writeChain;

    final dir = _sessionDir;
    if (dir == null || _frames.isEmpty) {
      await _cleanupDir(dir);
      _sessionDir = null;
      return null;
    }

    final ffmpeg = await _findFfmpeg();
    if (ffmpeg != null) {
      final mp4Path = await _encodeWithFfmpeg(ffmpeg, dir, totalMs);
      if (mp4Path != null) {
        await _deleteFrames(dir);
        return (path: mp4Path, extension: 'mp4');
      }
    }

    final aviPath = await _encodeMpngAvi(dir, totalMs);
    await _deleteFrames(dir);
    return (path: aviPath, extension: 'avi');
  }

  Future<void> dispose() async {
    _recording = false;
    _stopping = true;
    _watch.stop();
    await _writeChain;
    await _cleanupDir(_sessionDir);
    _sessionDir = null;
  }

  static Future<String?> saveOrShareCapture({
    Uint8List? bytes,
    String? sourceFilePath,
    required String suggestedFileName,
    required String mimeType,
  }) async {
    final isDesktopOs = Platform.isMacOS || Platform.isWindows || Platform.isLinux;
    if (isDesktopOs) {
      final dest = await FilePicker.platform.saveFile(
        dialogTitle: 'Save $suggestedFileName',
        fileName: suggestedFileName,
      );
      if (dest == null) return null;
      if (bytes != null) {
        await File(dest).writeAsBytes(bytes, flush: true);
      } else if (sourceFilePath != null) {
        await File(sourceFilePath).copy(dest);
      }
      return dest;
    }

    String sharePath;
    if (sourceFilePath != null) {
      sharePath = sourceFilePath;
    } else if (bytes != null) {
      final tmp = await getTemporaryDirectory();
      sharePath = p.join(tmp.path, suggestedFileName);
      await File(sharePath).writeAsBytes(bytes, flush: true);
    } else {
      return null;
    }
    await SharePlus.instance.share(
      ShareParams(files: [XFile(sharePath, mimeType: mimeType)]),
    );
    return 'Shared';
  }

  Future<String?> _findFfmpeg() async {
    if (!Platform.isWindows) {
      for (final candidate in const ['/opt/homebrew/bin/ffmpeg', '/usr/local/bin/ffmpeg']) {
        if (await File(candidate).exists()) return candidate;
      }
    }
    try {
      final result = await Process.run(
        Platform.isWindows ? 'where' : 'which',
        ['ffmpeg'],
      );
      if (result.exitCode == 0) {
        for (final line in const LineSplitter().convert(result.stdout as String)) {
          final trimmed = line.trim();
          if (trimmed.isNotEmpty) return trimmed;
        }
      }
    } catch (_) {}
    return null;
  }

  Future<String?> _encodeWithFfmpeg(String ffmpegPath, Directory dir, int totalMs) async {
    final concatBuf = StringBuffer('ffconcat version 1.0\n');
    for (var i = 0; i < _frames.length; i++) {
      final cur = _frames[i];
      final nextMs = (i + 1 < _frames.length) ? _frames[i + 1].timestampMs : totalMs;
      final durMs = (nextMs - cur.timestampMs).clamp(33, 60000);
      concatBuf.writeln("file '${cur.fileName}'");
      concatBuf.writeln('duration ${(durMs / 1000.0).toStringAsFixed(3)}');
    }
    concatBuf.writeln("file '${_frames.last.fileName}'");

    final concatFile = File(p.join(dir.path, 'frames.ffconcat'));
    await concatFile.writeAsString(concatBuf.toString());

    final outPath = p.join(dir.path, 'mpc_recording.mp4');
    final res = await Process.run(
      ffmpegPath,
      [
        '-y',
        '-f',
        'concat',
        '-safe',
        '0',
        '-i',
        concatFile.path,
        '-vf',
        'fps=30',
        '-c:v',
        'libx264',
        '-pix_fmt',
        'yuv420p',
        '-movflags',
        '+faststart',
        outPath,
      ],
      workingDirectory: dir.path,
    );
    if (res.exitCode != 0 || !await File(outPath).exists()) {
      StudioLog.warn('remote', 'ffmpeg failed (${res.exitCode}): ${res.stderr}');
      return null;
    }
    return outPath;
  }

  Future<String> _encodeMpngAvi(Directory dir, int totalMs) async {
    const fps = 8;
    const width = 1280;
    const height = 800;
    const frameDurationMs = 1000 ~/ fps;

    final outPath = p.join(dir.path, 'mpc_recording.avi');
    final raf = await File(outPath).open(mode: FileMode.write);
    try {
      final placeholderHdrl = _buildMotionPngHdrl(
        width: width,
        height: height,
        fps: fps,
        frameCount: 0,
        maxFrameBytes: 0,
      );
      final riffTag = ascii.encode('RIFF');
      final aviTag = ascii.encode('AVI ');
      final listTag = ascii.encode('LIST');
      final moviTag = ascii.encode('movi');
      final frameTag = ascii.encode('00dc');
      final idx1Tag = ascii.encode('idx1');
      final keyframeFlag = _u32(0x10); // AVIIF_KEYFRAME
      final zeroPad = Uint8List(1);

      // Write placeholder RIFF + hdrl + LIST/movi header (fixed byte length).
      await raf.writeFrom(riffTag);
      await raf.writeFrom(_u32(0));
      await raf.writeFrom(aviTag);
      await raf.writeFrom(placeholderHdrl);
      await raf.writeFrom(listTag);
      await raf.writeFrom(_u32(0));
      await raf.writeFrom(moviTag);

      final idx1 = BytesBuilder(copy: false);
      var moviOffset = 4; // relative to 'movi' start
      var frameCount = 0;
      var maxFrameBytes = 0;

      for (var i = 0; i < _frames.length; i++) {
        final cur = _frames[i];
        final nextMs = (i + 1 < _frames.length) ? _frames[i + 1].timestampMs : totalMs;
        final durMs = (nextMs - cur.timestampMs).clamp(frameDurationMs, 60000);
        final repeats = (durMs / frameDurationMs).round().clamp(1, fps * 30);
        final pngBytes = await File(p.join(dir.path, cur.fileName)).readAsBytes();
        final chunkLen = pngBytes.length;
        final paddedLen = chunkLen + (chunkLen.isOdd ? 1 : 0);
        final chunkLenBytes = _u32(chunkLen);
        if (chunkLen > maxFrameBytes) maxFrameBytes = chunkLen;

        for (var r = 0; r < repeats; r++) {
          await raf.writeFrom(frameTag);
          await raf.writeFrom(chunkLenBytes);
          await raf.writeFrom(pngBytes);
          if (chunkLen.isOdd) await raf.writeFrom(zeroPad);

          idx1.add(frameTag);
          idx1.add(keyframeFlag);
          idx1.add(_u32(moviOffset));
          idx1.add(chunkLenBytes);
          moviOffset += 8 + paddedLen;
          frameCount++;
        }
      }

      final idx1Bytes = idx1.takeBytes();
      await raf.writeFrom(idx1Tag);
      await raf.writeFrom(_u32(idx1Bytes.length));
      await raf.writeFrom(idx1Bytes);

      // Patch RIFF size, hdrl (avih/strh frameCount & maxFrameBytes), and movi LIST size.
      final finalHdrl = _buildMotionPngHdrl(
        width: width,
        height: height,
        fps: fps,
        frameCount: frameCount,
        maxFrameBytes: maxFrameBytes,
      );
      final moviBytesLen = moviOffset;
      final bodySize = 4 + finalHdrl.length + 8 + moviBytesLen + 8 + idx1Bytes.length;
      await raf.setPosition(0);
      await raf.writeFrom(riffTag);
      await raf.writeFrom(_u32(bodySize));
      await raf.writeFrom(aviTag);
      await raf.writeFrom(finalHdrl);
      await raf.writeFrom(listTag);
      await raf.writeFrom(_u32(moviBytesLen));
      await raf.writeFrom(moviTag);
      await raf.flush();
    } finally {
      await raf.close();
    }
    return outPath;
  }

  Future<void> _deleteFrames(Directory dir) async {
    for (final f in _frames) {
      try {
        await File(p.join(dir.path, f.fileName)).delete();
      } catch (_) {}
    }
    try {
      await File(p.join(dir.path, 'frames.ffconcat')).delete();
    } catch (_) {}
  }

  Future<void> _cleanupDir(Directory? dir) async {
    if (dir == null) return;
    try {
      if (await dir.exists()) await dir.delete(recursive: true);
    } catch (_) {}
  }
}

Uint8List _buildMotionPngHdrl({
  required int width,
  required int height,
  required int fps,
  required int frameCount,
  required int maxFrameBytes,
}) {
  final microSecPerFrame = (1000000 / fps).round();

  final avih = BytesBuilder(copy: false)
    ..add(_u32(microSecPerFrame))
    ..add(_u32(maxFrameBytes * fps))
    ..add(_u32(0))
    ..add(_u32(0x10)) // AVIF_HASINDEX
    ..add(_u32(frameCount))
    ..add(_u32(0))
    ..add(_u32(1))
    ..add(_u32(maxFrameBytes))
    ..add(_u32(width))
    ..add(_u32(height))
    ..add(Uint8List(16));

  final strh = BytesBuilder(copy: false)
    ..add(ascii.encode('vids'))
    ..add(ascii.encode('MPNG'))
    ..add(_u32(0))
    ..add(_u16(0))
    ..add(_u16(0))
    ..add(_u32(0))
    ..add(_u32(1))
    ..add(_u32(fps))
    ..add(_u32(0))
    ..add(_u32(frameCount))
    ..add(_u32(maxFrameBytes))
    ..add(_u32(0xFFFFFFFF))
    ..add(_u32(0))
    ..add(_u16(0))
    ..add(_u16(0))
    ..add(_u16(width))
    ..add(_u16(height));

  final strf = BytesBuilder(copy: false)
    ..add(_u32(40))
    ..add(_u32(width))
    ..add(_u32(height))
    ..add(_u16(1))
    ..add(_u16(32))
    ..add(ascii.encode('MPNG'))
    ..add(_u32(width * height * 4))
    ..add(Uint8List(16));

  final strl = _riffList('strl', [
    _riffChunk('strh', strh.takeBytes()),
    _riffChunk('strf', strf.takeBytes()),
  ]);

  return _riffList('hdrl', [
    _riffChunk('avih', avih.takeBytes()),
    strl,
  ]);
}

Uint8List _riffChunk(String fourCc, Uint8List payload) {
  final b = BytesBuilder(copy: false)
    ..add(ascii.encode(fourCc))
    ..add(_u32(payload.length))
    ..add(payload);
  if (payload.length.isOdd) b.addByte(0);
  return b.takeBytes();
}

Uint8List _riffList(String fourCc, List<Uint8List> items) {
  final inner = BytesBuilder(copy: false)..add(ascii.encode(fourCc));
  for (final item in items) {
    inner.add(item);
  }
  final innerBytes = inner.takeBytes();
  final b = BytesBuilder(copy: false)
    ..add(ascii.encode('LIST'))
    ..add(_u32(innerBytes.length))
    ..add(innerBytes);
  return b.takeBytes();
}

Uint8List _u32(int v) =>
    Uint8List(4)..buffer.asByteData().setUint32(0, v, Endian.little);

Uint8List _u16(int v) =>
    Uint8List(2)..buffer.asByteData().setUint16(0, v, Endian.little);
