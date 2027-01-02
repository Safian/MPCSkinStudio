// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:math' as math;
import 'dart:typed_data';

import 'wav_processor.dart';

/// Every sample of a WAV file, one list for each channel, for drawing its waveform.
class WavSamples {
  const WavSamples(this.channels, this.peak);

  final List<Float32List> channels;

  /// The largest absolute sample value of all channels (above 1 in a hot float file).
  final double peak;
}

WavSamples decodeWavSamples(Uint8List bytes) {
  final channels = decodeWavChannels(bytes);
  var peak = 0.0;
  for (final channel in channels) {
    for (final value in channel) {
      if (value.abs() > peak) peak = value.abs();
    }
  }
  return WavSamples(channels, peak);
}

/// Lowest, highest and RMS value of the samples behind each pixel column.
class WaveColumns {
  WaveColumns(int length)
    : min = Float32List(length),
      max = Float32List(length),
      rms = Float32List(length);

  factory WaveColumns.of(Float32List samples, int length) {
    final out = WaveColumns(length);
    final frames = samples.length;
    if (frames == 0) return out;
    for (var column = 0; column < length; column++) {
      // With fewer samples than columns, neighbouring columns show the same sample.
      final start = column * frames ~/ length;
      final end = math.max(start + 1, (column + 1) * frames ~/ length);
      var low = samples[start], high = samples[start];
      var squares = 0.0;
      for (var i = start; i < end; i++) {
        final value = samples[i];
        if (value < low) low = value;
        if (value > high) high = value;
        squares += value * value;
      }
      out.min[column] = low;
      out.max[column] = high;
      out.rms[column] = math.sqrt(squares / (end - start));
    }
    return out;
  }

  final Float32List min;
  final Float32List max;
  final Float32List rms;

  int get length => min.length;

  /// The largest absolute value of any column.
  double get peak {
    var result = 0.0;
    for (var i = 0; i < length; i++) {
      result = math.max(result, math.max(max[i], -min[i]));
    }
    return result;
  }

  /// As processing would leave them: scaled by [gain], cut at full scale, and back to front when [reversed].
  WaveColumns processed({double gain = 1, bool reversed = false}) {
    final out = WaveColumns(length);
    for (var i = 0; i < length; i++) {
      final from = reversed ? length - 1 - i : i;
      out.min[i] = (min[from] * gain).clamp(-1.0, 1.0);
      out.max[i] = (max[from] * gain).clamp(-1.0, 1.0);
      out.rms[i] = (rms[from] * gain).clamp(0.0, 1.0);
    }
    return out;
  }

  /// [t] of the way from [from] (silence when `null`, of any length) to [to].
  static WaveColumns lerp(WaveColumns? from, WaveColumns to, double t) {
    if (t >= 1) return to;
    final out = WaveColumns(to.length);
    for (var i = 0; i < to.length; i++) {
      final at = from == null || from.length == 0 ? -1 : i * from.length ~/ to.length;
      final low = at < 0 ? 0.0 : from!.min[at];
      final high = at < 0 ? 0.0 : from!.max[at];
      final rms = at < 0 ? 0.0 : from!.rms[at];
      out.min[i] = low + (to.min[i] - low) * t;
      out.max[i] = high + (to.max[i] - high) * t;
      out.rms[i] = rms + (to.rms[i] - rms) * t;
    }
    return out;
  }
}
