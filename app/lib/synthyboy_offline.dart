// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

/// Offline SynthyBoy parameter metadata (units, ranges, defaults) used when a
/// skin has no live MPC catalogue. Names are the plugin captions of the skin.
class SynthyBoyOffline {
  const SynthyBoyOffline._();

  static Map<String, dynamic> _m(
    num min,
    num max,
    num def, {
    String unit = '',
    num interval = 0,
    int? decimals,
    double? skew,
    bool pan = false,
  }) => {
    'min': min,
    'max': max,
    'default': def,
    'interval': interval,
    if (unit.isNotEmpty) 'unit': unit,
    if (decimals != null) 'decimals': decimals,
    if (skew != null) ...{'scale': 'exp_skew', 'skew': skew},
    if (pan) 'pan': true,
  };

  static Map<String, dynamic> _pct(num def) => _m(0, 100, def, unit: '%', decimals: 0);
  static Map<String, dynamic> _bi(num def) => _m(-100, 100, def, unit: '%', decimals: 0);
  static Map<String, dynamic> _ms(num def, [num max = 10000]) =>
      _m(0, max, def, unit: 'ms', decimals: 0, skew: 0.3);

  static const voiceRows = ['PAN', 'DETUNE', 'CUTOFF', 'ENV', 'MOD 1', 'MOD 2'];
  static const voiceSteps = [
    'STEP 1',
    'STEP 2',
    'STEP 3',
    'STEP 4',
    'STEP 5',
    'STEP 6',
    'STEP 7',
    'STEP 8',
  ];

  static Map<String, dynamic> _choices(List<String> options, [int def = 0]) => {
    'min': 0,
    'max': options.length - 1,
    'default': def,
    'interval': 1,
    'choices': options,
  };

  /// Voice sequence step rows: ids 131–178 repeat PAN, DETUNE, CUTOFF, ENV,
  /// MOD 1, MOD 2 for eight steps, so each row has its own range and pattern.
  static Map<String, dynamic>? _voiceStep(int id) {
    if (id < 131 || id > 178) return null;
    final row = (id - 131) % 6;
    final step = (id - 131) ~/ 6;
    final pattern = const [0, 25, 0, -25, 0, 25, 0, -25][step];
    final envPattern = const [0, 15, 30, 15, 0, -15, -30, -15][step];
    final mod1Pattern = const [0, 20, 40, 20, 0, -20, -40, -20][step];
    final mod2Pattern = const [0, -20, -40, -20, 0, 20, 40, 20][step];
    return switch (row) {
      0 => _m(-100, 100, pattern, unit: '%', decimals: 0, pan: true),
      1 => _m(-100, 100, pattern ~/ 5, unit: 'ct', decimals: 0),
      2 => _bi(pattern),
      3 => _bi(envPattern),
      4 => _bi(mod1Pattern),
      _ => _bi(mod2Pattern),
    };
  }

  static final _byId = <int, Map<String, dynamic>>{
    1: _m(-60, 6, 0, unit: 'dB', decimals: 1),
    2: _m(1, 16, 8, interval: 1, decimals: 0),
    130: _m(1, 8, 8, interval: 1, decimals: 0),
    183: _m(0, 1, 0, interval: 1, decimals: 0),
    184: _m(0.25, 4, 1, unit: 'x', decimals: 2),
    185: _m(0.25, 4, 1, unit: 'x', decimals: 2),
    193: _pct(50),
    413: _choices(voiceRows),
    414: _choices(voiceSteps),
    415: _bi(0),
    for (var i = 238; i <= 257; i++) i: _pct(50),
    for (var i = 473; i <= 501; i++) i: _pct(50),
    for (var i = 535; i <= 545; i++) i: _pct(50),
  };

  static final _byName = <String, Map<String, dynamic>>{
    // Filter 1 / 2
    'CUTOFF': _m(20, 20000, 8000, unit: 'Hz', decimals: 0, skew: 0.3),
    'RESO': _pct(20),
    'DRIVE': _pct(0),
    'MIX': _pct(100),
    'BLEND': _pct(50),
    'KEYTRACK': _bi(0),
    'COMB': _pct(50),
    'VAR': _pct(0),
    'X': _pct(50),
    'Y': _pct(50),
    'F RESO': _pct(50),
    'SPREAD': _pct(50),
    'OUT': _m(-24, 12, 0, unit: 'dB', decimals: 1),
    // Master, voice, tuning
    'VOLUME': _m(-60, 6, 0, unit: 'dB', decimals: 1),
    'BEND': _m(0, 24, 2, unit: 'st', interval: 1, decimals: 0),
    'BEND UP': _m(0, 24, 2, unit: 'st', interval: 1, decimals: 0),
    'BEND DOWN': _m(0, 24, 2, unit: 'st', interval: 1, decimals: 0),
    'MPE BEND': _m(0, 96, 48, unit: 'st', interval: 1, decimals: 0),
    'VEL TRACK': _pct(100),
    'TRANSPOSE': _m(-24, 24, 0, unit: 'st', interval: 1, decimals: 0),
    'TUNE': _m(-100, 100, 0, unit: 'ct', decimals: 0),
    'GLIDE': _ms(0, 2000),
    'A4 HZ': _m(400, 480, 440, unit: 'Hz', decimals: 1),
    'LEVEL': _pct(100),
    'PAN': _m(-100, 100, 0, unit: '%', decimals: 0, pan: true),
    'F-PAN': _m(-100, 100, 0, unit: '%', decimals: 0, pan: true),
    'STEREO': _pct(100),
    'LENGTH': _m(1, 8, 8, interval: 1, decimals: 0),
    'NOISE': _pct(0),
    // Envelopes
    'ATTACK': _ms(5),
    'DECAY': _ms(300),
    'SUSTAIN': _pct(70),
    'RELEASE': _ms(200),
    'DELAY': _ms(0),
    'HOLD': _ms(0),
    'FADE IN': _ms(0),
    'A CURVE': _bi(0),
    'D CURVE': _bi(0),
    'R CURVE': _bi(0),
    // Mod, LFO
    'AMOUNT': _bi(0),
    'SMOOTH': _pct(0),
    'RATE': _m(0.01, 50, 1, unit: 'Hz', decimals: 2, skew: 0.3),
    'TIME': _m(0.05, 60, 1, unit: 's', decimals: 2, skew: 0.3),
    'PHASE': _m(0, 360, 0, unit: '°', decimals: 0),
    'SWING': _pct(0),
    'RISE': _ms(0),
    'FALL': _ms(0),
    'PAD %': _pct(0),
    'DETUNE': _m(-100, 100, 0, unit: 'ct', decimals: 0),
    'ENV': _bi(0),
    'MOD 1': _bi(0),
    'MOD 2': _bi(0),
  };

  /// Metadata for a continuous parameter, or null to keep the synthetic default.
  static Map<String, dynamic>? metadata(int id, String name) {
    final byId = _voiceStep(id) ?? _byId[id];
    if (byId != null) return {...byId};
    final key = name.trim().toUpperCase();
    final macro = RegExp(r'^MACRO \d+$').hasMatch(key);
    final spec = macro ? _pct(0) : _byName[key];
    return spec == null ? null : {...spec};
  }
}
