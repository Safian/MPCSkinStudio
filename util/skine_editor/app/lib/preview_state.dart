// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'tool_bridge.dart';

/// Offline normalized state only: never writes a plugin parameter or source file.
class PreviewState {
  final Map<int, double> values = {};

  double value(int? parameter) => parameter == null ? 0 : values[parameter] ?? 0;

  void set(int parameter, double value) {
    if (parameter >= 0 && value.isFinite) {
      values[parameter] = value.clamp(0.0, 1.0).toDouble();
    }
  }

  bool visible(Json node) {
    for (final gate in (node['previewGates'] as List? ?? []).cast<Json>()) {
      final parameter = gate['parameter'] as int;
      if (!values.containsKey(parameter)) continue;
      final step = (value(parameter) * ((gate['steps'] as int)-1)).round();
      if (step < (gate['min'] as int) || step > (gate['max'] as int)) return false;
    }
    return true;
  }

  int frame(int? parameter, int frames, {bool invert = false}) {
    if (frames <= 1) return 0;
    final v = value(parameter);
    return ((invert ? 1-v : v) * (frames-1)).round();
  }

  void clear() => values.clear();
}
