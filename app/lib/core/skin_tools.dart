// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Layout review and document export: ports of tools/reference/skin_audit.py and `export_document`.
import 'dart:math' as math;

import 'bridge_types.dart';
import 'lossless_json.dart';
import 'skin_document.dart';
import 'skin_files.dart';
import 'skin_store.dart';

/// Advisory geometric review, never a device compatibility assertion.
Future<Json> auditLayout(
  SkinStore store,
  String source,
  String expected,
  int tab,
  int screen,
) async {
  final root = storePath(source);
  final view = await project(store, root, tab, screen);
  if (view['revision'] != expected) throw const CoreError('Stale audit source');
  final [x, y, w, h] = view['rect'] as List<double>;
  final findings = <Json>[];
  void warn(String code, Json node, String message) =>
      findings.add({'severity': 'warning', 'code': code, 'path': node['id'], 'message': message});
  bool overlaps(List<double> a, List<double> b) =>
      math.min(a[0] + a[2], b[0] + b[2]) > math.max(a[0], b[0]) &&
      math.min(a[1] + a[3], b[1] + b[3]) > math.max(a[1], b[1]);
  final editable = [
    for (final n in view['nodes'] as List<Json>)
      if (n['editable'] == true) n,
  ];
  for (final node in editable) {
    final [a, b, c, d] = node['rect'] as List<double>;
    if (a < x || b < y || a + c > x + w || b + d > y + h) {
      warn('bounds', node, '${node['name']} extends beyond the artboard');
    }
    if (const ['Knob', 'Slider', 'Button'].contains(node['type']) && math.min(c, d) < 24) {
      warn('touch', node, '${node['name']} has a small touch area; review on target hardware');
    }
  }
  // Compare only direct editable interactive primitives, not decorative layers or conditionally visible alternate controls.
  final controls = [
    for (final n in editable)
      if (const ['Knob', 'Slider', 'Button'].contains(n['type']) &&
          (n['previewGates'] as List).isEmpty)
        n,
  ];
  // Bound quadratic diagnostics for untrusted imported layouts.
  if (controls.length > 1024) {
    warn('audit-limit', controls.first, 'Overlap review limited to the first 1024 direct controls');
  }
  final limited = controls.take(1024).toList();
  for (var i = 0; i < limited.length; i++) {
    for (final other in limited.skip(i + 1)) {
      if (findings.length >= 512) break;
      if (overlaps(limited[i]['rect'] as List<double>, other['rect'] as List<double>)) {
        warn('overlap', limited[i], '${limited[i]['name']} overlaps ${other['name']}');
      }
    }
  }
  return {'revision': expected, 'diagnostics': findings, 'installable': false};
}

/// Export an exact source snapshot (the native layout is both the source and the compiled form) without overwrite.
Future<Json> exportDocument(
  SkinStore store,
  String source,
  String output,
  String expected,
  String mode,
) async {
  final root = storePath(source);
  if (mode != 'source' && mode != 'native') throw const CoreError('Unsupported export format');
  if (await revision(store, root) != expected) throw const CoreError('Stale document revision');
  final format = await layoutFormat(store, root);
  if (format != 'native') {
    throw const CoreError('Not available in the standalone app: the modular layout');
  }
  await publish(store, output, root, (stage) async {
    await copyResources(store, root, stage);
    if (await revision(store, stage) != expected) {
      throw const CoreError('Document changed during export');
    }
  });
  return {
    'output': storePath(output),
    'revision': await revision(store, output),
    'format': await layoutFormat(store, output),
  };
}
