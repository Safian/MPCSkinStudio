// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:math' as math;
import 'dart:typed_data';

import 'dart:ui';

import 'document.dart';
import 'tool_bridge.dart';

bool canPlaceAgentElement(StudioDocument doc) =>
    !doc.generic && !doc.livePreview && doc.projection?['editablePage'] == true;

class AiScreenElement {
  const AiScreenElement(this.title, this.projection, this.part);

  final String title;
  final Json projection;
  final Json part;

  factory AiScreenElement.fromReply(StudioDocument doc, Json reply) {
    final label = reply['label'];
    if (label is! String || label.trim().isEmpty || label.length > 120) {
      throw const BridgeException('The proposed element needs a short label.');
    }
    final parameter = reply['parameter'];
    int dimension(String key, int fallback) {
      final value = reply[key];
      if (value is! num || !value.isFinite || value < 16 || value > 1280) {
        return fallback;
      }
      return value.round();
    }

    return switch (reply['kind']) {
      'label' => AiScreenElement._place(
        doc,
        label.trim(),
        dimension('width', 140),
        dimension('height', 36),
        {'sdk': 'label-text', 'text': label.trim(), 'height': 21, 'colour': 'FFF2F2F2'},
      ),
      'knob' when parameter is int && doc.preview.settings.containsKey(parameter) =>
        AiScreenElement._knob(doc, label.trim(), dimension('width', 70), parameter),
      _ => throw const BridgeException('Use a label or a knob with a known parameter.'),
    };
  }

  static AiScreenElement voiceLabel(StudioDocument doc, String text) {
    final canvasWidth = (doc.projection?['rect'] as List?)?[2] as num?;
    return AiScreenElement.fromReply(doc, {
      'kind': 'label',
      'label': text,
      'width': math.min(canvasWidth ?? 1280, math.max(140, 18 + text.length * 11)),
    });
  }

  static AiScreenElement image(StudioDocument doc, Uint8List png, int width, int height) {
    final scale = math.min(1.0, 240 / math.max(width, height));
    return AiScreenElement._place(
      doc,
      'Generated artwork',
      math.max(1, (width * scale).round()),
      math.max(1, (height * scale).round()),
      {'sdk': 'image', 'bytes': png},
    );
  }

  static AiScreenElement _knob(StudioDocument doc, String label, int size, int parameter) {
    final side = size.clamp(30, 180);
    return AiScreenElement._place(doc, label, side, side, {
      'sdk': 'knob-nolabel',
      'parameter': parameter,
    });
  }

  static AiScreenElement _place(StudioDocument doc, String title, int w, int h, Json part) {
    final projection = doc.projection;
    if (projection == null || !canPlaceAgentElement(doc)) {
      throw const BridgeException('Open an editable native screen first.');
    }
    final origin = doc.suggestedPlacement(Size(w.toDouble(), h.toDouble()));
    if (origin == null) throw const BridgeException('The element does not fit on this screen.');
    return AiScreenElement(title, projection, {
      ...part,
      'name': title,
      'rect': [origin.dx.round(), origin.dy.round(), w, h],
    });
  }
}
