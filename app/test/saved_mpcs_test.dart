// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';

import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:tuiskindeck/mpc/lan_sessions.dart';
import 'package:tuiskindeck/mpc/saved_mpcs.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  setUp(() {
    FlutterSecureStorage.setMockInitialValues({});
  });

  test('SavedMpcDevice getters and JSON serialization', () {
    const device = SavedMpcDevice(
      host: 'MPC-XL.local',
      port: 22,
      user: 'root',
      name: '  MPC XL  ',
      lastConnectedIso: '2026-12-26T22:00:00.000Z',
    );
    expect(device.endpoint, 'mpc-xl.local:22');
    expect(device.displayTitle, 'MPC XL');
    expect(device.address.host, 'MPC-XL.local');
    expect(device.address.port, 22);
    expect(device.address.user, 'root');

    const unnamed = SavedMpcDevice(host: '192.168.1.50', port: 2222, user: 'akai', name: '   ');
    expect(unnamed.displayTitle, '192.168.1.50:2222');

    final roundTrip = SavedMpcDevice.fromJson(device.toJson());
    expect(roundTrip.host, device.host);
    expect(roundTrip.port, device.port);
    expect(roundTrip.user, device.user);
    expect(roundTrip.name, device.name);
    expect(roundTrip.lastConnectedIso, device.lastConnectedIso);
  });

  test('saveMpcDevice upserts by endpoint and preserves existing name when omitted', () async {
    await saveMpcDevice(
      const SavedMpcDevice(
        host: '192.168.1.10',
        port: 22,
        user: 'root',
        name: 'MPC Live II',
        lastConnectedIso: '2026-12-26T10:00:00Z',
      ),
    );
    await saveMpcDevice(
      const SavedMpcDevice(
        host: '192.168.1.10',
        port: 22,
        user: 'akai',
        name: '',
        lastConnectedIso: '2026-12-26T11:00:00Z',
      ),
    );

    final list = await listSavedMpcs();
    expect(list, hasLength(1));
    expect(list.single.user, 'akai');
    expect(list.single.name, 'MPC Live II');
    expect(list.single.lastConnectedIso, '2026-12-26T11:00:00Z');

    // The detected model is stored beside the user's name and never replaces it.
    await updateSavedMpcModel('192.168.1.10:22', 'MPC X Special Edition');
    final detected = await listSavedMpcs();
    expect(detected.single.model, 'MPC X Special Edition');
    expect(detected.single.name, 'MPC Live II');
    expect(detected.single.displayTitle, 'MPC Live II');
  });

  test('maintains MRU order when saving and re-connecting devices', () async {
    await saveMpcDevice(const SavedMpcDevice(host: '10.0.0.1', port: 22, user: 'root', name: 'A'));
    await saveMpcDevice(const SavedMpcDevice(host: '10.0.0.2', port: 22, user: 'root', name: 'B'));
    await saveMpcDevice(const SavedMpcDevice(host: '10.0.0.3', port: 22, user: 'root', name: 'C'));

    var list = await listSavedMpcs();
    expect(list.map((d) => d.endpoint).toList(), ['10.0.0.3:22', '10.0.0.2:22', '10.0.0.1:22']);

    await saveMpcDevice(const SavedMpcDevice(host: '10.0.0.1', port: 22, user: 'root'));
    list = await listSavedMpcs();
    expect(list.map((d) => d.endpoint).toList(), ['10.0.0.1:22', '10.0.0.3:22', '10.0.0.2:22']);
    expect(list.first.name, 'A');
  });

  test('migrates legacy last-connection key when saved list is empty', () async {
    FlutterSecureStorage.setMockInitialValues({
      'studio.mpc-last-connection': jsonEncode({
        'host': 'MPC-One.local',
        'port': 22,
        'user': 'root',
      }),
    });

    final migrated = await listSavedMpcs();
    expect(migrated, hasLength(1));
    expect(migrated.single.host, 'MPC-One.local');
    expect(migrated.single.port, 22);
    expect(migrated.single.user, 'root');
    expect(migrated.single.endpoint, 'mpc-one.local:22');

    final storedRaw = await mpcSecureStorage.read(key: 'studio.mpc-saved-devices.v1');
    expect(storedRaw, isNotNull);
  });

  test('removeSavedMpc deletes device and does not re-migrate deleted legacy entry', () async {
    FlutterSecureStorage.setMockInitialValues({
      'studio.mpc-last-connection': jsonEncode({
        'host': '192.168.1.44',
        'port': 22,
        'user': 'root',
      }),
    });

    final initial = await listSavedMpcs();
    expect(initial, hasLength(1));

    await removeSavedMpc('192.168.1.44:22');
    final afterDelete = await listSavedMpcs();
    expect(afterDelete, isEmpty);
  });

  test('quickConnectSavedMpc returns null when pin or credentials are missing', () async {
    const device = SavedMpcDevice(host: '192.168.1.99', port: 22, user: 'root');
    expect(await quickConnectSavedMpc(device), isNull);

    await mpcSecureStorage.write(key: device.address.pinKey, value: 'ssh-ed25519 SHA256:test');
    expect(await quickConnectSavedMpc(device), isNull);
  });
}
