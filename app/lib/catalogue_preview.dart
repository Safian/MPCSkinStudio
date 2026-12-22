// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'core/bridge_types.dart';
import 'core/parameter_catalogue.dart';
import 'core/studio_log.dart';
import 'parameter_settings.dart';

/// Host metadata is a read-only preview source. Keep imported defaults out
/// of the project overrides so removing a catalogue actually unbinds it.
({Set<int> readings, Set<int> syntheticDefaults}) applyCataloguePreview(
  Json page,
  ParameterCatalogue catalogue,
) {
  if (catalogue.rows.isEmpty) {
    return (readings: const <int>{}, syntheticDefaults: const <int>{});
  }
  final key = catalogue.pageKey(page);
  if (catalogue.pages.isNotEmpty && key == null) {
    return (readings: const <int>{}, syntheticDefaults: const <int>{});
  }
  final watch = Stopwatch()..start();
  final descriptor = catalogue.pages[key];
  final entries = descriptor?['values'] as Json? ?? const {};
  page['graph'] = descriptor?['graph'];
  page['touchControls'] = descriptor?['touchControls'];
  page['detail'] = descriptor?['detail'];
  final ranges = descriptor?['ranges'] as Json? ?? const {};
  final rows = {for (final row in catalogue.rows) row['index'] as int: row};
  final defaults = page['defaults'] ??= <String, double>{};
  final settings = <int, ParameterSettings>{};
  final readings = <int, Json>{};
  final syntheticDefaults = <int>{};
  final isFallbackCatalogue = catalogue.channel == null && catalogue.pages.isEmpty;
  var skipped = 0;
  for (final entry in rows.entries) {
    final id = entry.key;
    final row = entry.value;
    try {
      final reading = ParameterCatalogue.reading(entries['$id'] ?? row['reading']);
      if (reading != null) {
        readings[id] = reading;
        defaults['$id'] = reading['value'];
      }
      final metadata = ranges['$id'] ?? row['metadata'];
      if (metadata != null && metadata['max'] > metadata['min']) {
        final name = reading?['name'] as String?;
        final silentDisplay = reading?['display'] == '';
        final effectiveMetadata = silentDisplay && metadata is Json && metadata['silent'] != true
            ? {...metadata, 'silent': true}
            : metadata;
        final setting = ParameterSettings.fromRow(id, {
          ...row,
          if (name != null && name.trim().isNotEmpty) 'name': name,
          'metadata': effectiveMetadata,
        }, reading?['value'] as double?);
        settings[id] = setting;
        if (reading == null) {
          defaults['$id'] = setting.normalizedDefault;
          if (isFallbackCatalogue && effectiveMetadata is Json) {
            final isSyntheticContinuous =
                effectiveMetadata['choices'] == null &&
                effectiveMetadata['min'] == 0 &&
                effectiveMetadata['max'] == 1 &&
                effectiveMetadata['interval'] == 0 &&
                effectiveMetadata['default'] == 0.5;
            final isSyntheticChoice =
                effectiveMetadata['choices'] is List && effectiveMetadata['default'] == 0;
            if (isSyntheticContinuous || isSyntheticChoice) {
              syntheticDefaults.add(id);
            }
          }
        }
      }
    } catch (error) {
      skipped++;
      StudioLog.warn('catalogue', 'Skipped invalid parameter $id on ${page['name'] ?? 'page'}: $error');
    }
  }
  page['graphRanges'] = settings;
  final layers = [page['nodes'], ...(page['overlays'] as Map? ?? const {}).values];
  for (final layer in layers.whereType<List>()) {
    for (final node in layer.whereType<Json>()) {
      final id = node['previewParameter'];
      final row = rows[id];
      if (id is! int || row == null) continue;
      node['hostName'] = row['name'];
      final reading = readings[id];
      if (reading != null) {
        node['pluginReading'] = reading;
      } else {
        node.remove('pluginReading');
      }
      node['studioDefault'] = readings.containsKey(id);
      final hostPreview = settings[id];
      final isSyntheticPlaceholder =
          hostPreview != null && syntheticDefaults.contains(id) && hostPreview.choices.isEmpty;
      if (hostPreview != null && !isSyntheticPlaceholder) {
        node['hostPreview'] = hostPreview;
      } else {
        node.remove('hostPreview');
      }
    }
  }
  StudioLog.info(
    'catalogue',
    'Applied ${settings.length} params (${readings.length} readings, '
        '${syntheticDefaults.length} synthetic, $skipped skipped) on ${page['name'] ?? 'page'}',
    durationMs: watch.elapsedMilliseconds,
  );
  return (readings: readings.keys.toSet(), syntheticDefaults: syntheticDefaults);
}

/// For imported pages without real plugin readings, pick the first active gate
/// step whenever every gate for a parameter has `min > 0` (`!hasZero`).
/// Handles `skin_document.dart`'s initial `0.0` defaults and synthetic `fromSkin()`
/// placeholders so gated panels (e.g. Osc A, LFO 1) stay visible in Play mode.
int inferDummyGateDefaults(
  Json page, {
  Set<int> readingParameters = const {},
  Set<int> syntheticDefaultParameters = const {},
}) {
  final defaults = (page['defaults'] as Json?) ?? <String, dynamic>{};
  final gateInfo =
      <int, ({int minStep, int steps, bool hasZero, List<(int, int, int)> ranges})>{};
  final layers = [page['nodes'], ...(page['overlays'] as Map? ?? const {}).values];
  for (final layer in layers.whereType<List>()) {
    for (final node in layer.whereType<Json>()) {
      for (final gate in (node['previewGates'] as List? ?? const []).whereType<Json>()) {
        final pid = gate['parameter'];
        final minStep = gate['min'];
        final maxStep = gate['max'];
        final steps = gate['steps'];
        if (pid is! int || minStep is! int || steps is! int || steps <= 1) continue;
        final upper = maxStep is int ? maxStep : minStep;
        final prev = gateInfo[pid];
        if (prev == null) {
          gateInfo[pid] = (
            minStep: minStep,
            steps: steps,
            hasZero: minStep == 0,
            ranges: [(minStep, upper, steps)],
          );
        } else {
          final isLower = minStep < prev.minStep;
          prev.ranges.add((minStep, upper, steps));
          gateInfo[pid] = (
            minStep: isLower ? minStep : prev.minStep,
            steps: isLower ? steps : prev.steps,
            hasZero: prev.hasZero || minStep == 0,
            ranges: prev.ranges,
          );
        }
      }
    }
  }
  final inferred = <int>[];
  for (final entry in gateInfo.entries) {
    final pid = entry.key;
    final info = entry.value;
    if (readingParameters.contains(pid) || info.hasZero || info.minStep <= 0) continue;
    final key = '$pid';
    final current = (defaults[key] as num?)?.toDouble();
    final isMissingOrZero = current == null || current == 0.0;
    final isInactiveSynthetic =
        syntheticDefaultParameters.contains(pid) &&
        current != null &&
        !info.ranges.any((r) {
          final step = (current * (r.$3 - 1)).round();
          return step >= r.$1 && step <= r.$2;
        });
    if (isMissingOrZero || isInactiveSynthetic) {
      defaults[key] = (info.minStep / (info.steps - 1)).clamp(0.0, 1.0);
      inferred.add(pid);
    }
  }
  if (defaults.isNotEmpty) page['defaults'] = defaults;
  if (inferred.isNotEmpty) {
    inferred.sort();
    StudioLog.info(
      'projection',
      'Inferred ${inferred.length} DUMMY gate defaults on ${page['name'] ?? 'page'}: '
          '${inferred.take(12).toList()}${inferred.length > 12 ? '…' : ''}',
    );
  }
  return inferred.length;
}

/// When a downloaded skin uses a synthesized `fromSkin()` catalogue without
/// host `pages` metadata, infer `page['graph']` from the page's Overlay Marker
/// and bound `previewParameter` nodes so `playDisplay` / `studioCurves` render.
void inferSkinGraph(Json page) {
  if (page['graph'] != null) return;
  final nodes = (page['nodes'] as List? ?? const []).whereType<Json>().toList();
  String? viewId;
  var hasCurveFrame = false;
  for (final node in nodes) {
    final name = node['name'] as String? ?? '';
    if (viewId == null && name.startsWith('Overlay Marker ')) {
      final token = name.substring('Overlay Marker '.length).trim().split(RegExp(r'\s+')).first;
      if (token.isNotEmpty) viewId = token.toLowerCase();
    } else if (name.startsWith('Host Curve Frame ')) {
      hasCurveFrame = true;
    }
  }
  if (viewId == null) return;

  int findParam(List<String> terms, {int fallback = -1}) {
    for (final node in nodes) {
      final pid = node['previewParameter'];
      if (pid is! int) continue;
      final label = '${node['name'] ?? ''} ${node['hostName'] ?? ''}'.toLowerCase();
      if (terms.any(label.contains)) return pid;
    }
    return fallback;
  }

  if (viewId == 'play1') {
    final atk = findParam(const ['env attack']);
    final dec = findParam(const ['env decay']);
    final sus = findParam(const ['env sustain']);
    final rel = findParam(const ['env release']);
    if (atk < 0 && dec < 0 && sus < 0 && rel < 0) return;
    final lfoShape = findParam(const ['lfo shape', 'lfo wave']);
    final oscWave = findParam(const ['osc wave', 'wave']);
    page['graph'] = {
      'kind': 'play',
      'inputs': [atk, dec, sus, rel, lfoShape, oscWave],
      'compact': false,
    };
    return;
  }

  if (!hasCurveFrame) return;

  String? curveKind;
  if (viewId.startsWith('env')) {
    curveKind = 'env';
  } else if (viewId.startsWith('lfo') ||
      viewId.startsWith('rnd') ||
      viewId == 'filter1' ||
      viewId == 'filter2' ||
      viewId == 'filternote' ||
      viewId == 'filtervelo') {
    curveKind = viewId;
  } else if (viewId.startsWith('osc') && viewId != 'oscnoise') {
    curveKind = 'osc';
  }
  if (curveKind == null) return;

  if (curveKind == 'env') {
    page['graph'] = {
      'kind': 'env',
      'inputs': [
        findParam(const ['attack']),
        findParam(const ['decay']),
        findParam(const ['sustain']),
        findParam(const ['release']),
        findParam(const ['attack curve', 'atk curve', 'slope']),
        findParam(const ['decay curve', 'dec curve']),
        findParam(const ['release curve', 'rel curve']),
        findParam(const ['delay']),
        findParam(const ['hold']),
      ],
    };
  } else if (curveKind == 'filter1' || curveKind == 'filter2') {
    page['graph'] = {
      'kind': curveKind,
      'inputs': [
        findParam(const ['cutoff', 'freq']),
        findParam(const ['resonance', 'reso']),
      ],
    };
  } else {
    page['graph'] = {
      'kind': curveKind,
      'inputs': [
        findParam(const ['shape', 'wave', 'type']),
        findParam(const ['phase', 'rate', 'amount', 'depth']),
      ],
    };
  }
}
