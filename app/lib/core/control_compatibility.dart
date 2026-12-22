// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'skin_structure.dart' show plainCount;

/// Only one-to-one conversions. Two axes, ADSR stages and radio groups
/// need an explicit mapping and must never collapse to a single parameter.
List<String>? _fields(Object? type, Map data) {
  switch (type) {
    case 'Image':
    case 'Separator':
    case 'Path':
      return const [];
    case 'Button':
      if (data['numButtonsInGroup'] != 1) return null;
      return const ['handleName'];
    case 'Indicator':
      if (data['numIndicatorsInGroup'] != 1) return null;
      return const ['handleName'];
    case 'Knob':
    case 'Slider':
    case 'Label':
    case 'ComboBox':
    case 'HaloDisplay':
      return const ['handleName'];
    case 'Plotter':
      return const ['dataHandle'];
    case 'Meter':
      // The SDK kit's meter uses one input for both. A dedicated peak,
      // hold or RMS binding cannot be discarded.
      if (data['peakHandle'] != data['rmsHandle']) return null;
      return const ['peakHandle', 'rmsHandle'];
    default:
      return null;
  }
}

Object? _variant(Object? type, Map data) => switch (type) {
  'Knob' => (data['knobType'], data['polarity']),
  'Slider' => (data['sliderType'], data['direction'], data['isBipolar']),
  'Label' => data['type'],
  'Separator' => data['separatorType'],
  _ => null,
};

bool _parameter(Object? value) {
  if (value is! String || !RegExp(r'^Parameter [0-9]+$').hasMatch(value)) return false;
  final index = int.tryParse(value.substring('Parameter '.length));
  return index != null && index >= 0 && index < plainCount;
}

/// Returns the fields to wire on the new control. Both the UI and the
/// snapshot editor use these rules; the editor reads the authoritative SDK
/// template and original remapping again, never attributes from the request.
Map<String, String>? replacementHandles({
  required Object? oldType,
  required Object? oldData,
  required Object? bindings,
  required Object? newType,
  required Object? newData,
}) {
  if (oldData is! Map || newData is! Map || bindings is! List) return null;
  final before = _fields(oldType, oldData), after = _fields(newType, newData);
  if (before == null || after == null || before.isEmpty != after.isEmpty) return null;
  if (oldType == newType && _variant(oldType, oldData) == _variant(newType, newData)) return null;
  for (final entry in oldData.entries) {
    final key = entry.key.toString();
    if ((key == 'handleName' || key.endsWith('Handle') || key.endsWith('HandleName')) &&
        !before.contains(key) &&
        entry.value != 'Invalid') {
      return null;
    }
  }
  if (before.isEmpty) return bindings.isEmpty ? const {} : null;
  final handle = oldData[before.first];
  if (handle is! String || handle.isEmpty || handle == 'Invalid') return null;
  if (bindings.isEmpty) {
    if (!_parameter(handle)) return null;
  } else {
    if (bindings.length != 1 || bindings.single is! Map) return null;
    final row = bindings.single as Map;
    if (row['alias'] != handle || !_parameter(row['value'])) return null;
  }
  if (after.any((key) => newData[key] is! String || newData[key] == 'Invalid')) return null;
  return {for (final key in after) key: handle};
}
