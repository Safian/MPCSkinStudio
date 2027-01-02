// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';
import 'dart:convert';

import '../core/studio_log.dart';
import 'lan_device.dart';
import 'lan_sessions.dart';

const _savedMpcsKey = 'studio.mpc-saved-devices.v1';
const _legacyLastKey = 'studio.mpc-last-connection';

class SavedMpcDevice {
  const SavedMpcDevice({
    required this.host,
    required this.port,
    required this.user,
    this.name,
    this.model,
    this.lastConnectedIso,
  });

  final String host;
  final int port;
  final String user;
  final String? name;
  final String? model;
  final String? lastConnectedIso;

  String get endpoint => '${host.toLowerCase()}:$port';
  MpcAddress get address => MpcAddress(host, port, user);
  String get displayTitle {
    if (name != null && name!.trim().isNotEmpty) return name!.trim();
    if (model != null && model!.trim().isNotEmpty) return model!.trim();
    return endpoint;
  }

  SavedMpcDevice copyWith({
    String? host,
    int? port,
    String? user,
    String? name,
    String? model,
    String? lastConnectedIso,
  }) => SavedMpcDevice(
    host: host ?? this.host,
    port: port ?? this.port,
    user: user ?? this.user,
    name: name ?? this.name,
    model: model ?? this.model,
    lastConnectedIso: lastConnectedIso ?? this.lastConnectedIso,
  );

  Map<String, dynamic> toJson() => {
    'host': host,
    'port': port,
    'user': user,
    if (name != null) 'name': name,
    if (model != null) 'model': model,
    if (lastConnectedIso != null) 'lastConnectedIso': lastConnectedIso,
  };

  factory SavedMpcDevice.fromJson(Map<String, dynamic> json) => SavedMpcDevice(
    host: json['host'] as String,
    port: (json['port'] as num).toInt(),
    user: json['user'] as String,
    name: json['name'] as String?,
    model: json['model'] as String?,
    lastConnectedIso: json['lastConnectedIso'] as String?,
  );
}

Future<void> _storageQueue = Future<void>.value();

Future<T> _synchronized<T>(Future<T> Function() action) {
  final next = _storageQueue.then((_) => action());
  _storageQueue = next.then<void>((_) {}, onError: (Object _, StackTrace _) {});
  return next;
}

List<SavedMpcDevice> _decodeSavedList(String raw) {
  try {
    final decoded = jsonDecode(raw);
    if (decoded is! List) return [];
    final devices = <SavedMpcDevice>[];
    for (final entry in decoded) {
      if (entry is Map<String, dynamic>) {
        final host = entry['host'];
        final port = entry['port'];
        final user = entry['user'];
        if (host is String && host.isNotEmpty && port is num && user is String && user.isNotEmpty) {
          devices.add(SavedMpcDevice.fromJson(entry));
        }
      } else if (entry is Map) {
        final map = Map<String, dynamic>.from(entry);
        final host = map['host'];
        final port = map['port'];
        final user = map['user'];
        if (host is String && host.isNotEmpty && port is num && user is String && user.isNotEmpty) {
          devices.add(SavedMpcDevice.fromJson(map));
        }
      }
    }
    return devices;
  } catch (_) {
    return [];
  }
}

Future<SavedMpcDevice?> _readLegacyDevice() async {
  try {
    final raw = await mpcSecureStorage.read(key: _legacyLastKey);
    if (raw == null || raw.isEmpty) return null;
    final decoded = jsonDecode(raw);
    if (decoded is! Map) return null;
    final host = decoded['host'];
    final port = decoded['port'];
    final user = decoded['user'];
    if (host is! String || host.isEmpty || port is! num || user is! String || user.isEmpty) {
      return null;
    }
    return SavedMpcDevice(host: host, port: port.toInt(), user: user);
  } catch (_) {
    return null;
  }
}

Future<void> _writeSavedList(List<SavedMpcDevice> devices) => mpcSecureStorage.write(
  key: _savedMpcsKey,
  value: jsonEncode([for (final device in devices) device.toJson()]),
);

Future<List<SavedMpcDevice>> _loadOrMigrate() async {
  final raw = await mpcSecureStorage.read(key: _savedMpcsKey);
  final existing = raw == null ? <SavedMpcDevice>[] : _decodeSavedList(raw);
  if (existing.isNotEmpty) return existing;

  final legacy = await _readLegacyDevice();
  if (legacy == null) return [];
  final migrated = [legacy];
  await _writeSavedList(migrated);
  return migrated;
}

Future<List<SavedMpcDevice>> listSavedMpcs() => _synchronized(_loadOrMigrate);

Future<void> saveMpcDevice(SavedMpcDevice device) => _synchronized(() async {
  final current = await _loadOrMigrate();
  final existing = current.where((d) => d.endpoint == device.endpoint).firstOrNull;
  final trimmedNewName = device.name?.trim();
  final resolvedName = (trimmedNewName != null && trimmedNewName.isNotEmpty)
      ? trimmedNewName
      : existing?.name;
  final updated = SavedMpcDevice(
    host: device.host,
    port: device.port,
    user: device.user,
    name: resolvedName,
    model: device.model ?? existing?.model,
    lastConnectedIso: device.lastConnectedIso ?? existing?.lastConnectedIso,
  );
  final reordered = [
    updated,
    for (final entry in current)
      if (entry.endpoint != device.endpoint) entry,
  ];
  await _writeSavedList(reordered);
});

Future<void> updateSavedMpcModel(String endpoint, String modelName) => _synchronized(() async {
  final trimmed = modelName.trim();
  if (trimmed.isEmpty) return;
  final target = endpoint.trim().toLowerCase();
  final current = await _loadOrMigrate();
  final index = current.indexWhere((d) => d.endpoint == target);
  if (index == -1 || current[index].model == trimmed) return;
  final updated = List<SavedMpcDevice>.of(current);
  updated[index] = updated[index].copyWith(model: trimmed);
  await _writeSavedList(updated);
});

Future<void> removeSavedMpc(String endpoint) => _synchronized(() async {
  final target = endpoint.trim().toLowerCase();
  final current = await _loadOrMigrate();
  final remaining = [
    for (final entry in current)
      if (entry.endpoint != target) entry,
  ];
  await _writeSavedList(remaining);
  // Forgetting an MPC also forgets its password, key and host fingerprint.
  for (final entry in current) {
    if (entry.endpoint != target) continue;
    await mpcSecureStorage.delete(key: entry.address.credentialKey);
    await mpcSecureStorage.delete(key: entry.address.pinKey);
  }
  final legacy = await _readLegacyDevice();
  if (legacy != null && legacy.endpoint == target) {
    await mpcSecureStorage.delete(key: _legacyLastKey);
  }
});

Future<void> replaceSavedMpc(String oldEndpoint, SavedMpcDevice updated) => _synchronized(() async {
  final target = oldEndpoint.trim().toLowerCase();
  final current = await _loadOrMigrate();
  final existing = current.where((d) => d.endpoint == target).firstOrNull;
  final trimmedName = updated.name?.trim();
  final next = SavedMpcDevice(
    host: updated.host.trim(),
    port: updated.port,
    user: updated.user.trim(),
    name: trimmedName == null || trimmedName.isEmpty ? null : trimmedName,
    lastConnectedIso: updated.lastConnectedIso ?? existing?.lastConnectedIso,
  );
  final nextList = [
    next,
    for (final entry in current)
      if (entry.endpoint != target && entry.endpoint != next.endpoint) entry,
  ];
  await _writeSavedList(nextList);
  final legacy = await _readLegacyDevice();
  if (legacy != null && legacy.endpoint == target && next.endpoint != target) {
    await mpcSecureStorage.delete(key: _legacyLastKey);
  }
});

/// Whether [quickConnectSavedMpc] has a key and a login to try.
Future<bool> hasSavedMpcLogin(SavedMpcDevice device) async {
  final pin = await mpcSecureStorage.read(key: device.address.pinKey);
  final credentials = await mpcSecureStorage.read(key: device.address.credentialKey);
  return (pin?.isNotEmpty ?? false) && (credentials?.isNotEmpty ?? false);
}

Future<LanSession?> quickConnectSavedMpc(SavedMpcDevice device) async {
  for (final existing in sessions) {
    if (existing.address.endpoint == device.endpoint && !existing.device.isClosed) {
      selectMpc(existing);
      await rememberMpc(existing.address);
      return existing;
    }
  }

  final address = device.address;
  final pin = await mpcSecureStorage.read(key: address.pinKey);
  if (pin == null || pin.isEmpty) return null;
  final savedCredentials = await mpcSecureStorage.read(key: address.credentialKey);
  if (savedCredentials == null || savedCredentials.isEmpty) return null;

  String password;
  String? privateKey;
  try {
    final credentials = jsonDecode(savedCredentials);
    if (credentials is! Map) return null;
    password = credentials['password'] as String? ?? '';
    privateKey = credentials['key'] as String?;
  } catch (_) {
    return null;
  }
  if (password.isEmpty && privateKey == null) return null;

  MpcLanDevice? pending;
  try {
    pending = await MpcLanDevice.connect(
      host: address.host,
      port: address.port,
      user: address.user,
      password: password,
      privateKey: privateKey,
      trust: (key) => key == pin,
    );
    for (final existing in sessions) {
      if (existing.address.endpoint == device.endpoint && !existing.device.isClosed) {
        selectMpc(existing);
        await rememberMpc(existing.address);
        return existing;
      }
    }
    final session = LanSession(pending, pin, address);
    await rememberMpc(address);
    registerMpc(session, activate: true);
    pending = null;
    return session;
  } catch (error) {
    StudioLog.warn('ssh', 'Quick connect failed for ${address.endpoint} (${error.runtimeType})');
    return null;
  } finally {
    pending?.close();
  }
}
