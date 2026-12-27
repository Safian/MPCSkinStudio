// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:convert';

import 'package:flutter/foundation.dart' show visibleForTesting;
import 'package:flutter_secure_storage/flutter_secure_storage.dart';

import 'studio_vault_stub.dart' if (dart.library.io) 'studio_vault_io.dart' as impl;

const _secureStorage = FlutterSecureStorage(
  iOptions: IOSOptions(accessibility: KeychainAccessibility.first_unlock),
  mOptions: MacOsOptions(useDataProtectionKeyChain: false),
  aOptions: AndroidOptions(encryptedSharedPreferences: true),
);

/// Reinstall-proof persistent vault for API keys, GitHub tokens, saved MPCs,
/// onboarding status, Live Play / MIDI CC config, and appearance.
///
/// - Desktop (macOS/Linux/Windows): stores in `~/.synthyboy-skin-studio/credentials.v1.json`
///   (`0600`) so macOS app rebuilds / reinstalls / re-signing never lose Keychain ACLs,
///   auto-migrating any pre-existing Keychain entries on first read.
/// - iOS: stores in iOS Keychain with `first_unlock` accessibility (survives uninstall).
/// - Android / Web: uses platform secure storage + backup/restore export/import.
class StudioVault {
  @visibleForTesting
  static String? vaultFileOverride;

  static Future<void> _queue = Future<void>.value();

  static Future<T> _synchronized<T>(Future<T> Function() action) {
    final next = _queue.then((_) => action());
    _queue = next.then<void>((_) {}, onError: (Object _, StackTrace _) {});
    return next;
  }

  static bool get usesDesktopFileVault =>
      impl.desktopFileVaultEnabled(pathOverride: vaultFileOverride);

  static String? get desktopFilePath => impl.desktopVaultPath(pathOverride: vaultFileOverride);

  static bool _isStudioKey(String key) =>
      key.startsWith('studio.') || key.startsWith('synthyboy.skinstudio.');

  static Future<String?> read(String key) => _synchronized(() async {
    if (usesDesktopFileVault) {
      final map = await impl.readVaultFile(pathOverride: vaultFileOverride) ?? <String, String>{};
      final existing = map[key];
      if (existing != null) return existing;
      try {
        final legacy = await _secureStorage.read(key: key);
        if (legacy != null) {
          map[key] = legacy;
          await impl.writeVaultFile(map, pathOverride: vaultFileOverride);
          return legacy;
        }
      } catch (_) {}
      return null;
    }
    return _secureStorage.read(key: key);
  });

  static Future<void> write(String key, String value) =>
      _synchronized(() => _writeUnlocked(key, value));

  static Future<void> _writeUnlocked(String key, String value) async {
    if (usesDesktopFileVault) {
      final map = await impl.readVaultFile(pathOverride: vaultFileOverride) ?? <String, String>{};
      map[key] = value;
      await impl.writeVaultFile(map, pathOverride: vaultFileOverride);
      try {
        await _secureStorage.write(key: key, value: value);
      } catch (_) {}
      return;
    }
    await _secureStorage.write(key: key, value: value);
  }

  static Future<void> delete(String key) => _synchronized(() async {
    if (usesDesktopFileVault) {
      final map = await impl.readVaultFile(pathOverride: vaultFileOverride);
      if (map != null && map.remove(key) != null) {
        await impl.writeVaultFile(map, pathOverride: vaultFileOverride);
      }
      try {
        await _secureStorage.delete(key: key);
      } catch (_) {}
      return;
    }
    await _secureStorage.delete(key: key);
  });

  static Future<Map<String, String>> readAll() => _synchronized(() async {
    final merged = <String, String>{};
    try {
      merged.addAll(await _secureStorage.readAll());
    } catch (_) {}
    if (usesDesktopFileVault) {
      final fileMap = await impl.readVaultFile(pathOverride: vaultFileOverride);
      if (fileMap != null) merged.addAll(fileMap);
    }
    return merged;
  });

  static Future<String> exportBackupJson() async {
    final all = await readAll();
    final entries = <String, String>{
      for (final entry in all.entries)
        if (_isStudioKey(entry.key)) entry.key: entry.value,
    };
    return const JsonEncoder.withIndent('  ').convert({
      'format': 'mpc-skin-studio-vault',
      'version': 1,
      'exportedAt': DateTime.now().toUtc().toIso8601String(),
      'entries': entries,
    });
  }

  static Future<int> importBackupJson(String raw) => _synchronized(() async {
    final decoded = jsonDecode(raw);
    if (decoded is! Map || decoded['format'] != 'mpc-skin-studio-vault') {
      throw const FormatException('Not an MPC Skin Studio backup file.');
    }
    final rawEntries = decoded['entries'];
    if (rawEntries is! Map) {
      throw const FormatException('Backup file contains no entries.');
    }
    var count = 0;
    for (final entry in rawEntries.entries) {
      final k = entry.key;
      final v = entry.value;
      if (k is String && v is String && _isStudioKey(k)) {
        await _writeUnlocked(k, v);
        count++;
      }
    }
    return count;
  });
}

/// Drop-in adapter exposing `read`/`write`/`delete` backed by [StudioVault].
class StudioVaultStorage {
  const StudioVaultStorage();

  Future<String?> read({required String key}) => StudioVault.read(key);

  Future<void> write({required String key, required String? value}) async {
    if (value == null) {
      await StudioVault.delete(key);
    } else {
      await StudioVault.write(key, value);
    }
  }

  Future<void> delete({required String key}) => StudioVault.delete(key);
}
