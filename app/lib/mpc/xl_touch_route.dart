// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:ui';

import '../core/bridge_types.dart';
import '../document.dart';
import '../geometry.dart';

typedef XlControlDrag = Future<void> Function(int x, int y, int deltaY);

// A remote gesture is only available for a route declared by the plugin.
bool isXlFilterScreen(StudioDocument doc) {
  final controls = doc.projection?['touchControls'];
  return !doc.generic && controls is Json && controls['cutoff'] is List;
}

(int, int)? xlFilterCutoffAnchor(StudioDocument doc, Json node) {
  if (!isXlFilterScreen(doc) ||
      node['type'] != 'Knob' ||
      !(doc.projection!['touchControls']['cutoff'] as List).contains(node['previewParameter'])) {
    return null;
  }
  final page = nodeRect(doc.projection!);
  final control = nodeRect(node, local: false).shift(-page.topLeft);
  if (page.width != 1280 ||
      page.height > 628 ||
      control.isEmpty ||
      !control.overlaps(Offset.zero & page.size)) {
    return null;
  }
  final x = control.center.dx.round();
  final y = 110 + control.center.dy.round();
  return x >= 20 && x <= 1259 && y >= 155 && y <= 690 ? (x, y) : null;
}
