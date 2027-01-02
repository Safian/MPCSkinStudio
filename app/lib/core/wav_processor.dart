// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:convert';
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
    this.keyLabel,
  });

  /// 1 = PCM, 3 = IEEE Float.
  final int audioFormat;
  final int channels;
  final int sampleRate;
  final int bitsPerSample;
  final int frameCount;
  final double? bpm;
  final int? rootNote;
  final String? keyLabel;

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
    String? keyLabel;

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
      } else if (id == 'LIST' &&
          chunkData.length >= 4 &&
          _ascii(chunkData, 0, 4) == 'INFO') {
        final infoSubchunks = _parseListInfoSubchunks(chunkData);
        final tbpmBytes = infoSubchunks['TBPM'];
        if (bpm == null && tbpmBytes != null) {
          final parsed = double.tryParse(_decodeCString(tbpmBytes).trim());
          if (parsed != null && parsed.isFinite && parsed > 0) {
            bpm = parsed;
          }
        }
        final ikeyBytes = infoSubchunks['IKEY'];
        if (ikeyBytes != null) {
          final decodedKey = _decodeCString(ikeyBytes).trim();
          if (decodedKey.isNotEmpty) {
            keyLabel ??= decodedKey;
            if (rootNote == null) {
              final parsed = parseMusicalKeyToMidiNote(decodedKey);
              if (parsed != null) rootNote = parsed;
            }
          }
        }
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
    final isSupportedPcm = audioFormat == 1 && const [8, 16, 24, 32].contains(bitsPerSample);
    final isSupportedFloat = audioFormat == 3 && bitsPerSample == 32;
    if (!isSupportedPcm && !isSupportedFloat) {
      throw FormatException(
        'Unsupported WAV format (format=$audioFormat, bits=$bitsPerSample). '
        'Only 8/16/24/32-bit PCM and 32-bit float are supported.',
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
        keyLabel: keyLabel,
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

class AutoDetectBpmOp extends SampleProcessOp {
  const AutoDetectBpmOp({this.meterNumerator = 4, this.meterDenominator = 4});

  final int meterNumerator;
  final int meterDenominator;
}

class AutoDetectKeyOp extends SampleProcessOp {
  const AutoDetectKeyOp({this.defaultOctave = 3});

  final int defaultOctave;
}

class SetKeyLabelOp extends SampleProcessOp {
  const SetKeyLabelOp({required this.keyLabel});

  final String keyLabel;
}

class WavAnalysisResult {
  const WavAnalysisResult({
    this.detectedBpm,
    this.bpmConfidence = 0.0,
    this.detectedKeyLabel,
    this.pitchClass,
    this.isMinor,
    this.suggestedMidiNote,
    this.keyConfidence = 0.0,
    this.peakDb,
    this.existingBpm,
    this.existingRootNote,
  });

  final double? detectedBpm;
  final double bpmConfidence;
  final String? detectedKeyLabel;
  final int? pitchClass;
  final bool? isMinor;
  final int? suggestedMidiNote;
  final double keyConfidence;
  final double? peakDb;
  final double? existingBpm;
  final int? existingRootNote;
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

const _pitchClassNames = [
  'C',
  'C#',
  'D',
  'D#',
  'E',
  'F',
  'F#',
  'G',
  'G#',
  'A',
  'A#',
  'B',
];

const _ksMajorProfile = [
  6.35,
  2.23,
  3.48,
  2.33,
  4.38,
  4.09,
  2.52,
  5.19,
  2.39,
  3.66,
  2.29,
  2.88,
];

const _ksMinorProfile = [
  6.33,
  2.68,
  3.52,
  5.38,
  2.60,
  3.53,
  2.54,
  4.75,
  3.98,
  2.69,
  3.34,
  3.17,
];

/// Formats MIDI note 0–127 using the Akai MPC convention where MIDI 60 = C3.
String midiNoteLabel(int midiNote) {
  final clamped = midiNote.clamp(0, 127);
  final name = _pitchClassNames[clamped % 12];
  final octave = (clamped ~/ 12) - 2;
  return '$name$octave ($clamped)';
}

String _midiNoteShortName(int midiNote) {
  final clamped = midiNote.clamp(0, 127);
  final name = _pitchClassNames[clamped % 12];
  final octave = (clamped ~/ 12) - 2;
  return '$name$octave';
}

/// Parses a plain MIDI note number ("60"), note+octave in Akai MPC convention
/// ("C3" -> 60, "F#2" -> 54, "Bb3" -> 70), or a key name without octave
/// ("F# minor", "Am", "D major", "C#" -> octave 3 = 60 + pitchClass).
int? parseMusicalKeyToMidiNote(String text) {
  final trimmed = text.trim();
  if (trimmed.isEmpty) return null;

  final plainInt = int.tryParse(trimmed);
  if (plainInt != null) {
    return (plainInt >= 0 && plainInt <= 127) ? plainInt : null;
  }

  final match = RegExp(
    r'^([A-Ga-g])([#♯b♭]?)(-?\d+)?'
    r'(?:\s*(?:[Mm][Aa][Jj](?:[Oo][Rr])?|[Mm][Ii][Nn](?:[Oo][Rr])?|[Mm]))?$',
  ).firstMatch(trimmed);
  if (match == null) return null;

  final letter = match.group(1)!.toUpperCase();
  final basePitch = switch (letter) {
    'C' => 0,
    'D' => 2,
    'E' => 4,
    'F' => 5,
    'G' => 7,
    'A' => 9,
    'B' => 11,
    _ => -1,
  };
  if (basePitch < 0) return null;

  final accidental = match.group(2) ?? '';
  final offset = switch (accidental) {
    '#' || '♯' => 1,
    'b' || '♭' => -1,
    _ => 0,
  };
  final pitchClass = (basePitch + offset) % 12;

  final octaveStr = match.group(3);
  final octave = octaveStr != null ? int.tryParse(octaveStr) : 3;
  if (octave == null) return null;

  final midi = (octave + 2) * 12 + pitchClass;
  if (midi < 0 || midi > 127) return null;
  return midi;
}

WavAnalysisResult analyzeWavBytes(Uint8List input) {
  final wav = WavFile.parse(input);
  final dataChunk = wav.findChunk('data');
  if (dataChunk == null || wav.info.frameCount <= 0) {
    return WavAnalysisResult(
      existingBpm: wav.info.bpm,
      existingRootNote: wav.info.rootNote,
    );
  }
  return _analyzeWav(wav, dataChunk.data);
}

WavAnalysisResult _analyzeWav(
  WavFile wav,
  Uint8List data, {
  int defaultOctave = 3,
}) {
  final info = wav.info;
  if (info.frameCount <= 0 || info.sampleRate <= 0) {
    return WavAnalysisResult(
      existingBpm: info.bpm,
      existingRootNote: info.rootNote,
    );
  }

  final maxFrames = math.min(info.frameCount, info.sampleRate * 30);
  final decoded = _decodeMonoAndPeak(data, info, maxFrames);
  final mono = decoded.mono;
  final peak = decoded.peak;
  final peakDb = peak > 1e-12 ? 20.0 * math.log(peak) / math.ln10 : null;

  final bpmEstimate = _detectBpm(mono, info.sampleRate, peak);
  final keyMaxFrames = math.min(mono.length, info.sampleRate * 20);
  final keyMono = keyMaxFrames == mono.length
      ? mono
      : Float64List.sublistView(mono, 0, keyMaxFrames);
  final keyEstimate = _detectKey(
    keyMono,
    info.sampleRate,
    peak,
    defaultOctave: defaultOctave,
  );

  return WavAnalysisResult(
    detectedBpm: bpmEstimate?.bpm,
    bpmConfidence: bpmEstimate?.confidence ?? 0.0,
    detectedKeyLabel: keyEstimate?.label,
    pitchClass: keyEstimate?.pitchClass,
    isMinor: keyEstimate?.isMinor,
    suggestedMidiNote: keyEstimate?.midiNote,
    keyConfidence: keyEstimate?.confidence ?? 0.0,
    peakDb: peakDb,
    existingBpm: info.bpm,
    existingRootNote: info.rootNote,
  );
}

/// The whole audio as one list of -1..1 samples for each channel.
List<Float32List> decodeWavChannels(Uint8List input) {
  final wav = WavFile.parse(input);
  final samples = _decodeSamples(wav.findChunk('data')!.data, wav.info);
  final channels = wav.info.channels;
  return [
    for (var channel = 0; channel < channels; channel++)
      Float32List.fromList([
        for (var i = channel; i < samples.length; i += channels) samples[i],
      ]),
  ];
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
  AutoDetectBpmOp? autoBpmOp;
  SetRootNoteOp? rootNoteOp;
  AutoDetectKeyOp? autoKeyOp;
  SetKeyLabelOp? keyLabelOp;
  for (final op in ops) {
    switch (op) {
      case NormalizeOp() || GainOp() || ReverseOp():
        audioOps.add(op);
      case final SetBpmOp b:
        bpmOp = b;
      case final AutoDetectBpmOp ab:
        autoBpmOp = ab;
      case final SetRootNoteOp r:
        rootNoteOp = r;
      case final AutoDetectKeyOp ak:
        autoKeyOp = ak;
      case final SetKeyLabelOp kl:
        keyLabelOp = kl;
    }
  }

  var modified = false;
  double? beforePeakDb;
  double? afterPeakDb;
  final parts = <String>[];

  if (audioOps.isNotEmpty &&
      audioOps.every((op) => op is ReverseOp) &&
      wav.info.frameCount > 0) {
    // Reversing moves whole frames, so the sample values stay bit for bit.
    if (audioOps.length.isOdd) {
      dataChunk.data = _reverseRawFrames(dataChunk.data, wav.info);
      _mirrorSamplePositions(wav, wav.info.frameCount);
      modified = true;
    }
    parts.add('Reversed');
  } else if (audioOps.isNotEmpty && wav.info.frameCount > 0) {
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
          _mirrorSamplePositions(wav, wav.info.frameCount);
          audioChanged = true;
          parts.add('Reversed');
        case SetBpmOp() ||
            AutoDetectBpmOp() ||
            SetRootNoteOp() ||
            AutoDetectKeyOp() ||
            SetKeyLabelOp():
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

  final needsAnalysis =
      (autoBpmOp != null && bpmOp == null) || (autoKeyOp != null && rootNoteOp == null);
  final analysis = needsAnalysis
      ? _analyzeWav(
          wav,
          dataChunk.data,
          defaultOctave: autoKeyOp?.defaultOctave ?? 3,
        )
      : null;

  int? effectiveRootNote;
  String? effectiveKeyLabel;
  var usedAutoKey = false;
  final explicitKeyLabel = keyLabelOp?.keyLabel.trim();

  if (rootNoteOp != null) {
    effectiveRootNote = rootNoteOp.midiNote.clamp(0, 127);
    effectiveKeyLabel = (explicitKeyLabel != null && explicitKeyLabel.isNotEmpty)
        ? explicitKeyLabel
        : _midiNoteShortName(effectiveRootNote);
  } else if (autoKeyOp != null) {
    if (analysis?.suggestedMidiNote != null) {
      effectiveRootNote = analysis!.suggestedMidiNote!.clamp(0, 127);
      effectiveKeyLabel = (explicitKeyLabel != null && explicitKeyLabel.isNotEmpty)
          ? explicitKeyLabel
          : analysis.detectedKeyLabel;
      usedAutoKey = true;
    } else {
      parts.add('Key undetected');
      if (explicitKeyLabel != null && explicitKeyLabel.isNotEmpty) {
        effectiveKeyLabel = explicitKeyLabel;
      }
    }
  } else if (explicitKeyLabel != null && explicitKeyLabel.isNotEmpty) {
    effectiveKeyLabel = explicitKeyLabel;
  }

  double? effectiveBpm;
  var meterNumerator = 4;
  var meterDenominator = 4;
  var usedAutoBpm = false;

  if (bpmOp != null) {
    effectiveBpm = bpmOp.bpm.clamp(20.0, 300.0).toDouble();
    meterNumerator = bpmOp.meterNumerator;
    meterDenominator = bpmOp.meterDenominator;
  } else if (autoBpmOp != null) {
    if (analysis?.detectedBpm != null) {
      effectiveBpm = analysis!.detectedBpm!.clamp(20.0, 300.0).toDouble();
      meterNumerator = autoBpmOp.meterNumerator;
      meterDenominator = autoBpmOp.meterDenominator;
      usedAutoBpm = true;
    } else {
      parts.add('BPM undetected');
    }
  }

  final infoEntries = <String, String>{};

  if (effectiveRootNote != null) {
    final note = effectiveRootNote;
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
    } else if (usedAutoKey && effectiveBpm == null) {
      final created = Uint8List(24);
      final v = ByteData.sublistView(created);
      v.setUint32(0, 0x03, Endian.little); // one-shot + root note set
      v.setUint16(4, note, Endian.little);
      v.setUint16(6, 0x8000, Endian.little);
      v.setFloat32(8, 0.0, Endian.little);
      v.setUint32(12, 0, Endian.little);
      v.setUint16(16, 4, Endian.little);
      v.setUint16(18, 4, Endian.little);
      v.setFloat32(20, 0.0, Endian.little);
      if (existingAcid != null) {
        existingAcid.data = created;
      } else {
        wav.chunks.add(WavChunk(id: 'acid', data: created));
      }
    }

    modified = true;
    if (usedAutoKey) {
      parts.add('Auto Key ${analysis!.detectedKeyLabel ?? midiNoteLabel(note)}');
    } else {
      parts.add(midiNoteLabel(note));
    }
  } else if (effectiveKeyLabel != null && effectiveKeyLabel.isNotEmpty) {
    parts.add('Key $effectiveKeyLabel');
  }

  if (effectiveKeyLabel != null && effectiveKeyLabel.isNotEmpty) {
    infoEntries['IKEY'] = effectiveKeyLabel;
  }

  if (effectiveBpm != null) {
    final bpm = effectiveBpm;
    final numBeats = (wav.info.durationSeconds * bpm / 60.0).round().clamp(1, 0x7fffffff);
    var acid = wav.findChunk('acid');
    if (acid == null || acid.data.length < 24) {
      final created = Uint8List(24);
      final v = ByteData.sublistView(created);
      v.setUint32(0, 0x00, Endian.little);
      v.setUint16(4, effectiveRootNote ?? 60, Endian.little);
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
    if (effectiveRootNote != null) {
      final flags = v.getUint32(0, Endian.little);
      v.setUint32(0, (flags & ~0x01) | 0x02, Endian.little);
      v.setUint16(4, effectiveRootNote, Endian.little);
    }
    v.setUint32(12, numBeats, Endian.little);
    v.setUint16(16, meterDenominator, Endian.little);
    v.setUint16(18, meterNumerator, Endian.little);
    v.setFloat32(20, bpm, Endian.little);
    modified = true;
    final bpmStr = bpm == bpm.roundToDouble() ? bpm.toInt().toString() : bpm.toStringAsFixed(1);
    infoEntries['TBPM'] = bpmStr;
    if (usedAutoBpm) {
      parts.add('Auto BPM ${bpm.toStringAsFixed(1)}');
    } else {
      parts.add('$bpmStr BPM');
    }
  }

  if (infoEntries.isNotEmpty) {
    _upsertListInfoEntries(wav, infoEntries);
    modified = true;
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
    case 8:
      for (var i = 0; i < sampleCount; i++) {
        out[i] = (data[i] - 128) / 128.0;
      }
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
    case 8:
      for (var i = 0; i < samples.length; i++) {
        out[i] = ((samples[i].clamp(-1.0, 1.0) * 127.0).round() + 128).clamp(0, 255);
      }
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

Uint8List _reverseRawFrames(Uint8List data, WavFormatInfo info) {
  final frame = info.channels * (info.bitsPerSample ~/ 8);
  final out = Uint8List.fromList(data);
  for (var i = 0; i < info.frameCount; i++) {
    out.setRange(i * frame, (i + 1) * frame, data, (info.frameCount - 1 - i) * frame);
  }
  return out;
}

/// Keeps the loops (`smpl`) and cue points (`cue `) on the same audio after a reverse.
void _mirrorSamplePositions(WavFile wav, int frameCount) {
  final last = frameCount - 1;
  int mirror(int position) => (last - position).clamp(0, last);

  final smpl = wav.findChunk('smpl');
  if (smpl != null && smpl.data.length >= 36) {
    final data = Uint8List.fromList(smpl.data);
    final view = ByteData.sublistView(data);
    final loops = view.getUint32(28, Endian.little);
    for (var i = 0; i < loops && 36 + (i + 1) * 24 <= data.length; i++) {
      final at = 36 + i * 24;
      final start = view.getUint32(at + 8, Endian.little);
      final end = view.getUint32(at + 12, Endian.little);
      view.setUint32(at + 8, mirror(end), Endian.little);
      view.setUint32(at + 12, mirror(start), Endian.little);
    }
    smpl.data = data;
  }

  final cue = wav.findChunk('cue ');
  if (cue != null && cue.data.length >= 4) {
    final data = Uint8List.fromList(cue.data);
    final view = ByteData.sublistView(data);
    final points = view.getUint32(0, Endian.little);
    for (var i = 0; i < points && 4 + (i + 1) * 24 <= data.length; i++) {
      final at = 4 + i * 24;
      for (final field in [at + 4, at + 20]) {
        view.setUint32(field, mirror(view.getUint32(field, Endian.little)), Endian.little);
      }
    }
    cue.data = data;
  }
}

String _ascii(Uint8List bytes, int offset, int length) =>
    String.fromCharCodes(bytes, offset, offset + length);

void _writeAscii(Uint8List bytes, int offset, String value) {
  for (var i = 0; i < value.length; i++) {
    bytes[offset + i] = value.codeUnitAt(i);
  }
}

Map<String, Uint8List> _parseListInfoSubchunks(Uint8List listData) {
  final result = <String, Uint8List>{};
  if (listData.length < 4 || _ascii(listData, 0, 4) != 'INFO') {
    return result;
  }
  final view = ByteData.sublistView(listData);
  var offset = 4;
  while (offset + 8 <= listData.length) {
    final id = _ascii(listData, offset, 4);
    final size = view.getUint32(offset + 4, Endian.little);
    final dataStart = offset + 8;
    if (dataStart + size > listData.length) break;
    result[id] = Uint8List.fromList(listData.sublist(dataStart, dataStart + size));
    offset = dataStart + size + (size.isOdd ? 1 : 0);
  }
  return result;
}

String _decodeCString(Uint8List bytes) {
  var end = bytes.length;
  while (end > 0 && bytes[end - 1] == 0) {
    end--;
  }
  return utf8.decode(bytes.sublist(0, end), allowMalformed: true);
}

void _upsertListInfoEntries(WavFile wav, Map<String, String> entries) {
  WavChunk? existing;
  for (final chunk in wav.chunks) {
    if (chunk.id == 'LIST' && chunk.data.length >= 4 && _ascii(chunk.data, 0, 4) == 'INFO') {
      existing = chunk;
      break;
    }
  }

  final subchunks = existing != null
      ? _parseListInfoSubchunks(existing.data)
      : <String, Uint8List>{};

  for (final entry in entries.entries) {
    if (entry.key.length != 4) continue;
    final encoded = utf8.encode(entry.value);
    final payload = Uint8List(encoded.length + 1);
    payload.setRange(0, encoded.length, encoded);
    payload[encoded.length] = 0;
    subchunks[entry.key] = payload;
  }

  var totalLength = 4; // 'INFO'
  for (final payload in subchunks.values) {
    totalLength += 8 + payload.length + (payload.length.isOdd ? 1 : 0);
  }

  final out = Uint8List(totalLength);
  final view = ByteData.sublistView(out);
  _writeAscii(out, 0, 'INFO');
  var offset = 4;
  for (final entry in subchunks.entries) {
    final payload = entry.value;
    _writeAscii(out, offset, entry.key);
    view.setUint32(offset + 4, payload.length, Endian.little);
    offset += 8;
    out.setRange(offset, offset + payload.length, payload);
    offset += payload.length;
    if (payload.length.isOdd) {
      out[offset++] = 0;
    }
  }

  if (existing != null) {
    existing.data = out;
  } else {
    wav.chunks.add(WavChunk(id: 'LIST', data: out));
  }
}

({Float64List mono, double peak}) _decodeMonoAndPeak(
  Uint8List data,
  WavFormatInfo info,
  int maxFrames,
) {
  final frames = math.min(info.frameCount, maxFrames);
  final channels = info.channels;
  final mono = Float64List(frames);
  final view = ByteData.sublistView(data);
  var peak = 0.0;

  if (info.audioFormat == 3 && info.bitsPerSample == 32) {
    for (var f = 0; f < frames; f++) {
      var sum = 0.0;
      final frameBase = f * channels;
      for (var ch = 0; ch < channels; ch++) {
        final raw = view.getFloat32((frameBase + ch) * 4, Endian.little);
        final v = raw.isFinite ? raw : 0.0;
        final a = v.abs();
        if (a > peak) peak = a;
        sum += v;
      }
      mono[f] = sum / channels;
    }
    return (mono: mono, peak: peak);
  }

  switch (info.bitsPerSample) {
    case 8:
      for (var f = 0; f < frames; f++) {
        var sum = 0.0;
        final frameBase = f * channels;
        for (var ch = 0; ch < channels; ch++) {
          final v = (data[frameBase + ch] - 128) / 128.0;
          final a = v.abs();
          if (a > peak) peak = a;
          sum += v;
        }
        mono[f] = sum / channels;
      }
    case 16:
      for (var f = 0; f < frames; f++) {
        var sum = 0.0;
        final frameBase = f * channels;
        for (var ch = 0; ch < channels; ch++) {
          final v = view.getInt16((frameBase + ch) * 2, Endian.little) / 32768.0;
          final a = v.abs();
          if (a > peak) peak = a;
          sum += v;
        }
        mono[f] = sum / channels;
      }
    case 24:
      for (var f = 0; f < frames; f++) {
        var sum = 0.0;
        final frameBase = f * channels;
        for (var ch = 0; ch < channels; ch++) {
          final base = (frameBase + ch) * 3;
          var raw = data[base] | (data[base + 1] << 8) | (data[base + 2] << 16);
          if ((raw & 0x800000) != 0) raw -= 0x1000000;
          final v = raw / 8388608.0;
          final a = v.abs();
          if (a > peak) peak = a;
          sum += v;
        }
        mono[f] = sum / channels;
      }
    case 32:
      for (var f = 0; f < frames; f++) {
        var sum = 0.0;
        final frameBase = f * channels;
        for (var ch = 0; ch < channels; ch++) {
          final v = view.getInt32((frameBase + ch) * 4, Endian.little) / 2147483648.0;
          final a = v.abs();
          if (a > peak) peak = a;
          sum += v;
        }
        mono[f] = sum / channels;
      }
  }
  return (mono: mono, peak: peak);
}

({double bpm, double confidence})? _detectBpm(
  Float64List mono,
  int sampleRate,
  double peak,
) {
  if (sampleRate <= 0 || peak < 1e-4) return null;
  final duration = mono.length / sampleRate;
  if (duration < 1.2) return null;

  final hop = math.max(1, sampleRate ~/ 100);
  final numFrames = mono.length ~/ hop;
  if (numFrames < 100) return null;

  final rms = Float64List(numFrames);
  for (var i = 0; i < numFrames; i++) {
    var sumSq = 0.0;
    final start = i * hop;
    final end = start + hop;
    for (var j = start; j < end; j++) {
      final s = mono[j];
      sumSq += s * s;
    }
    rms[i] = math.sqrt(sumSq / hop);
  }

  final flux = Float64List(numFrames);
  var fluxSum = 0.0;
  for (var i = 1; i < numFrames; i++) {
    final diff = rms[i] - rms[i - 1];
    if (diff > 0) {
      flux[i] = diff;
      fluxSum += diff;
    }
  }

  final mean = fluxSum / numFrames;
  var r0 = 0.0;
  for (var i = 0; i < numFrames; i++) {
    final centered = flux[i] - mean;
    flux[i] = centered;
    r0 += centered * centered;
  }
  r0 /= numFrames;
  if (r0 <= 1e-12) return null;

  final envRate = sampleRate / hop;
  final minLag = (60.0 * envRate / 180.0).floor().clamp(1, numFrames - 2);
  final maxLag = (60.0 * envRate / 65.0).ceil().clamp(minLag, numFrames - 2);
  if (maxLag <= minLag) return null;

  final lagCount = maxLag - minLag + 1;
  final rawCorr = Float64List(lagCount);

  var bestIdx = 0;
  var bestWeighted = double.negativeInfinity;

  for (var lag = minLag; lag <= maxLag; lag++) {
    final overlap = numFrames - lag;
    var acc = 0.0;
    for (var i = 0; i < overlap; i++) {
      acc += flux[i] * flux[i + lag];
    }
    final corr = (acc / overlap) / r0;
    final candidateBpm = 60.0 * envRate / lag;
    final logRatio = math.log(candidateBpm / 120.0) / math.ln2;
    final prior = 0.75 + 0.25 * math.exp(-0.5 * (logRatio / 0.55) * (logRatio / 0.55));
    final idx = lag - minLag;
    rawCorr[idx] = corr;
    final score = corr * prior;
    if (score > bestWeighted) {
      bestWeighted = score;
      bestIdx = idx;
    }
  }

  final bestRaw = rawCorr[bestIdx];
  if (bestRaw < 0.08) return null;

  var refinedLag = (minLag + bestIdx).toDouble();
  if (bestIdx > 0 && bestIdx < lagCount - 1) {
    final left = rawCorr[bestIdx - 1];
    final center = rawCorr[bestIdx];
    final right = rawCorr[bestIdx + 1];
    final denom = left - 2.0 * center + right;
    if (denom < -1e-12) {
      final delta = (0.5 * (left - right) / denom).clamp(-0.5, 0.5);
      refinedLag += delta;
    }
  }

  final rawBpm = 60.0 * envRate / refinedLag;
  final roundedBpm = ((rawBpm * 2.0).round() / 2.0).clamp(65.0, 180.0);
  return (bpm: roundedBpm, confidence: bestRaw.clamp(0.0, 1.0));
}

({int pitchClass, bool isMinor, String label, int midiNote, double confidence})? _detectKey(
  Float64List mono,
  int sampleRate,
  double peak, {
  int defaultOctave = 3,
}) {
  if (sampleRate <= 0 || peak < 1e-4) return null;
  final duration = mono.length / sampleRate;
  if (duration < 0.15) return null;

  final decim = sampleRate > 6000 ? (sampleRate / 4410).floor().clamp(1, 16) : 1;
  final effRate = sampleRate / decim;
  final decLen = mono.length ~/ decim;
  if (decLen < 64) return null;

  final decimated = Float64List(decLen);
  if (decim == 1) {
    decimated.setRange(0, decLen, mono);
  } else {
    final invDecim = 1.0 / decim;
    for (var i = 0; i < decLen; i++) {
      var sum = 0.0;
      final base = i * decim;
      for (var j = 0; j < decim; j++) {
        sum += mono[base + j];
      }
      decimated[i] = sum * invDecim;
    }
  }

  final winSize = math.min(decLen, (effRate * 0.25).round()).clamp(64, decLen);
  const maxWindows = 24;
  final remaining = decLen - winSize;
  final numWindows = remaining <= 0 ? 1 : math.min(maxWindows, (remaining ~/ (winSize ~/ 2)) + 1);
  final step = numWindows > 1 ? remaining / (numWindows - 1) : 0.0;

  final hann = Float64List(winSize);
  final denom = winSize > 1 ? winSize - 1 : 1;
  for (var i = 0; i < winSize; i++) {
    hann[i] = 0.5 * (1.0 - math.cos(2.0 * math.pi * i / denom));
  }

  // Precompute Goertzel coefficients for MIDI 36 (C2) through MIDI 83 (B5).
  const minMidi = 36;
  const maxMidi = 83;
  const noteCount = maxMidi - minMidi + 1;
  final coeffs = Float64List(noteCount);
  for (var n = 0; n < noteCount; n++) {
    final midi = minMidi + n;
    final freq = 440.0 * math.pow(2.0, (midi - 69) / 12.0);
    final omega = 2.0 * math.pi * freq / effRate;
    coeffs[n] = 2.0 * math.cos(omega);
  }

  final chroma = Float64List(12);
  final windowed = Float64List(winSize);

  for (var w = 0; w < numWindows; w++) {
    final start = (w * step).round().clamp(0, decLen - winSize);
    var frameEnergy = 0.0;
    for (var i = 0; i < winSize; i++) {
      final s = decimated[start + i] * hann[i];
      windowed[i] = s;
      frameEnergy += s * s;
    }
    if (frameEnergy <= 1e-10) continue;

    for (var n = 0; n < noteCount; n++) {
      final coeff = coeffs[n];
      var s1 = 0.0;
      var s2 = 0.0;
      for (var i = 0; i < winSize; i++) {
        final s0 = windowed[i] + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
      }
      final power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
      if (power > 0) {
        chroma[(minMidi + n) % 12] += math.sqrt(power);
      }
    }
  }

  var maxChroma = 0.0;
  for (var i = 0; i < 12; i++) {
    if (chroma[i] > maxChroma) maxChroma = chroma[i];
  }
  if (maxChroma <= 1e-12) return null;
  for (var i = 0; i < 12; i++) {
    chroma[i] /= maxChroma;
  }

  var bestPc = 0;
  var bestIsMinor = false;
  var bestCorr = double.negativeInfinity;

  for (var pc = 0; pc < 12; pc++) {
    final majCorr = _pearsonCorrelationRotated(chroma, _ksMajorProfile, pc);
    if (majCorr > bestCorr) {
      bestCorr = majCorr;
      bestPc = pc;
      bestIsMinor = false;
    }
    final minCorr = _pearsonCorrelationRotated(chroma, _ksMinorProfile, pc);
    if (minCorr > bestCorr) {
      bestCorr = minCorr;
      bestPc = pc;
      bestIsMinor = true;
    }
  }

  if (bestCorr <= 0.05) return null;

  final label = '${_pitchClassNames[bestPc]} ${bestIsMinor ? 'minor' : 'major'}';
  final midiNote = ((defaultOctave + 2) * 12 + bestPc).clamp(0, 127);
  return (
    pitchClass: bestPc,
    isMinor: bestIsMinor,
    label: label,
    midiNote: midiNote,
    confidence: bestCorr.clamp(0.0, 1.0),
  );
}

double _pearsonCorrelationRotated(
  Float64List chroma,
  List<double> profile,
  int shift,
) {
  var meanX = 0.0;
  var meanY = 0.0;
  for (var i = 0; i < 12; i++) {
    meanX += chroma[(shift + i) % 12];
    meanY += profile[i];
  }
  meanX /= 12.0;
  meanY /= 12.0;

  var num = 0.0;
  var denX = 0.0;
  var denY = 0.0;
  for (var i = 0; i < 12; i++) {
    final dx = chroma[(shift + i) % 12] - meanX;
    final dy = profile[i] - meanY;
    num += dx * dy;
    denX += dx * dx;
    denY += dy * dy;
  }
  final denom = math.sqrt(denX * denY);
  return denom > 1e-12 ? num / denom : 0.0;
}
