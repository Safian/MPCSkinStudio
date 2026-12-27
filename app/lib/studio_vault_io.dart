// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:convert';
import 'dart:io';
import 'dart:math' show Random;

import 'package:path/path.dart' as p;

import 'core/skin_store_io.dart' show desktopRoot;

bool get _isDesktopOs => Platform.isMacOS || Platform.isLinux || Platform.isWindows;
bool get _inFlutterTest => Platform.environment.containsKey('FLUTTER_TEST');
bool get inFlutterTest => _inFlutterTest;

bool desktopFileVaultEnabled({String? pathOverride}) =>
    (pathOverride != null && pathOverride.trim().isNotEmpty) || (_isDesktopOs && !_inFlutterTest);

String? desktopVaultPath({String? pathOverride}) {
  final override = pathOverride?.trim();
  if (override != null && override.isNotEmpty) return override;
  if (!_isDesktopOs || _inFlutterTest) return null;
  return p.join(desktopRoot(), 'credentials.v1.json');
}

Future<Map<String, String>?> readVaultFile({String? pathOverride}) async {
  final path = desktopVaultPath(pathOverride: pathOverride);
  if (path == null) return null;
  final file = File(path);
  if (!await file.exists()) return <String, String>{};
  try {
    final decoded = jsonDecode(await file.readAsString());
    if (decoded is! Map) return <String, String>{};
    final rawEntries = decoded['entries'] is Map ? decoded['entries'] as Map : decoded;
    final out = <String, String>{};
    for (final entry in rawEntries.entries) {
      if (entry.key is String && entry.value is String) {
        out[entry.key as String] = entry.value as String;
      }
    }
    return out;
  } catch (_) {
    return <String, String>{};
  }
}

Future<bool> writeVaultFile(Map<String, String> data, {String? pathOverride}) async {
  final path = desktopVaultPath(pathOverride: pathOverride);
  if (path == null) return false;
  final file = File(path);
  await file.parent.create(recursive: true);
  if (!Platform.isWindows) {
    try {
      await Process.run('chmod', ['700', file.parent.path]);
    } catch (_) {}
  }
  final sorted = <String, String>{
    for (final k in data.keys.toList()..sort()) k: data[k]!,
  };
  final payload = const JsonEncoder.withIndent('  ').convert({
    'version': 1,
    'entries': sorted,
  });
  final tmp = File('${file.path}.tmp.${Random.secure().nextInt(1 << 30)}');
  await tmp.writeAsString(payload, flush: true);
  if (!Platform.isWindows) {
    try {
      await Process.run('chmod', ['600', tmp.path]);
    } catch (_) {}
  }
  await tmp.rename(file.path);
  return true;
}
