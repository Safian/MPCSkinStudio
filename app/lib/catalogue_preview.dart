// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'core/bridge_types.dart';
import 'core/parameter_catalogue.dart';
import 'core/skin_document.dart' show nativeCaption;
import 'core/studio_log.dart';
import 'parameter_settings.dart';
import 'synthyboy_offline.dart';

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
  _inferFilterTwinGates(page);
  StudioLog.info(
    'catalogue',
    'Applied ${settings.length} params (${readings.length} readings, '
        '${syntheticDefaults.length} synthetic, $skipped skipped) on ${page['name'] ?? 'page'}',
    durationMs: watch.elapsedMilliseconds,
  );
  return (readings: readings.keys.toSet(), syntheticDefaults: syntheticDefaults);
}

final _filterInactiveTwin = RegExp(r'(\soff$|\soff\s|inactive)', caseSensitive: false);
final _filterTwinSuffix = RegExp(r'\s+(?:off|inactive)$', caseSensitive: false);

String _gateSignature(Json node) {
  final gates = (node['previewGates'] as List? ?? const []).whereType<Json>().toList();
  final parts = [
    for (final g in gates)
      '${g['local'] ?? g['parameter']}:${g['min']}:${g['max']}:${g['steps']}',
  ]..sort();
  return parts.join('|');
}

({int parameter, bool fromPowerButton})? _inferFilterTwinGates(Json page) {
  final layers = [page['nodes'], ...(page['overlays'] as Map? ?? const {}).values];
  int? powerParam;
  int? veilParam;
  for (final layer in layers.whereType<List>()) {
    for (final node in layer.whereType<Json>()) {
      final name = (node['name'] as String? ?? '').trim().toLowerCase();
      if (powerParam == null && name == 'filter native power' && node['previewParameter'] is int) {
        powerParam = node['previewParameter'] as int;
      } else if (veilParam == null && name == 'off veil') {
        for (final gate in (node['previewGates'] as List? ?? const []).whereType<Json>()) {
          if (gate['steps'] == 2 && gate['min'] == 0 && gate['max'] == 0 && gate['parameter'] is int) {
            veilParam = gate['parameter'] as int;
            break;
          }
        }
      }
    }
  }
  final gateParam = powerParam ?? veilParam;
  if (gateParam == null) return null;

  for (final layer in layers.whereType<List>()) {
    final labels = layer
        .whereType<Json>()
        .where(
          (n) => n['type'] == 'Label' && (n['name'] as String? ?? '').startsWith('Filter Native'),
        )
        .toList();
    if (labels.isEmpty) continue;
    final byName = <String, List<Json>>{};
    for (final label in labels) {
      byName.putIfAbsent(label['name'] as String, () => []).add(label);
    }
    for (final offNode in labels) {
      final offName = offNode['name'] as String;
      if (!_filterInactiveTwin.hasMatch(offName)) continue;
      final baseName = offName.replaceFirst(_filterTwinSuffix, '');
      final onMatches = baseName == offName ? const <Json>[] : (byName[baseName] ?? const <Json>[]);
      final offSig = _gateSignature(offNode);
      final offHasGate = (offNode['previewGates'] as List? ?? const []).whereType<Json>().any(
        (g) => g['parameter'] == gateParam,
      );
      if (offHasGate) continue;
      if (onMatches.isNotEmpty) {
        for (final onNode in onMatches) {
          if (_gateSignature(onNode) == offSig) {
            onNode['filterGateParameter'] = gateParam;
            onNode['filterGateActive'] = true;
            offNode['filterGateParameter'] = gateParam;
            offNode['filterGateActive'] = false;
          }
        }
      } else if ((offNode['previewGates'] as List? ?? const []).isEmpty) {
        offNode['filterGateParameter'] = gateParam;
        offNode['filterGateActive'] = false;
      }
    }
  }
  return (parameter: gateParam, fromPowerButton: powerParam != null);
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
  final filterGate = _inferFilterTwinGates(page);
  if (filterGate != null &&
      filterGate.fromPowerButton &&
      !readingParameters.contains(filterGate.parameter)) {
    final key = '${filterGate.parameter}';
    final current = (defaults[key] as num?)?.toDouble();
    if (current == null || current == 0.0 || syntheticDefaultParameters.contains(filterGate.parameter)) {
      defaults[key] = 1.0;
      page['defaults'] = defaults;
    }
  }
  _inferVoiceOfflineDefaults(
    page,
    layers: layers,
    defaults: defaults,
    readingParameters: readingParameters,
  );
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

void _inferVoiceOfflineDefaults(
  Json page, {
  required List<Object?> layers,
  required Json defaults,
  required Set<int> readingParameters,
}) {
  var hasVoiceGrid = false;
  for (final layer in layers.whereType<List>()) {
    for (final node in layer.whereType<Json>()) {
      final pid = node['previewParameter'];
      if (pid == 413 || (pid is int && pid >= 131 && pid <= 178)) {
        hasVoiceGrid = true;
        break;
      }
      for (final gate in (node['previewGates'] as List? ?? const []).whereType<Json>()) {
        if (gate['parameter'] == 413) {
          hasVoiceGrid = true;
          break;
        }
      }
      if (hasVoiceGrid) break;
    }
    if (hasVoiceGrid) break;
  }
  if (!hasVoiceGrid) return;
  if (!readingParameters.contains(413)) {
    defaults.putIfAbsent('413', () => 0.0);
  }
  final ranges = page['graphRanges'] as Map?;
  for (final layer in layers.whereType<List>()) {
    for (final node in layer.whereType<Json>()) {
      final pid = node['previewParameter'];
      if (pid is! int) continue;
      final isVoiceParam = (pid >= 131 && pid <= 178) || pid == 413 || pid == 414 || pid == 415;
      if (!isVoiceParam || readingParameters.contains(pid)) continue;
      final meta = SynthyBoyOffline.metadata(pid, node['hostName']?.toString() ?? '');
      if (meta == null) continue;
      final setting = ParameterSettings.fromRow(pid, {
        'name': node['hostName'] ?? node['name'] ?? 'Parameter $pid',
        'metadata': meta,
      }, null);
      if (node['hostPreview'] == null) {
        node['hostPreview'] = setting;
      }
      if (ranges != null && ranges[pid] == null) {
        ranges[pid] = setting;
      }
      final key = '$pid';
      final current = (defaults[key] as num?)?.toDouble();
      if (current == null || (pid != 413 && pid != 414 && current == 0.0)) {
        defaults[key] = setting.normalizedDefault;
      }
    }
  }
  if (defaults.isNotEmpty) page['defaults'] = defaults;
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

  int findParam(
    List<String> terms, {
    int fallback = -1,
    List<String> exclude = const [],
  }) {
    bool isInactiveOrButton(Json node, String label) =>
        node['type'] == 'Button' ||
        _filterInactiveTwin.hasMatch(label) ||
        node['handle']?.toString().startsWith('FromGesture/') == true;

    for (final term in terms) {
      int? fallbackMatch;
      for (final node in nodes) {
        final pid = node['previewParameter'];
        if (pid is! int) continue;
        final caption = nativeCaption(node['handle']) ?? '';
        final specText = node['labelSpec']?['text']?.toString() ?? '';
        final label = '${node['name'] ?? ''} ${node['hostName'] ?? ''} $caption $specText'
            .toLowerCase();
        if (!label.contains(term)) continue;
        if (exclude.any(label.contains)) continue;
        if (!isInactiveOrButton(node, label)) return pid;
        fallbackMatch ??= pid;
      }
      if (fallbackMatch != null) return fallbackMatch;
    }
    return fallback;
  }

  if (viewId == 'play1') {
    final atk = findParam(const ['env attack', 'attack'], exclude: const ['curve']);
    final dec = findParam(const ['env decay', 'decay'], exclude: const ['curve']);
    final sus = findParam(const ['env sustain', 'sustain']);
    final rel = findParam(const ['env release', 'release'], exclude: const ['curve']);
    if (atk < 0 && dec < 0 && sus < 0 && rel < 0) return;
    final lfoShape = findParam(const ['lfo shape', 'lfo wave', 'envlfo shape']);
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
        findParam(const ['attack'], exclude: const ['curve']),
        findParam(const ['decay'], exclude: const ['curve']),
        findParam(const ['sustain']),
        findParam(const ['release'], exclude: const ['curve']),
        findParam(const ['attack curve', 'atk curve', 'a curve', 'slope']),
        findParam(const ['decay curve', 'dec curve', 'd curve']),
        findParam(const ['release curve', 'rel curve', 'r curve']),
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
        findParam(const ['waveform', 'lfo shape', 'envlfo shape', 'shape', 'wave', 'type']),
        findParam(const ['phase', 'start', 'rate', 'amount', 'depth']),
      ],
    };
  }
}
