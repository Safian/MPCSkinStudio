// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:convert';

import 'package:flutter/foundation.dart' show visibleForTesting;
import 'package:flutter_secure_storage/flutter_secure_storage.dart';

import 'core/studio_log.dart';
import 'studio_vault_stub.dart' if (dart.library.io) 'studio_vault_io.dart' as impl;

const _secureStorage = FlutterSecureStorage(
  iOptions: IOSOptions(accessibility: KeychainAccessibility.first_unlock),
  mOptions: MacOsOptions(useDataProtectionKeyChain: false),
  aOptions: AndroidOptions(encryptedSharedPreferences: true),
);

/// Reinstall-proof persistent vault for API keys, GitHub tokens, saved MPCs,
/// onboarding status, Live Play / MIDI CC config, and appearance.
///
/// - Desktop: settings live in `~/.synthyboy-skin-studio/credentials.v1.json` (`0600`). Secrets
///   (MPC passwords and keys, API keys, GitHub tokens) live in the system credential store where
///   this build can use it without prompting, and move there from the file on first access.
///   Without such a store they stay in the file.
/// - iOS: stores in iOS Keychain with `first_unlock` accessibility (survives uninstall).
/// - Android / Web: uses platform secure storage + backup/restore export/import.
class StudioVault {
  @visibleForTesting
  static String? vaultFileOverride;

  /// Also forgets what an earlier check or failure found out about the secure store.
  @visibleForTesting
  static set secureStoreOverride(bool? value) {
    _secureStoreOverride = value;
    _secureStore = null;
    _storingFailed = false;
  }

  static bool? _secureStoreOverride;
  static bool? _secureStore;
  static bool _storingFailed = false;

  static Future<void> _queue = Future<void>.value();

  static Future<T> _synchronized<T>(Future<T> Function() action) {
    if (impl.inFlutterTest) return action();
    final next = _queue.then((_) => action());
    _queue = next.then<void>((_) {}, onError: (Object _, StackTrace _) {});
    return next;
  }

  static bool get usesDesktopFileVault =>
      impl.desktopFileVaultEnabled(pathOverride: vaultFileOverride);

  static String? get desktopFilePath => impl.desktopVaultPath(pathOverride: vaultFileOverride);

  static bool _isStudioKey(String key) =>
      key.startsWith('studio.') || key.startsWith('synthyboy.skinstudio.');

  static bool _isSecret(String key) =>
      key.startsWith('studio.mpc-credentials.') ||
      key.startsWith('studio.github-token.') ||
      key == 'synthyboy.skinstudio.provider-profile.v2';

  static Future<bool> _useSecureStore() async => _secureStore ??=
      _secureStoreOverride ??
      (vaultFileOverride == null && await impl.secureStoreUsable());

  /// True only when [value] can be read back, so that the file copy may be dropped.
  static Future<bool> _storeSecurely(String key, String value) async {
    if (_storingFailed) return false;
    try {
      await _secureStorage.write(key: key, value: value);
      if (await _secureStorage.read(key: key) == value) return true;
    } catch (error) {
      StudioLog.warn('vault', 'The system credential store is not available: ${error.runtimeType}');
    }
    // No further attempts to store until the next start. Reading stays on: a passing failure
    // must not hide the secrets that were moved earlier.
    _storingFailed = true;
    return false;
  }

  /// The vault file, after moving any secret it still holds to the secure store.
  static Future<Map<String, String>> _loadFile() async {
    final map = await impl.readVaultFile(pathOverride: vaultFileOverride) ?? <String, String>{};
    var moved = false;
    for (final key in map.keys.where(_isSecret).toList()) {
      if (!await _useSecureStore() || !await _storeSecurely(key, map[key]!)) break;
      map.remove(key);
      moved = true;
    }
    if (moved) await impl.writeVaultFile(map, pathOverride: vaultFileOverride);
    return map;
  }

  static Future<String?> read(String key) => _synchronized(() async {
    if (!usesDesktopFileVault) return _secureStorage.read(key: key);
    final map = await _loadFile();
    // A value in the file is the newest one: it is only there when it could not be moved.
    if (map[key] != null || !_isSecret(key) || !await _useSecureStore()) return map[key];
    try {
      return await _secureStorage.read(key: key);
    } catch (error) {
      StudioLog.warn('vault', 'Could not read the system credential store: ${error.runtimeType}');
      return null;
    }
  });

  static Future<void> write(String key, String value) =>
      _synchronized(() => _writeUnlocked(key, value));

  static Future<void> _writeUnlocked(String key, String value) async {
    if (!usesDesktopFileVault) {
      await _secureStorage.write(key: key, value: value);
      return;
    }
    final map = await _loadFile();
    if (_isSecret(key) && await _useSecureStore() && await _storeSecurely(key, value)) {
      if (map.remove(key) == null) return;
    } else {
      map[key] = value;
    }
    await impl.writeVaultFile(map, pathOverride: vaultFileOverride);
  }

  static Future<void> delete(String key) => _synchronized(() async {
    if (!usesDesktopFileVault) {
      await _secureStorage.delete(key: key);
      return;
    }
    final map = await _loadFile();
    if (map.remove(key) != null) {
      await impl.writeVaultFile(map, pathOverride: vaultFileOverride);
    }
    if (_isSecret(key) && await _useSecureStore()) {
      try {
        await _secureStorage.delete(key: key);
      } catch (error) {
        StudioLog.warn('vault', 'Could not delete from the system credential store: ${error.runtimeType}');
      }
    }
  });

  static Future<Map<String, String>> readAll() => _synchronized(() async {
    final merged = <String, String>{};
    if (!usesDesktopFileVault) {
      try {
        merged.addAll(await _secureStorage.readAll());
      } catch (_) {}
      return merged;
    }
    final file = await _loadFile();
    if (await _useSecureStore()) {
      try {
        for (final entry in (await _secureStorage.readAll()).entries) {
          if (_isSecret(entry.key)) merged[entry.key] = entry.value;
        }
      } catch (error) {
        StudioLog.warn('vault', 'Could not read the system credential store: ${error.runtimeType}');
      }
    }
    return merged..addAll(file);
  });

  static Future<String> exportBackupJson() async {
    final all = await readAll();
    final entries = <String, String>{
      for (final entry in all.entries)
        if (_isStudioKey(entry.key)) entry.key: entry.value,
    };
    return const JsonEncoder.withIndent('  ').convert({
      'format': 'tuiskindeck-vault',
      'version': 1,
      'exportedAt': DateTime.now().toUtc().toIso8601String(),
      'entries': entries,
    });
  }

  static Future<int> importBackupJson(String raw) => _synchronized(() async {
    final decoded = jsonDecode(raw);
    if (decoded is! Map ||
        (decoded['format'] != 'tuiskindeck-vault' &&
            decoded['format'] != 'mpc-skin-studio-vault')) {
      throw const FormatException('Not a TUISkinDeck backup file.');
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
