// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';
import 'dart:convert';

import 'package:flutter/foundation.dart';

import '../core/studio_log.dart';
import '../studio_vault.dart';
import 'lan_device.dart';
import 'remote_screen_client.dart';
import 'saved_mpcs.dart';
import 'shared_screen.dart';

const mpcSecureStorage = StudioVaultStorage();
const _lastKey = 'studio.mpc-last-connection';
const _lastTargetKey = 'studio.mpc-last-target';

class MpcAddress {
  const MpcAddress(this.host, this.port, this.user);
  final String host, user;
  final int port;
  String get endpoint => '${host.toLowerCase()}:$port';
  String get pinKey => 'studio.mpc-ssh.$endpoint';
  String get credentialKey => 'studio.mpc-credentials.$endpoint.$user';
}

class LanSession {
  LanSession(this.device, this.fingerprint, this.address);
  final MpcLanDevice device;
  final MpcAddress address;
  final String fingerprint;
  String? model;
  MpcLanTarget? target;
  String get displayName {
    final m = model?.trim();
    return (m != null && m.isNotEmpty) ? m : address.host;
  }

  String get label => [model, address.endpoint].nonNulls.join(' · ');
  // Some devices share their firmware's SSH host key. Keep project identity
  // separate per trusted endpoint even when the host keys are identical.
  String get projectIdentity => '${address.endpoint}|$fingerprint';

  SharedScreen? _screen;

  /// The live picture of this MPC, the same one for every view while the password holds.
  SharedScreen screenFor(String password) {
    final screen = _screen;
    if (screen != null && screen.client.password == password) return screen;
    screen?.close();
    return _screen = SharedScreen(RemoteScreenClient(host: address.host, password: password));
  }

  void closeScreen() => _screen?.close();
}

final lanStatus = ValueNotifier<({String? model, String endpoint})?>(null);
final lanConnections = ValueNotifier<int>(0);
final _sessions = <String, LanSession>{};
Iterable<LanSession> get sessions => _sessions.values;
LanSession? activeSession;
MpcAddress? lastMpcAddress;
String? lastMpcTargetPath;
Future<void>? _reconnect;
int _selection = 0;

void selectMpc(LanSession? session) {
  _selection++;
  activeSession = session;
  _announce();
}

void _announce() {
  final session = activeSession;
  lanStatus.value = session == null
      ? null
      : (model: session.model, endpoint: session.address.endpoint);
  lanConnections.value++;
}

void _remove(LanSession session) {
  final endpoint = session.address.endpoint;
  if (!identical(_sessions[endpoint], session)) return;
  _sessions.remove(endpoint);
  session.closeScreen();
  if (identical(activeSession, session)) {
    activeSession = _sessions.values.lastOrNull;
    _selection++;
  }
  _announce();
}

Future<void> disconnectMpc(LanSession session) async {
  StudioLog.info('ssh', 'Disconnecting ${session.address.endpoint}');
  _remove(session);
  session.device.close();
  if (lastMpcAddress?.endpoint == session.address.endpoint) {
    final fallback = activeSession?.address;
    if (fallback == null) {
      lastMpcAddress = null;
      await mpcSecureStorage.delete(key: _lastKey);
    } else {
      await rememberMpc(fallback);
    }
  }
}

Future<void> rememberMpc(MpcAddress address) async {
  lastMpcAddress = address;
  await mpcSecureStorage.write(
    key: _lastKey,
    value: jsonEncode({'host': address.host, 'port': address.port, 'user': address.user}),
  );
  unawaited(
    saveMpcDevice(
      SavedMpcDevice(
        host: address.host,
        port: address.port,
        user: address.user,
        lastConnectedIso: DateTime.now().toUtc().toIso8601String(),
      ),
    ),
  );
}

Future<String?> loadLastMpcTarget() async {
  if (lastMpcTargetPath != null) return lastMpcTargetPath;
  try {
    final saved = await mpcSecureStorage.read(key: _lastTargetKey);
    if (saved != null && saved.trim().isNotEmpty) {
      lastMpcTargetPath = saved.trim();
    }
  } catch (_) {}
  return lastMpcTargetPath;
}

Future<void> rememberMpcTarget(String path) async {
  lastMpcTargetPath = path;
  try {
    await mpcSecureStorage.write(key: _lastTargetKey, value: path);
  } catch (_) {}
}

void registerMpc(LanSession session, {required bool activate}) {
  StudioLog.info('ssh', 'Registered session ${session.address.endpoint} (activate=$activate)');
  final endpoint = session.address.endpoint;
  final previous = _sessions[endpoint];
  _sessions[endpoint] = session;
  if (activate || identical(activeSession, previous) && previous != null) {
    selectMpc(session);
  } else {
    _announce();
  }
  if (!identical(previous, session)) previous?.closeScreen();
  previous?.device.close();
  unawaited(
    session.device.done.then<void>(
      (_) => _remove(session),
      onError: (Object _, StackTrace _) => _remove(session),
    ),
  );
  unawaited(
    session.device.modelName().then((model) {
      if (!identical(_sessions[endpoint], session)) return;
      session.model = model;
      _announce();
      if (model != null && model.trim().isNotEmpty) {
        unawaited(updateSavedMpcModel(endpoint, model));
      }
    }),
  );
  unawaited(
    session.device.detectTouchBinary().then((bin) {
      if (!identical(_sessions[endpoint], session)) return;
      session.device.remoteTouchBinary = bin;
    }),
  );
  unawaited(session.device.detectMidiOutput());
}

Future<void> reconnectLastMpc() =>
    _reconnect ??= _connectLast().whenComplete(() => _reconnect = null);

Future<void> _connectLast() async {
  final selection = _selection;
  MpcLanDevice? pending;
  try {
    final saved = await mpcSecureStorage.read(key: _lastKey);
    if (saved == null) return;
    final row = jsonDecode(saved) as Map<String, dynamic>;
    final address = MpcAddress(row['host'] as String, row['port'] as int, row['user'] as String);
    lastMpcAddress = address;
    if (_sessions.containsKey(address.endpoint)) return;
    final pin = await mpcSecureStorage.read(key: address.pinKey);
    if (pin == null) return;
    final savedCredentials = await mpcSecureStorage.read(key: address.credentialKey);
    final credentials = savedCredentials == null
        ? const <String, dynamic>{}
        : jsonDecode(savedCredentials) as Map<String, dynamic>;
    pending = await MpcLanDevice.connect(
      host: address.host,
      port: address.port,
      user: address.user,
      password: credentials['password'] as String? ?? '',
      privateKey: credentials['key'] as String?,
      trust: (key) => key == pin,
    );
    if (_sessions.containsKey(address.endpoint) || lastMpcAddress?.endpoint != address.endpoint) {
      return;
    }
    registerMpc(
      LanSession(pending, pin, address),
      activate: selection == _selection && activeSession == null,
    );
    pending = null;
  } catch (error) {
    StudioLog.warn('ssh', 'Background reconnect failed (${error.runtimeType})');
  } finally {
    pending?.close();
  }
}
