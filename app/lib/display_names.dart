// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'core/skin_document.dart' show generatedComponentIdentifier;

bool isInternalComponentId(Object? value) =>
    value is String && generatedComponentIdentifier.hasMatch(value);

const _terms = {
  'fx': 'FX',
  'lfo': 'LFO',
  'midi': 'MIDI',
  'adsr': 'ADSR',
  'eq': 'EQ',
  'xy': 'XY',
  'mpc': 'MPC',
  'osc': 'Oscillator',
  'env': 'Envelope',
  'hdr': 'Header',
  'uni': 'Unipolar',
  'bi': 'Bipolar',
  'rnd': 'Random',
  'hbar': 'Horizontal bar',
  'vbar': 'Vertical bar',
  'prev': 'Previous',
};
final _wordBreak = RegExp(r'([a-z0-9])([A-Z])|([A-Z])([A-Z][a-z])');
final _dimensions = RegExp(r'(_\d+x\d+|W\d{2,})(?=[A-Z_]|$)');
final _separator = RegExp(r'[_\s]+');

/// Presentation only. Keep the original identifier for selection, search and edits.
String displayName(Object? input) {
  final raw = input?.toString().trim() ?? '';
  if (isInternalComponentId(raw)) return 'Component';
  final words = raw
      .replaceAll(_dimensions, ' ')
      .replaceAllMapped(_wordBreak, (m) => '${m[1] ?? m[3]} ${m[2] ?? m[4]}')
      .split(_separator);
  final label = [
    for (final word in words)
      if (word.isNotEmpty && word != 'Native' && word != 'native')
        _terms[word.toLowerCase()] ?? word,
  ].join(' ');
  if (label.isEmpty) return raw.isEmpty ? 'Untitled' : raw;
  return label[0].toUpperCase() + label.substring(1);
}
