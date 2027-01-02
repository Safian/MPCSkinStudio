// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:convert';
import 'dart:io';
import 'dart:math' show Random;

import 'package:path/path.dart' as p;

import 'core/skin_store_io.dart' show desktopRoot;
import 'core/studio_log.dart';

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

Future<Map<String, String>> _parseVaultFileStrict(File file) async {
  final decoded = jsonDecode(await file.readAsString());
  if (decoded is! Map) {
    throw const FormatException('Vault file root is not a JSON object.');
  }
  final rawEntries = decoded['entries'] is Map ? decoded['entries'] as Map : decoded;
  final out = <String, String>{};
  for (final entry in rawEntries.entries) {
    if (entry.key is String && entry.value is String) {
      out[entry.key as String] = entry.value as String;
    }
  }
  return out;
}

/// Whether secrets can go to the system credential store without asking the user anything.
///
/// macOS ties a Keychain item to the signature of the app that made it. An ad hoc signature is
/// different in every build, so each update would ask for the login password: such a build keeps
/// the file. Windows (DPAPI) does not ask; a Linux system without a secret service fails the
/// first write, and the file is used.
Future<bool> secureStoreUsable() async {
  if (!Platform.isMacOS) return true;
  try {
    // <name>.app/Contents/MacOS/<executable>
    final bundle = p.dirname(p.dirname(p.dirname(Platform.resolvedExecutable)));
    final result = await Process.run('/usr/bin/codesign', ['-dv', bundle]);
    return RegExp(r'^TeamIdentifier=(?!not set)', multiLine: true).hasMatch('${result.stderr}');
  } catch (_) {
    return false;
  }
}

/// A parse error quotes the text around the problem, and here that text is keys and passwords.
String _safeError(Object error) => error is FormatException
    ? 'FormatException: ${error.message} at offset ${error.offset}'
    : '${error.runtimeType}';

Future<void> _chmod600(String path) async {
  if (Platform.isWindows) return;
  try {
    await Process.run('chmod', ['600', path]);
  } catch (_) {}
}

Future<String> _backupCorruptVault(File file) async {
  final backupPath = '${file.path}.corrupt.${DateTime.now().millisecondsSinceEpoch}';
  final backup = File(backupPath);
  final rawBytes = await file.readAsBytes();
  await backup.create();
  await _chmod600(backup.path);
  await backup.writeAsBytes(rawBytes, flush: true);
  return backupPath;
}

Future<Map<String, String>?> readVaultFile({String? pathOverride}) async {
  final path = desktopVaultPath(pathOverride: pathOverride);
  if (path == null) return null;
  final file = File(path);
  if (!await file.exists()) return <String, String>{};
  try {
    return await _parseVaultFileStrict(file);
  } catch (error) {
    StudioLog.warn('vault', 'Could not read or parse vault file ($path): ${_safeError(error)}');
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
  if (await file.exists()) {
    try {
      await _parseVaultFileStrict(file);
    } catch (error) {
      try {
        final backupPath = await _backupCorruptVault(file);
        StudioLog.warn(
          'vault',
          'Existing vault file was unreadable (${_safeError(error)}); '
          'backed up to $backupPath before rewriting.',
        );
      } catch (backupError) {
        StudioLog.error(
          'vault',
          'Refusing to overwrite corrupt vault file ($path): '
          'backup failed (${_safeError(backupError)}).',
        );
        throw FormatException(
          'Vault file at $path is corrupt (${_safeError(error)}) and could not be backed up '
          '(${_safeError(backupError)}).',
        );
      }
    }
  }
  final sorted = <String, String>{
    for (final k in data.keys.toList()..sort()) k: data[k]!,
  };
  final payload = const JsonEncoder.withIndent('  ').convert({
    'version': 1,
    'entries': sorted,
  });
  final tmp = File('${file.path}.tmp.${Random.secure().nextInt(1 << 30)}');
  await tmp.create();
  await _chmod600(tmp.path);
  await tmp.writeAsString(payload, flush: true);
  await tmp.rename(file.path);
  return true;
}
