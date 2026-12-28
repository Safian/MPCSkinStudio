// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:math' as math;
import 'dart:typed_data';

class WavFormatInfo {
  const WavFormatInfo({
    required this.audioFormat,
    required this.channels,
    required this.sampleRate,
    required this.bitsPerSample,
    required this.frameCount,
    this.bpm,
    this.rootNote,
  });

  /// 1 = PCM, 3 = IEEE Float.
  final int audioFormat;
  final int channels;
  final int sampleRate;
  final int bitsPerSample;
  final int frameCount;
  final double? bpm;
  final int? rootNote;

  double get durationSeconds => sampleRate > 0 ? frameCount / sampleRate : 0.0;
}

class WavChunk {
  WavChunk({required this.id, required this.data});

  final String id;
  Uint8List data;
}

class WavFile {
  WavFile({required this.info, required this.chunks});

  WavFormatInfo info;
  final List<WavChunk> chunks;

  static WavFile parse(Uint8List bytes) {
    if (bytes.length < 12) {
      throw const FormatException('Not a valid WAV file (too short).');
    }
    if (_ascii(bytes, 0, 4) != 'RIFF' || _ascii(bytes, 8, 4) != 'WAVE') {
      throw const FormatException('Not a valid RIFF/WAVE file.');
    }

    final chunks = <WavChunk>[];
    int? audioFormat;
    int? channels;
    int? sampleRate;
    int? bitsPerSample;
    int? dataByteLength;
    double? bpm;
    int? rootNote;

    var offset = 12;
    final view = ByteData.sublistView(bytes);
    while (offset + 8 <= bytes.length) {
      final id = _ascii(bytes, offset, 4);
      final size = view.getUint32(offset + 4, Endian.little);
      final dataStart = offset + 8;
      if (dataStart + size > bytes.length) {
        throw FormatException('Truncated WAV chunk "$id".');
      }
      final chunkData = Uint8List.fromList(bytes.sublist(dataStart, dataStart + size));
      chunks.add(WavChunk(id: id, data: chunkData));

      if (id == 'fmt ') {
        if (chunkData.length < 16) {
          throw const FormatException('Invalid WAV fmt chunk.');
        }
        final fmtView = ByteData.sublistView(chunkData);
        var formatTag = fmtView.getUint16(0, Endian.little);
        channels = fmtView.getUint16(2, Endian.little);
        sampleRate = fmtView.getUint32(4, Endian.little);
        bitsPerSample = fmtView.getUint16(14, Endian.little);
        if (formatTag == 0xFFFE) {
          if (chunkData.length < 40) {
            throw const FormatException('Unsupported extensible WAV fmt chunk.');
          }
          formatTag = fmtView.getUint16(24, Endian.little);
        }
        audioFormat = formatTag;
      } else if (id == 'data') {
        dataByteLength = chunkData.length;
      } else if (id == 'acid' && chunkData.length >= 24) {
        final acidView = ByteData.sublistView(chunkData);
        final flags = acidView.getUint32(0, Endian.little);
        final candidateBpm = acidView.getFloat32(20, Endian.little);
        if (candidateBpm.isFinite && candidateBpm > 0) {
          bpm = candidateBpm;
        }
        if ((flags & 0x02) != 0) {
          final note = acidView.getUint16(4, Endian.little);
          if (note <= 127) rootNote = note;
        }
      } else if (id == 'smpl' && chunkData.length >= 36) {
        final smplView = ByteData.sublistView(chunkData);
        final note = smplView.getUint32(12, Endian.little);
        if (note <= 127) rootNote ??= note;
      }

      offset = dataStart + size + (size.isOdd ? 1 : 0);
    }

    if (audioFormat == null ||
        channels == null ||
        sampleRate == null ||
        bitsPerSample == null ||
        dataByteLength == null) {
      throw const FormatException('WAV file is missing fmt or data chunk.');
    }
    if (channels <= 0 || sampleRate <= 0) {
      throw const FormatException('Invalid WAV channel count or sample rate.');
    }
    final isSupportedPcm =
        audioFormat == 1 && (bitsPerSample == 16 || bitsPerSample == 24 || bitsPerSample == 32);
    final isSupportedFloat = audioFormat == 3 && bitsPerSample == 32;
    if (!isSupportedPcm && !isSupportedFloat) {
      throw FormatException(
        'Unsupported WAV format (format=$audioFormat, bits=$bitsPerSample). '
        'Only 16/24/32-bit PCM and 32-bit float are supported.',
      );
    }

    final bytesPerSample = bitsPerSample ~/ 8;
    final frameBytes = bytesPerSample * channels;
    final frameCount = frameBytes > 0 ? dataByteLength ~/ frameBytes : 0;

    return WavFile(
      info: WavFormatInfo(
        audioFormat: audioFormat,
        channels: channels,
        sampleRate: sampleRate,
        bitsPerSample: bitsPerSample,
        frameCount: frameCount,
        bpm: bpm,
        rootNote: rootNote,
      ),
      chunks: chunks,
    );
  }

  WavChunk? findChunk(String id) {
    for (final chunk in chunks) {
      if (chunk.id == id) return chunk;
    }
    return null;
  }

  Uint8List encode() {
    var totalChunkBytes = 0;
    for (final chunk in chunks) {
      final padded = chunk.data.length + (chunk.data.length.isOdd ? 1 : 0);
      totalChunkBytes += 8 + padded;
    }
    final riffSize = 4 + totalChunkBytes;
    final out = Uint8List(8 + riffSize);
    final view = ByteData.sublistView(out);
    _writeAscii(out, 0, 'RIFF');
    view.setUint32(4, riffSize, Endian.little);
    _writeAscii(out, 8, 'WAVE');

    var offset = 12;
    for (final chunk in chunks) {
      _writeAscii(out, offset, chunk.id);
      view.setUint32(offset + 4, chunk.data.length, Endian.little);
      offset += 8;
      out.setRange(offset, offset + chunk.data.length, chunk.data);
      offset += chunk.data.length;
      if (chunk.data.length.isOdd) {
        out[offset++] = 0;
      }
    }
    return out;
  }
}

sealed class SampleProcessOp {
  const SampleProcessOp();
}

class NormalizeOp extends SampleProcessOp {
  const NormalizeOp({this.targetDb = 0.0, this.removeDcOffset = false});

  final double targetDb;
  final bool removeDcOffset;
}

class GainOp extends SampleProcessOp {
  const GainOp({required this.gainDb});

  final double gainDb;
}

class ReverseOp extends SampleProcessOp {
  const ReverseOp();
}

class SetBpmOp extends SampleProcessOp {
  const SetBpmOp({
    required this.bpm,
    this.meterNumerator = 4,
    this.meterDenominator = 4,
  });

  final double bpm;
  final int meterNumerator;
  final int meterDenominator;
}

class SetRootNoteOp extends SampleProcessOp {
  const SetRootNoteOp({required this.midiNote});

  final int midiNote;
}

class WavProcessResult {
  const WavProcessResult({
    required this.bytes,
    required this.modified,
    this.beforePeakDb,
    this.afterPeakDb,
    required this.summary,
  });

  final Uint8List bytes;
  final bool modified;
  final double? beforePeakDb;
  final double? afterPeakDb;
  final String summary;
}

/// Formats MIDI note 0–127 using the Akai MPC convention where MIDI 60 = C3.
String midiNoteLabel(int midiNote) {
  const names = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
  final clamped = midiNote.clamp(0, 127);
  final name = names[clamped % 12];
  final octave = (clamped ~/ 12) - 2;
  return '$name$octave ($clamped)';
}

WavProcessResult processWavBytes(Uint8List input, List<SampleProcessOp> ops) {
  if (ops.isEmpty) {
    return WavProcessResult(bytes: input, modified: false, summary: 'No operations selected');
  }

  final wav = WavFile.parse(input);
  final dataChunk = wav.findChunk('data');
  if (dataChunk == null) {
    throw const FormatException('WAV file is missing data chunk.');
  }

  final audioOps = <SampleProcessOp>[];
  SetBpmOp? bpmOp;
  SetRootNoteOp? rootNoteOp;
  for (final op in ops) {
    switch (op) {
      case NormalizeOp() || GainOp() || ReverseOp():
        audioOps.add(op);
      case final SetBpmOp b:
        bpmOp = b;
      case final SetRootNoteOp r:
        rootNoteOp = r;
    }
  }

  var modified = false;
  double? beforePeakDb;
  double? afterPeakDb;
  final parts = <String>[];

  if (audioOps.isNotEmpty && wav.info.frameCount > 0) {
    final samples = _decodeSamples(dataChunk.data, wav.info);
    final beforePeak = _peakAmplitude(samples);
    if (beforePeak > 0) {
      beforePeakDb = 20.0 * math.log(beforePeak) / math.ln10;
    }

    var audioChanged = false;
    for (final op in audioOps) {
      switch (op) {
        case final NormalizeOp norm:
          if (norm.removeDcOffset) {
            _removeDcOffset(samples, wav.info.channels);
            audioChanged = true;
          }
          final peak = _peakAmplitude(samples);
          if (peak > 1e-12) {
            final targetAmp = math.pow(10.0, norm.targetDb / 20.0).toDouble();
            final scale = targetAmp / peak;
            if ((scale - 1.0).abs() > 1e-6) {
              for (var i = 0; i < samples.length; i++) {
                samples[i] = (samples[i] * scale).clamp(-1.0, 1.0);
              }
              audioChanged = true;
            }
          }
        case final GainOp gain:
          if (gain.gainDb.abs() > 1e-6) {
            final scale = math.pow(10.0, gain.gainDb / 20.0).toDouble();
            for (var i = 0; i < samples.length; i++) {
              samples[i] = (samples[i] * scale).clamp(-1.0, 1.0);
            }
            audioChanged = true;
          }
        case ReverseOp():
          _reverseFrames(samples, wav.info.channels, wav.info.frameCount);
          audioChanged = true;
          parts.add('Reversed');
        case SetBpmOp() || SetRootNoteOp():
          break;
      }
    }

    final afterPeak = _peakAmplitude(samples);
    if (afterPeak > 0) {
      afterPeakDb = 20.0 * math.log(afterPeak) / math.ln10;
    }

    if (audioChanged) {
      dataChunk.data = _encodeSamples(samples, wav.info);
      modified = true;
      if (beforePeakDb != null && afterPeakDb != null) {
        parts.insert(
          0,
          '${beforePeakDb.toStringAsFixed(1)} → ${afterPeakDb.toStringAsFixed(1)} dB',
        );
      } else if (afterPeakDb != null) {
        parts.insert(0, 'Peak ${afterPeakDb.toStringAsFixed(1)} dB');
      }
    } else if (audioOps.any((op) => op is NormalizeOp)) {
      parts.add('Already at target');
    }
  }

  if (rootNoteOp != null) {
    final note = rootNoteOp.midiNote.clamp(0, 127);
    final smpl = wav.findChunk('smpl');
    if (smpl != null && smpl.data.length >= 36) {
      ByteData.sublistView(smpl.data).setUint32(12, note, Endian.little);
    } else {
      final created = Uint8List(36);
      final v = ByteData.sublistView(created);
      final samplePeriodNs = (1000000000 / wav.info.sampleRate).round();
      v.setUint32(8, samplePeriodNs, Endian.little);
      v.setUint32(12, note, Endian.little);
      if (smpl != null) {
        smpl.data = created;
      } else {
        wav.chunks.add(WavChunk(id: 'smpl', data: created));
      }
    }
    final existingAcid = wav.findChunk('acid');
    if (existingAcid != null && existingAcid.data.length >= 24) {
      final acidView = ByteData.sublistView(existingAcid.data);
      final flags = acidView.getUint32(0, Endian.little);
      acidView.setUint32(0, flags | 0x02, Endian.little);
      acidView.setUint16(4, note, Endian.little);
    }
    modified = true;
    parts.add(midiNoteLabel(note));
  }

  if (bpmOp != null) {
    final bpm = bpmOp.bpm.clamp(20.0, 300.0).toDouble();
    final numBeats = (wav.info.durationSeconds * bpm / 60.0).round().clamp(1, 0x7fffffff);
    var acid = wav.findChunk('acid');
    if (acid == null || acid.data.length < 24) {
      final created = Uint8List(24);
      final v = ByteData.sublistView(created);
      v.setUint32(0, 0x00, Endian.little);
      v.setUint16(4, rootNoteOp?.midiNote.clamp(0, 127) ?? 60, Endian.little);
      v.setUint16(6, 0x8000, Endian.little);
      v.setFloat32(8, 0.0, Endian.little);
      if (acid != null) {
        acid.data = created;
      } else {
        acid = WavChunk(id: 'acid', data: created);
        wav.chunks.add(acid);
      }
    }
    final v = ByteData.sublistView(acid.data);
    if (rootNoteOp != null) {
      final flags = v.getUint32(0, Endian.little);
      v.setUint32(0, flags | 0x02, Endian.little);
      v.setUint16(4, rootNoteOp.midiNote.clamp(0, 127), Endian.little);
    }
    v.setUint32(12, numBeats, Endian.little);
    v.setUint16(16, bpmOp.meterDenominator, Endian.little);
    v.setUint16(18, bpmOp.meterNumerator, Endian.little);
    v.setFloat32(20, bpm, Endian.little);
    modified = true;
    final bpmStr = bpm == bpm.roundToDouble() ? bpm.toInt().toString() : bpm.toStringAsFixed(1);
    parts.add('$bpmStr BPM');
  }

  return WavProcessResult(
    bytes: modified ? wav.encode() : input,
    modified: modified,
    beforePeakDb: beforePeakDb,
    afterPeakDb: afterPeakDb,
    summary: parts.isEmpty ? 'Unchanged' : parts.join(' · '),
  );
}

Float64List _decodeSamples(Uint8List data, WavFormatInfo info) {
  final sampleCount = info.frameCount * info.channels;
  final out = Float64List(sampleCount);
  final view = ByteData.sublistView(data);
  if (info.audioFormat == 3 && info.bitsPerSample == 32) {
    for (var i = 0; i < sampleCount; i++) {
      final v = view.getFloat32(i * 4, Endian.little);
      out[i] = v.isFinite ? v : 0.0;
    }
    return out;
  }
  switch (info.bitsPerSample) {
    case 16:
      for (var i = 0; i < sampleCount; i++) {
        out[i] = view.getInt16(i * 2, Endian.little) / 32768.0;
      }
    case 24:
      for (var i = 0; i < sampleCount; i++) {
        final base = i * 3;
        var raw = data[base] | (data[base + 1] << 8) | (data[base + 2] << 16);
        if ((raw & 0x800000) != 0) raw -= 0x1000000;
        out[i] = raw / 8388608.0;
      }
    case 32:
      for (var i = 0; i < sampleCount; i++) {
        out[i] = view.getInt32(i * 4, Endian.little) / 2147483648.0;
      }
  }
  return out;
}

Uint8List _encodeSamples(Float64List samples, WavFormatInfo info) {
  final bytesPerSample = info.bitsPerSample ~/ 8;
  final out = Uint8List(samples.length * bytesPerSample);
  final view = ByteData.sublistView(out);
  if (info.audioFormat == 3 && info.bitsPerSample == 32) {
    for (var i = 0; i < samples.length; i++) {
      view.setFloat32(i * 4, samples[i].clamp(-1.0, 1.0), Endian.little);
    }
    return out;
  }
  switch (info.bitsPerSample) {
    case 16:
      for (var i = 0; i < samples.length; i++) {
        final scaled = (samples[i].clamp(-1.0, 1.0) * 32767.0).round().clamp(-32768, 32767);
        view.setInt16(i * 2, scaled, Endian.little);
      }
    case 24:
      for (var i = 0; i < samples.length; i++) {
        final scaled = (samples[i].clamp(-1.0, 1.0) * 8388607.0).round().clamp(-8388608, 8388607);
        final base = i * 3;
        out[base] = scaled & 0xff;
        out[base + 1] = (scaled >> 8) & 0xff;
        out[base + 2] = (scaled >> 16) & 0xff;
      }
    case 32:
      for (var i = 0; i < samples.length; i++) {
        final scaled =
            (samples[i].clamp(-1.0, 1.0) * 2147483647.0).round().clamp(-2147483648, 2147483647);
        view.setInt32(i * 4, scaled, Endian.little);
      }
  }
  return out;
}

double _peakAmplitude(Float64List samples) {
  var peak = 0.0;
  for (var i = 0; i < samples.length; i++) {
    final a = samples[i].abs();
    if (a > peak) peak = a;
  }
  return peak;
}

void _removeDcOffset(Float64List samples, int channels) {
  if (channels <= 0 || samples.isEmpty) return;
  final frames = samples.length ~/ channels;
  if (frames == 0) return;
  for (var ch = 0; ch < channels; ch++) {
    var sum = 0.0;
    for (var f = 0; f < frames; f++) {
      sum += samples[f * channels + ch];
    }
    final mean = sum / frames;
    if (mean.abs() > 1e-9) {
      for (var f = 0; f < frames; f++) {
        final idx = f * channels + ch;
        samples[idx] = (samples[idx] - mean).clamp(-1.0, 1.0);
      }
    }
  }
}

void _reverseFrames(Float64List samples, int channels, int frameCount) {
  var left = 0;
  var right = frameCount - 1;
  while (left < right) {
    final lBase = left * channels;
    final rBase = right * channels;
    for (var ch = 0; ch < channels; ch++) {
      final tmp = samples[lBase + ch];
      samples[lBase + ch] = samples[rBase + ch];
      samples[rBase + ch] = tmp;
    }
    left++;
    right--;
  }
}

String _ascii(Uint8List bytes, int offset, int length) =>
    String.fromCharCodes(bytes, offset, offset + length);

void _writeAscii(Uint8List bytes, int offset, String value) {
  for (var i = 0; i < value.length; i++) {
    bytes[offset + i] = value.codeUnitAt(i);
  }
}
