// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;

import 'package:flutter/painting.dart';

import 'core/skin_document.dart' show directParameter, nativeCaption, generatedComponentPrefix;
import 'core/skin_structure.dart' show fontHeightPerEm;
import 'preview_state.dart';
import 'parameter_settings.dart';
import 'tool_bridge.dart';

/// Labels, host widgets and the preview slider share the same plugin text.
/// An empty reading is intentional, including the inactive half of a label pair.
String previewCaption(
  Json node,
  PreviewState preview, {
  bool name = false,
  bool playing = false,
  bool sample = false,
}) {
  final handle = node['handle'];
  final spec = node['labelSpec'] as Json?;
  final id =
      node['previewParameter'] as int? ??
      directParameter(handle) ??
      (spec?['parameter'] as num?)?.toInt();
  final custom = sample ? null : preview.settings[id];
  final settings = sample ? null : custom ?? node['hostPreview'] as ParameterSettings?;
  final live = sample ? null : preview.reading(id);
  final snapshot = sample ? null : node['pluginReading'] as Json?;
  final moved = playing && preview.values.containsKey(id);
  // Offline, no plugin reading says which half of a normal/active pair is live:
  // only the active half receives text, the inactive (off) twin stays empty.
  if (!sample && live == null && snapshot == null && _isInactiveTwin(node, preview)) return '';
  if (name) {
    final caption = nativeCaption(handle);
    if (caption != null) return caption;
    // Empty plugin strings hide inactive labels, even after a dummy edit.
    if (live?['name'] == '' || (live?['name'] == null && snapshot?['name'] == '')) return '';
    final text =
        live?['name'] ??
        custom?.name ??
        snapshot?['name'] ??
        settings?.name ??
        node['hostName'] ??
        spec?['text'];
    if (text is String) return text == 'Parameter $id' ? '' : text;
    return sample ? 'Name' : '';
  }
  if (live?['display'] == '' || (live?['display'] == null && snapshot?['display'] == '')) return '';
  final display = live?['display'] ?? (custom == null && !moved ? (snapshot?['display']) : null);
  if (display is String) return display;
  final position = live != null || moved
      ? preview.value(id)
      : settings?.normalized ?? preview.value(id);
  if (settings != null && (settings.choices.isNotEmpty || spec?['choices'] == null)) {
    return settings.formatNormalized(position);
  }
  if (spec != null && spec['kind'] != 'Name') {
    return PreviewState.formatValue(spec, position);
  }
  if (sample) return 'Value';
  if (id == null &&
      node['definitionOwner']?.toString().startsWith(generatedComponentPrefix) == true) {
    return '—';
  }
  return '';
}

final _inactiveTwin = RegExp(r'(\soff$|\soff\s|inactive)', caseSensitive: false);

bool _isInactiveTwin(Json node, PreviewState preview) {
  final label = node['name']?.toString() ?? '';
  if (!label.startsWith('Filter Native')) return false;
  final gateParam = node['filterGateParameter'];
  if (gateParam is int) {
    final active = preview.isFilterGateActive(gateParam);
    final isOff =
        node['filterGateActive'] == false ||
        (node['filterGateActive'] != true && _inactiveTwin.hasMatch(label));
    return isOff ? active : !active;
  }
  final gates = node['previewGates'];
  if (gates is List && gates.isNotEmpty) return false;
  return _inactiveTwin.hasMatch(label);
}

/// Use the same single line in artboard coordinates for painting and sizing.
/// The host stores whole-pixel bounds, so round outwards only once.
class LabelLayout {
  LabelLayout(Json node, PreviewState preview, {bool playing = false, bool sample = false}) {
    final data = node['data'] as Json;
    final style = data['textStyle'] as Json? ?? {};
    final font = style['font'] as Json? ?? {};
    final literal = data['text']?.toString() ?? '';
    final content = literal.isNotEmpty || data['type'] == 'Text'
        ? literal
        : previewCaption(
            node,
            preview,
            name: data['type'] == 'Name',
            playing: playing,
            sample: sample,
          );
    final casing = style['case']?.toString().toLowerCase().replaceAll(' ', '');
    text = casing == 'uppercase' || casing == 'upper' ? content.toUpperCase() : content;
    final (horizontal, vertical) = nativeLabelPosition(style['justification']);
    alignment = Alignment(
      horizontal == 'left'
          ? -1
          : horizontal == 'right'
          ? 1
          : 0,
      vertical == 'top'
          ? -1
          : vertical == 'bottom'
          ? 1
          : 0,
    );
    final height = font['height'] as num?;
    // A generic projection explicitly leaves fontEm null and uses display
    // pixels. SDK templates do not have a projection yet.
    final em =
        (node['fontEm'] as num?)?.toDouble() ??
        (height == null
            ? 16.0
            : node.containsKey('fontEm')
            ? height.toDouble()
            : height / fontHeightPerEm);
    textStyle = TextStyle(
      inherit: false,
      fontFamily: font['name'] as String?,
      fontSize: em,
      fontWeight: switch (font['style']) {
        'Bold' => FontWeight.w700,
        'SemiBold' => FontWeight.w600,
        'Medium' => FontWeight.w500,
        'Light' => FontWeight.w300,
        _ => FontWeight.w400,
      },
    );
  }

  late final String text;
  late final TextStyle textStyle;
  late final Alignment alignment;

  Size get size {
    final painter = TextPainter(
      text: TextSpan(text: text, style: textStyle),
      maxLines: 1,
      textDirection: TextDirection.ltr,
    );
    try {
      painter.layout();
      return Size(
        math.max(1.0, painter.width.ceilToDouble()),
        math.max(1.0, painter.height.ceilToDouble()),
      );
    } finally {
      painter.dispose();
    }
  }
}

/// Native text position is stored as the combination of two justification axes.
(String, String) nativeLabelPosition(Object? value) {
  final tokens = value.toString().toLowerCase().split(RegExp(r'\s+'));
  final horizontal = tokens.contains('left') || tokens.contains('leftjustified')
      ? 'left'
      : tokens.contains('right')
      ? 'right'
      : 'horizontallyCentred';
  final vertical = tokens.contains('top')
      ? 'top'
      : tokens.contains('bottom')
      ? 'bottom'
      : 'verticallyCentred';
  return (horizontal, vertical);
}

Size? catalogueLabelSize(Json item, [PreviewState? preview]) {
  if (item['type'] != 'Label') return null;
  final nodes = item['nodes'];
  if (nodes is! List || nodes.length != 1 || nodes.single is! Json) return null;
  final node = nodes.single as Json;
  if (node['data'] is! Json) return null;
  // SDK entries initially remap their local Data handle to Parameter 0.
  final projected = <String, dynamic>{
    ...node,
    'handle': node['handle'] ?? 'Parameter 0',
    'previewParameter': node['previewParameter'] ?? 0,
  };
  final state = preview ?? PreviewState();
  final label = LabelLayout(projected, state);
  if (label.text.isNotEmpty) return label.size;
  final sample = LabelLayout(projected, state, sample: true);
  return sample.text.isEmpty ? null : sample.size;
}
