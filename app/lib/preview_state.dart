// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;

import 'tool_bridge.dart';
import 'parameter_settings.dart';

typedef EditPageGateInfo = ({int fallbackStep, int steps, Set<int> activeSteps});

/// Live readings and local preview state stay separate from the skin and host writes.
class PreviewState {
  Map<int, Json> live = const {};
  bool mockMode = false;
  int? activeParameter;
  final Map<int, DateTime> _localHoldUntil = {};

  /// Marks [parameter] as actively driven by local touch/pointer interaction so
  /// incoming MPC readings do not echo back and fight the user's finger.
  void beginInteraction(int parameter) {
    activeParameter = parameter;
    _localHoldUntil.remove(parameter);
  }

  /// Releases [parameter] with a brief settle window so stale in-flight MPC
  /// readings from before the gesture completed cannot snap the control back.
  void endInteraction(int parameter, {Duration hold = const Duration(milliseconds: 650)}) {
    if (activeParameter == parameter) activeParameter = null;
    _localHoldUntil[parameter] = DateTime.now().add(hold);
  }

  bool isLocallyControlled(int parameter) {
    if (activeParameter == parameter) return true;
    final until = _localHoldUntil[parameter];
    if (until == null) return false;
    if (DateTime.now().isBefore(until)) return true;
    _localHoldUntil.remove(parameter);
    return false;
  }

  /// True while a parameter is actively dragged or still inside its settle window.
  bool get hasLocalHold {
    if (activeParameter != null) return true;
    if (_localHoldUntil.isEmpty) return false;
    final now = DateTime.now();
    _localHoldUntil.removeWhere((_, until) => !now.isBefore(until));
    return _localHoldUntil.isNotEmpty;
  }

  Json? reading(int? id) {
    if (mockMode || id == null) return null;
    if (isLocallyControlled(id)) return null;
    return live[id];
  }

  Map<int, ParameterSettings> settings = {};
  final Map<int, double> values = {};

  /// Engine defaults of the open page's parameters: a parameter nobody moved shows and gates at its default.
  Map<int, double> defaults = {};

  /// UI-local SDK handles (`Local/<range>/<id>`, e.g. the keyboard layer) as a selected step.
  /// Unset handles start on step zero, like parameters without a supplied default.
  final Map<String, int> locals = {};

  /// Focus rings are host runtime state; they are drawn only when requested.
  bool showFocus = false;

  /// Per-page fallback steps for Edit mode when a gate parameter hides all interactive controls.
  Map<int, EditPageGateInfo> editPageGates = const {};

  /// Enables [editPageGates] fallback (on in Edit mode, off in Play/live preview mode).
  bool editGateFallback = true;

  /// Overlay definition (opened by a `Show Overlay` action) drawn over the page, or null.
  String? overlay;

  /// Indicator groups: member `id` of `count` lights when the bound value selects that step.
  bool indicatorOn(int? parameter, int id, int count) =>
      parameter != null && count > 1 && (value(parameter) * (count - 1)).round() == id;

  /// Fraction [from, to] of a slider track that the revealed image covers.
  (double, double) reveal(String? type, double v) => switch (type) {
    'Inverted' => (1 - v, 1.0),
    'Bipolar' => v >= 0.5 ? (0.5, v) : (v, 0.5),
    _ => (0.0, v),
  };

  /// The host display string of a Value label (mirror of skin_document.value_text; shell-mpc/kit/param_source.h, core/src/params.cpp).
  static String formatValue(Map<String, dynamic> spec, double normalized) {
    if (spec['text'] != null) return spec['text'] as String;
    final lo = (spec['min'] as num).toDouble(), hi = (spec['max'] as num).toDouble();
    final p = normalized.clamp(0.0, 1.0).toDouble();
    final skew = (spec['skew'] as num?)?.toDouble() ?? 1.0;
    double plain;
    if (spec['scale'] == 'stepped') {
      final index = (p * (hi - lo)).round();
      final choices = spec['choices'] as List?;
      if (choices != null && index >= 0 && index < choices.length) return choices[index].toString();
      plain = lo + index;
    } else {
      plain =
          lo +
          (hi - lo) *
              (spec['scale'] == 'exp_skew' && skew != 0 ? math.pow(p, 1 / skew).toDouble() : p);
    }
    final format =
        (spec['format'] as Map?)?.cast<String, dynamic>() ??
        {
          'style': 'plain',
          'unit': 'none',
          'decimals': (spec['decimals'] as num?)?.toInt() ?? 0,
          'pan': false,
        };
    final style = format['style'],
        unit = format['unit'],
        decimals = (format['decimals'] as num).toInt();
    if (style == 'int') return plain.round().toString();
    if (style == 'voicegrid') {
      // shell-mpc/ui/voice_grid.h formatValue
      final val = plain * 0.01,
          amount = (val.sign * (val.abs() * 100 + 0.5).floor()).toInt(),
          row = (format['row'] as num).toInt();
      if (val.abs() < 0.005) {
        return row == 0
            ? 'MID'
            : row == 1
            ? '0 c'
            : '0%';
      }
      if (row == 0) return amount > 0 ? '${amount}R' : '${-amount}L';
      return '${amount > 0 ? '+' : '-'}${amount.abs()}${row == 1 ? ' c' : '%'}';
    }
    if (style == 'modamount') {
      // overlay/ui_bind.h formatModAmount
      final tenths = (plain * 10).round(), sign = tenths >= 0 ? '+' : '-';
      return tenths % 10 == 0
          ? '$sign${(tenths / 10).abs().toStringAsFixed(0)}%'
          : '$sign${(tenths / 10).abs().toStringAsFixed(1)}%';
    }
    if (style == 'plain') return plain.toStringAsFixed(decimals);
    final dec = math.min(decimals, 2);
    double zero(double v, int n) => v.abs() < 0.5 * math.pow(10, -n) ? 0.0 : v;
    String signed(double v, int n) => '${v >= 0 ? '+' : '-'}${v.abs().toStringAsFixed(n)}';
    switch (unit) {
      case 'percent':
        if (lo < 0 && hi > 0 && format['pan'] == true) {
          return plain.abs() < 0.5
              ? 'C'
              : '${plain < 0 ? 'L' : 'R'} ${plain.abs().toStringAsFixed(0)}';
        }
        return '${lo < 0 ? signed(zero(plain, dec), dec) : zero(plain, dec).toStringAsFixed(dec)}%';
      case 'cents':
        return '${signed(zero(plain, 0), 0)} ct';
      case 'semitone':
        return '${signed(zero(plain, dec), dec)} st';
      case 'Hz':
        return plain >= 1000
            ? '${(plain / 1000).toStringAsFixed(2)} kHz'
            : plain < 10
            ? '${plain.toStringAsFixed(2)} Hz'
            : plain < 100
            ? '${plain.toStringAsFixed(1)} Hz'
            : '${plain.toStringAsFixed(0)} Hz';
      case 'ms':
        return plain >= 1000
            ? '${(plain / 1000).toStringAsFixed(2)} s'
            : plain < 10
            ? '${plain.toStringAsFixed(1)} ms'
            : '${plain.toStringAsFixed(0)} ms';
      case 'dB':
        return '${signed(zero(plain, 1), 1)} dB';
      case 'degrees':
        return '${zero(plain, 0).toStringAsFixed(0)}\u00b0';
      case 'beats':
        return '${plain.toStringAsFixed(2)} beat';
      case 'voices':
        return plain == 1 ? '1 voice' : '${plain.toStringAsFixed(0)} voices';
    }
    return zero(plain, dec).toStringAsFixed(dec);
  }

  /// A button of a group is lit when its id is the selected step of the group; a single button is lit from 0.5.
  static bool buttonLit(double value, Map<String, dynamic> data) {
    final count = (data['numButtonsInGroup'] as num?)?.toInt() ?? 1;
    return count > 1
        ? (value * (count - 1)).round() == ((data['buttonId'] as num?)?.toInt() ?? 0)
        : value >= 0.5;
  }

  double value(int? parameter) {
    if (parameter == null || parameter < 0) return 0;
    if (isLocallyControlled(parameter) && values.containsKey(parameter)) {
      return values[parameter]!;
    }
    return (reading(parameter)?['value'] as num?)?.toDouble() ??
        values[parameter] ??
        settings[parameter]?.normalized ??
        defaults[parameter] ??
        0;
  }

  void setLocal(String handle, int? step) {
    if (step == null) {
      locals.remove(handle);
    } else if (step >= 0) {
      locals[handle] = step;
    }
  }

  void set(int parameter, double value) {
    if (parameter >= 0 && value.isFinite) {
      values[parameter] =
          settings[parameter]?.snapNormalized(value) ?? value.clamp(0.0, 1.0).toDouble();
    }
  }

  // Host compositing cues are not part of the skin's visible artwork.
  static final _overlayCue = RegExp(r'^Overlay (?:Marker|Instance|Background Sentinel)\b');
  static final _inactiveTwin = RegExp(r'(\soff$|\soff\s|inactive)', caseSensitive: false);
  static const _decorativeTypes = {
    'Label',
    'Image',
    'Focus',
    'Separator',
    'Path',
    'Decorator',
    'MenuOverlay',
  };

  /// Computes per-parameter fallback steps so Edit mode never renders a gated page empty
  /// when live or default parameter values select a state with zero interactive controls.
  void configureEditPageGates(Iterable<Json> nodes) {
    final stepsByPid = <int, int>{};
    final interactiveCounts = <int, Map<int, int>>{};
    final allCounts = <int, Map<int, int>>{};
    for (final node in nodes) {
      final type = node['type'];
      if (type == 'MenuOverlay') continue;
      if (type == 'Image' && _overlayCue.hasMatch(node['name'] as String? ?? '')) continue;
      final isDecorative = _decorativeTypes.contains(type);
      for (final gate in (node['previewGates'] as List? ?? const []).whereType<Json>()) {
        if (gate['local'] != null) continue;
        final pid = gate['parameter'];
        final min = gate['min'];
        final max = gate['max'];
        final steps = gate['steps'];
        if (pid is! int || min is! int || max is! int || steps is! int || steps <= 1) continue;
        final trackedSteps = stepsByPid.putIfAbsent(pid, () => steps);
        if (steps != trackedSteps) continue;
        final lo = min.clamp(0, steps - 1);
        final hi = max.clamp(0, steps - 1);
        if (lo > hi) continue;
        final all = allCounts.putIfAbsent(pid, () => <int, int>{});
        final interactive = isDecorative
            ? null
            : interactiveCounts.putIfAbsent(pid, () => <int, int>{});
        for (var s = lo; s <= hi; s++) {
          all[s] = (all[s] ?? 0) + 1;
          if (interactive != null) {
            interactive[s] = (interactive[s] ?? 0) + 1;
          }
        }
      }
    }
    final next = <int, EditPageGateInfo>{};
    for (final entry in stepsByPid.entries) {
      final pid = entry.key;
      final steps = entry.value;
      final iCounts = interactiveCounts[pid];
      final counts = (iCounts != null && iCounts.isNotEmpty) ? iCounts : allCounts[pid];
      if (counts == null || counts.isEmpty) continue;
      final activeSteps = counts.keys.toSet();
      var fallbackStep = activeSteps.first;
      var bestCount = -1;
      for (final s in activeSteps) {
        final c = counts[s] ?? 0;
        if (c > bestCount || (c == bestCount && s < fallbackStep)) {
          bestCount = c;
          fallbackStep = s;
        }
      }
      next[pid] = (fallbackStep: fallbackStep, steps: steps, activeSteps: activeSteps);
    }
    editPageGates = next;
  }

  /// Whether a paired filter active/inactive control bound to [parameter] is active.
  /// Defaults to active (`true`) offline when no reading or explicit value exists.
  bool isFilterGateActive(int? parameter) {
    if (parameter == null || parameter < 0) return true;
    if (isLocallyControlled(parameter) && values.containsKey(parameter)) {
      return values[parameter]! >= 0.5;
    }
    final liveVal = reading(parameter)?['value'];
    if (liveVal is num) return liveVal.toDouble() >= 0.5;
    if (values.containsKey(parameter)) return values[parameter]! >= 0.5;
    if (settings.containsKey(parameter)) return settings[parameter]!.normalized >= 0.5;
    if (defaults.containsKey(parameter)) return defaults[parameter]! >= 0.5;
    return true;
  }

  bool visible(Json node, {bool allLayers = false}) {
    if (node['type'] == 'Image' && _overlayCue.hasMatch(node['name'] as String? ?? '')) {
      return false;
    }
    if (allLayers) return true;
    // `whenVisible: WhenFocussed` entries (focus rings) exist only while their parent has hardware focus.
    if ((node['bounds'] as Json?)?['whenVisible'] == 'WhenFocussed' && !showFocus) return false;
    for (final gate in (node['previewGates'] as List? ?? []).cast<Json>()) {
      final local = gate['local'] as String?;
      final int step;
      if (local != null) {
        step = locals[local] ?? 0;
      } else {
        final parameter = gate['parameter'] as int;
        final steps = gate['steps'] as int;
        var rawStep = (value(parameter) * (steps - 1)).round();
        if (editGateFallback) {
          final info = editPageGates[parameter];
          if (info != null && info.steps == steps && !info.activeSteps.contains(rawStep)) {
            rawStep = info.fallbackStep;
          }
        }
        step = rawStep;
      }
      if (step < (gate['min'] as int) || step > (gate['max'] as int)) return false;
    }
    final filterGate = node['filterGateParameter'];
    if (filterGate is int) {
      final active = isFilterGateActive(filterGate);
      final isOff =
          node['filterGateActive'] == false ||
          (node['filterGateActive'] != true &&
              _inactiveTwin.hasMatch(node['name']?.toString() ?? ''));
      if (isOff ? active : !active) return false;
    }
    return true;
  }

  int frame(int? parameter, int frames, {bool invert = false}) {
    if (frames <= 1) return 0;
    final v = value(parameter);
    return ((invert ? 1 - v : v) * (frames - 1)).round();
  }

  void clear() {
    activeParameter = null;
    _localHoldUntil.clear();
    values.clear();
    locals.clear();
    showFocus = false;
    editPageGates = const {};
    overlay = null;
  }
}
