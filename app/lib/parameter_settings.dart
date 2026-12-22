// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;

import 'core/bridge_types.dart';

/// Design-time values only. A skin always binds the original host index.
class ParameterSettings {
  const ParameterSettings({
    required this.name,
    required this.unit,
    required this.min,
    required this.max,
    required this.step,
    required this.value,
    required this.defaultValue,
    required this.choices,
    this.skew = 1,
    this.pan = false,
    this.silent = false,
    this.showUnit = true,
  });

  final String name, unit;
  final double min, max, step, value, defaultValue;
  final List<String> choices;
  final double skew;
  final bool pan, silent, showUnit;

  /// Keep plugin presentation when the user changes a value or its title.
  ParameterSettings withPresentationOf(ParameterSettings previous) {
    if (choices.isNotEmpty ||
        min != previous.min ||
        max != previous.max ||
        previous.choices.isNotEmpty) {
      return this;
    }
    final sameUnit = unit == previous.unit;
    return ParameterSettings(
      name: name,
      unit: unit,
      min: min,
      max: max,
      step: step,
      value: value,
      defaultValue: defaultValue,
      choices: choices,
      skew: previous.skew,
      pan: previous.pan && sameUnit,
      silent: previous.silent,
      showUnit: !sameUnit || previous.showUnit,
    );
  }

  factory ParameterSettings.fromRow(int index, Json? row, double? current) {
    final metadata = row?['metadata'] as Json? ?? const {};
    final options =
        (metadata['choices'] as List?)?.whereType<String>().toList() ?? const <String>[];
    final choices = options.length > 1 ? options : const <String>[];
    final lo = (metadata['min'] as num?)?.toDouble() ?? 0.0;
    final hi = (metadata['max'] as num?)?.toDouble() ?? 100.0;
    final initial = (metadata['default'] as num?)?.toDouble() ?? lo;
    final interval = (metadata['interval'] as num?)?.toDouble() ?? 0.0;
    final lower = choices.isEmpty ? lo : 0.0;
    final upper = choices.isEmpty ? (hi > lo ? hi : lo + 1) : choices.length - 1.0;
    final decimals = (metadata['decimals'] as num?)?.toInt();
    final step = choices.isNotEmpty
        ? 1.0
        : interval > 0
        ? interval
        : metadata.isEmpty
        ? 1.0
        : decimals != null
        ? math.min(upper - lower, math.pow(10, -decimals).toDouble())
        : math.min(upper - lower, 0.001);
    final defaultValue = (choices.isEmpty ? initial : initial - lo).clamp(lower, upper).toDouble();
    final skew = (metadata['skew'] as num?)?.toDouble() ?? 1.0;
    final position = current != null && metadata['scale'] == 'exp_skew' && skew > 0
        ? math.pow(current, 1 / skew).toDouble()
        : current;
    final unit = metadata['unit']?.toString() ?? (metadata.isEmpty ? '%' : '');
    return ParameterSettings(
      skew: metadata['scale'] == 'exp_skew' && skew > 0 ? skew : 1,
      silent: metadata['silent'] == true,
      pan: metadata['pan'] == true,
      showUnit: metadata['showUnit'] != false,
      name: row?['name']?.toString() ?? 'Parameter $index',
      unit:
          const {
            'percent': '%',
            'none': '',
            'degrees': '°',
            'cents': 'ct',
            'semitone': 'st',
          }[unit] ??
          unit,
      min: lower,
      max: upper,
      step: step,
      choices: choices,
      defaultValue: defaultValue,
      value: position == null
          ? defaultValue
          : (lower + position * (upper - lower)).clamp(lower, upper).toDouble(),
    ).checked();
  }

  ParameterSettings checked() {
    if (name.trim().isEmpty ||
        !skew.isFinite ||
        skew <= 0 ||
        !min.isFinite ||
        !max.isFinite ||
        min >= max ||
        !(max - min).isFinite ||
        !step.isFinite ||
        step <= 0 ||
        !((max - min) / step).isFinite ||
        !value.isFinite ||
        !defaultValue.isFinite ||
        value < min ||
        value > max ||
        defaultValue < min ||
        defaultValue > max ||
        (choices.isNotEmpty &&
            (min != 0 || step != 1 || max != choices.length - 1))) {
      throw const BridgeException('Check the parameter name, limits, step and values.');
    }
    return ParameterSettings(
      name: name.trim(),
      unit: unit.trim(),
      min: min,
      max: max,
      step: step,
      value: _snap(value),
      defaultValue: _snap(defaultValue),
      choices: List.unmodifiable(choices),
      skew: skew,
      pan: pan,
      silent: silent,
      showUnit: showUnit,
    );
  }

  static int _digits(double number) {
    final parts = number.toString().split('e');
    final fraction = parts.first.split('.');
    final places = fraction.length == 1 || fraction.last == '0' ? 0 : fraction.last.length;
    return (places - (parts.length == 1 ? 0 : int.parse(parts.last))).clamp(0, 20).toInt();
  }

  int get _precision => math.max(_digits(min), math.max(_digits(max), _digits(step)));

  double _snap(double raw) {
    if (raw <= min) return min;
    if (raw >= max) return max;
    final nearest = min + ((raw - min) / step).roundToDouble() * step;
    if ((raw - nearest).abs() >= max - raw) return max;
    return double.parse(nearest.toStringAsFixed(_precision)).clamp(min, max).toDouble();
  }

  double _plain(double position) =>
      _snap(min + math.pow(position.clamp(0.0, 1.0), 1 / skew).toDouble() * (max - min));
  double _normalized(double plain) =>
      math.pow(((plain - min) / (max - min)).clamp(0.0, 1.0), skew).toDouble();
  ParameterSettings randomMock(math.Random random) {
    final ticks = ((max - min) / step).floor();
    final raw = choices.isNotEmpty
        ? random.nextInt(choices.length).toDouble()
        : ticks < 0xffffffff
        ? min + random.nextInt(ticks + 1) * step
        : min + random.nextDouble() * (max - min);
    return ParameterSettings(
      name: name,
      unit: unit,
      min: min,
      max: max,
      step: step,
      value: _snap(raw),
      defaultValue: defaultValue,
      choices: choices,
      skew: skew,
      pan: pan,
      silent: silent,
      showUnit: showUnit,
    ).checked();
  }

  double get normalized => _normalized(value);
  double get normalizedDefault => _normalized(defaultValue);
  double snapNormalized(double position) => _normalized(_plain(position));
  String get formattedValue => formatNormalized(normalized);

  String formatNormalized(double position) {
    if (silent) return '';
    final plain = _plain(position);
    if (pan) {
      return plain.abs() < .5 ? 'C' : "${plain < 0 ? 'L' : 'R'} ${plain.abs().toStringAsFixed(0)}";
    }
    if (choices.isNotEmpty) return choices[plain.round()];
    final digits = (plain == 0 ? 0.0 : plain).toStringAsFixed(_precision);
    if (!showUnit) return digits;
    return unit.isEmpty || unit == '%' || unit == '°' ? '$digits$unit' : '$digits $unit';
  }

  Json get metadata => {
    'min': min,
    'max': max,
    'interval': step,
    'unit': unit,
    'default': defaultValue,
    if (skew != 1) ...{'scale': 'exp_skew', 'skew': skew},
    if (pan) 'pan': true,
    if (silent) 'silent': true,
    if (!showUnit) 'showUnit': false,
    if (choices.isNotEmpty) 'choices': choices,
  };
  Json toJson() => {...metadata, 'name': name, 'value': value};

  static Json encode(Map<int, ParameterSettings> entries) => {
    for (final e in entries.entries) e.key.toString(): e.value.toJson(),
  };

  static Map<int, ParameterSettings> decode(Object? data) {
    if (data == null) return {};
    try {
      final result = <int, ParameterSettings>{};
      for (final entry in (data as Json).entries) {
        final index = int.parse(entry.key);
        if (index < 0 || index >= 4096) throw const FormatException();
        final row = entry.value as Json;
        double number(String key) => (row[key] as num).toDouble();
        result[index] = ParameterSettings(
          name: row['name'] as String,
          unit: row['unit'] as String,
          min: number('min'),
          max: number('max'),
          step: number('interval'),
          value: number('value'),
          skew: (row['skew'] as num?)?.toDouble() ?? 1.0,
          pan: row['pan'] == true,
          silent: row['silent'] == true,
          showUnit: row['showUnit'] != false,
          defaultValue: number('default'),
          choices: (row['choices'] as List? ?? []).cast<String>(),
        ).checked();
      }
      return result;
    } catch (_) {
      throw const BridgeException('Invalid project parameter settings.');
    }
  }
}
