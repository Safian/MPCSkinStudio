// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:convert';
import 'dart:typed_data';

import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/github_device_auth.dart';
import 'package:synthyboy_skin_studio/core/github_exchange.dart';
import 'package:synthyboy_skin_studio/github_accounts.dart';

void main() {
  test('SavedGitHubRepo stores repos separately from tokens with MRU order', () async {
    FlutterSecureStorage.setMockInitialValues({});
    const storage = FlutterSecureStorage(
      mOptions: MacOsOptions(useDataProtectionKeyChain: false),
    );

    const first = SavedGitHubRepo(
      owner: 'open-mpc',
      name: 'skin-a',
      branch: 'main',
      authMode: 'pat',
      lastUsedIso: '2026-12-20T10:00:00Z',
    );
    const second = SavedGitHubRepo(
      owner: 'open-mpc',
      name: 'skin-b',
      authMode: 'public',
      lastUsedIso: '2026-12-21T10:00:00Z',
    );

    await saveGitHubRepo(first, token: 'ghp_secret_123');
    await saveGitHubRepo(second);

    final listed = await listSavedGitHubRepos();
    expect(listed.map((r) => r.fullName), ['open-mpc/skin-b', 'open-mpc/skin-a']);
    expect(await savedGitHubRepoCount(), 2);

    final rawList = await storage.read(key: 'studio.github-repos.v1');
    expect(rawList, isNot(contains('ghp_secret_123')));
    expect(await readGitHubToken(repoId: first.id), 'ghp_secret_123');

    await saveDefaultGitHubToken('ghp_default_456');
    expect(await readGitHubToken(repoId: 'other/repo@'), 'ghp_default_456');

    await removeSavedGitHubRepo(first.id);
    expect(await savedGitHubRepoCount(), 1);
    expect(await readGitHubToken(repoId: first.id), 'ghp_default_456');
  });

  test('GitHub Device Flow start and poll handle authorized, pending, slow_down, and error', () async {
    GitHubRequest mockRequest(int status, Map<String, Object?> payload) =>
        (method, uri, headers, body, limit) async => (
          status: status,
          headers: const <String, String>{},
          body: Uint8List.fromList(utf8.encode(jsonEncode(payload))),
        );

    final code = await startGitHubDeviceFlow(
      'client-123',
      request: mockRequest(200, {
        'device_code': 'dev-abc',
        'user_code': 'ABCD-1234',
        'verification_uri': 'https://github.com/login/device',
        'expires_in': 900,
        'interval': 5,
      }),
    );
    expect(code.userCode, 'ABCD-1234');
    expect(code.deviceCode, 'dev-abc');

    final pending = await pollGitHubDeviceToken(
      'client-123',
      code.deviceCode,
      request: mockRequest(200, {'error': 'authorization_pending'}),
    );
    expect(pending, isA<GitHubDevicePending>());

    final slow = await pollGitHubDeviceToken(
      'client-123',
      code.deviceCode,
      request: mockRequest(200, {'error': 'slow_down', 'interval': 12}),
    );
    expect(slow, isA<GitHubDevicePending>());
    expect((slow as GitHubDevicePending).slowDownSeconds, 12);

    final ok = await pollGitHubDeviceToken(
      'client-123',
      code.deviceCode,
      request: mockRequest(200, {'access_token': 'gho_token_xyz'}),
    );
    expect(ok, isA<GitHubDeviceAuthorized>());
    expect((ok as GitHubDeviceAuthorized).accessToken, 'gho_token_xyz');

    final expired = await pollGitHubDeviceToken(
      'client-123',
      code.deviceCode,
      request: mockRequest(200, {'error': 'expired_token'}),
    );
    expect(expired, isA<GitHubDeviceFailed>());
  });
}
