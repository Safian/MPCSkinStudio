// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:io';

import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:path/path.dart' as p;
import 'package:tuiskindeck/studio_vault.dart';

void main() {
  late Directory tempDir;
  late String vaultPath;

  setUp(() {
    FlutterSecureStorage.setMockInitialValues({});
    tempDir = Directory.systemTemp.createTempSync('studio_vault_test_');
    vaultPath = p.join(tempDir.path, 'credentials.v1.json');
    StudioVault.vaultFileOverride = vaultPath;
  });

  tearDown(() {
    StudioVault.vaultFileOverride = null;
    StudioVault.secureStoreOverride = null;
    if (tempDir.existsSync()) tempDir.deleteSync(recursive: true);
  });

  test('desktop vault persists across simulated app reinstall (Keychain wipe)', () async {
    await StudioVault.write('synthyboy.skinstudio.provider-profile.v2', '{"cloudKeys":{"openai":"sk-test"}}');
    await StudioVault.write('studio.github-token.default', 'ghp_testtoken');
    await StudioVault.write('studio.mpc-saved-devices.v1', '[{"host":"10.0.0.2","port":22,"user":"root"}]');

    expect(File(vaultPath).existsSync(), isTrue);

    // Simulate app reinstall / re-signing where Keychain ACLs are invalidated.
    FlutterSecureStorage.setMockInitialValues({});

    expect(
      await StudioVault.read('synthyboy.skinstudio.provider-profile.v2'),
      '{"cloudKeys":{"openai":"sk-test"}}',
    );
    expect(await StudioVault.read('studio.github-token.default'), 'ghp_testtoken');
    expect(
      await StudioVault.read('studio.mpc-saved-devices.v1'),
      '[{"host":"10.0.0.2","port":22,"user":"root"}]',
    );
  });

  test('desktop vault does not touch legacy Keychain entries', () async {
    FlutterSecureStorage.setMockInitialValues({
      'studio.onboarding.v1': 'true',
    });

    expect(await StudioVault.read('studio.onboarding.v1'), isNull);
    await StudioVault.write('studio.onboarding.v1', 'true');
    FlutterSecureStorage.setMockInitialValues({});
    expect(await StudioVault.read('studio.onboarding.v1'), 'true');
  });

  test('delete removes entry from both vault file and secure storage', () async {
    await StudioVault.write('studio.github-token.default', 'ghp_delete_me');
    expect(await StudioVault.read('studio.github-token.default'), 'ghp_delete_me');

    await StudioVault.delete('studio.github-token.default');
    expect(await StudioVault.read('studio.github-token.default'), isNull);
  });

  test('exportBackupJson and importBackupJson round-trip Studio keys only', () async {
    await StudioVault.write('studio.appearance.v1', 'dark');
    await StudioVault.write('synthyboy.skinstudio.provider-profile.v2', '{"cloudKeys":{"gemini":"AIza"}}');
    final backup = await StudioVault.exportBackupJson();

    // Switch to a fresh vault file & clean Keychain.
    final freshPath = p.join(tempDir.path, 'fresh_vault.json');
    StudioVault.vaultFileOverride = freshPath;
    FlutterSecureStorage.setMockInitialValues({});

    final restoredCount = await StudioVault.importBackupJson(backup);
    expect(restoredCount, 2);
    expect(await StudioVault.read('studio.appearance.v1'), 'dark');
    expect(
      await StudioVault.read('synthyboy.skinstudio.provider-profile.v2'),
      '{"cloudKeys":{"gemini":"AIza"}}',
    );

    expect(
      () => StudioVault.importBackupJson('{"format":"wrong","entries":{}}'),
      throwsFormatException,
    );
  });

  test('secrets move from the file to the secure store and settings stay', () async {
    const password = 'studio.mpc-credentials.10.0.0.2:22.root';
    await StudioVault.write(password, 'secret');
    await StudioVault.write('studio.onboarding.v1', 'true');
    expect(File(vaultPath).readAsStringSync(), contains('secret'));

    StudioVault.secureStoreOverride = true;
    expect(await StudioVault.read(password), 'secret');
    expect(File(vaultPath).readAsStringSync(), isNot(contains('secret')));
    expect(File(vaultPath).readAsStringSync(), contains('studio.onboarding.v1'));
    expect(await const FlutterSecureStorage().read(key: password), 'secret');
    expect(await StudioVault.readAll(), containsPair(password, 'secret'));

    await StudioVault.delete(password);
    expect(await StudioVault.read(password), isNull);
  });
}
