// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:convert';

import 'github_exchange.dart' show GitHubRequest, GitHubResponse;
import 'github_transport_stub.dart' if (dart.library.io) 'github_transport_io.dart' as transport;

const githubOAuthClientId = String.fromEnvironment('GITHUB_OAUTH_CLIENT_ID');
const githubNewTokenUrl =
    'https://github.com/settings/tokens/new?description=MPC+Skin+Studio&scopes=repo';
const githubFineGrainedTokenUrl = 'https://github.com/settings/personal-access-tokens/new';

final class GitHubDeviceCode {
  const GitHubDeviceCode({
    required this.deviceCode,
    required this.userCode,
    required this.verificationUri,
    required this.expiresIn,
    required this.interval,
  });

  final String deviceCode;
  final String userCode;
  final String verificationUri;
  final int expiresIn;
  final int interval;
}

sealed class GitHubDevicePollResult {
  const GitHubDevicePollResult();
}

final class GitHubDeviceAuthorized extends GitHubDevicePollResult {
  const GitHubDeviceAuthorized(this.accessToken);
  final String accessToken;
}

final class GitHubDevicePending extends GitHubDevicePollResult {
  const GitHubDevicePending({this.slowDownSeconds});
  final int? slowDownSeconds;
}

final class GitHubDeviceFailed extends GitHubDevicePollResult {
  const GitHubDeviceFailed(this.message);
  final String message;
}

const _oauthJsonLimit = 1024 * 1024;
const _oauthHeaders = {
  'Accept': 'application/json',
  'Content-Type': 'application/x-www-form-urlencoded',
  'User-Agent': 'MPC-Skin-Studio',
};

Map<String, dynamic>? _decodeJsonObject(GitHubResponse response) {
  try {
    final decoded = jsonDecode(utf8.decode(response.body));
    return decoded is Map<String, dynamic> ? decoded : null;
  } catch (_) {
    return null;
  }
}

Future<GitHubDeviceCode> startGitHubDeviceFlow(
  String clientId, {
  String scope = 'repo',
  GitHubRequest? request,
}) async {
  final trimmedId = clientId.trim();
  if (trimmedId.isEmpty) {
    throw const FormatException('Enter a GitHub OAuth Client ID.');
  }
  final trimmedScope = scope.trim();
  final body = utf8.encode(
    Uri(
      queryParameters: {
        'client_id': trimmedId,
        if (trimmedScope.isNotEmpty) 'scope': trimmedScope,
      },
    ).query,
  );
  final send = request ?? transport.githubRequest;
  final response = await send(
    'POST',
    Uri.https('github.com', '/login/device/code'),
    _oauthHeaders,
    body,
    _oauthJsonLimit,
  );
  final json = _decodeJsonObject(response);
  if (response.status < 200 || response.status >= 300 || json == null) {
    final message =
        json?['error_description'] as String? ??
        json?['error'] as String? ??
        'Could not start GitHub sign-in (HTTP ${response.status}).';
    throw StateError(message);
  }
  final error = json['error'] as String?;
  if (error != null && error.isNotEmpty) {
    throw StateError(json['error_description'] as String? ?? 'GitHub sign-in failed ($error).');
  }
  final deviceCode = (json['device_code'] as String? ?? '').trim();
  final userCode = (json['user_code'] as String? ?? '').trim();
  final verificationUri = (json['verification_uri'] as String? ?? '').trim();
  final parsedUri = Uri.tryParse(verificationUri);
  if (deviceCode.isEmpty ||
      userCode.isEmpty ||
      parsedUri == null ||
      parsedUri.scheme != 'https' ||
      parsedUri.host.isEmpty) {
    throw StateError('GitHub returned an incomplete device sign-in response.');
  }
  final expiresIn = (json['expires_in'] as num?)?.toInt() ?? 900;
  final interval = (json['interval'] as num?)?.toInt() ?? 5;
  return GitHubDeviceCode(
    deviceCode: deviceCode,
    userCode: userCode,
    verificationUri: verificationUri,
    expiresIn: expiresIn > 0 ? expiresIn : 900,
    interval: interval > 0 ? interval : 5,
  );
}

Future<GitHubDevicePollResult> pollGitHubDeviceToken(
  String clientId,
  String deviceCode, {
  GitHubRequest? request,
}) async {
  final trimmedId = clientId.trim();
  final trimmedCode = deviceCode.trim();
  if (trimmedId.isEmpty) {
    throw const FormatException('Enter a GitHub OAuth Client ID.');
  }
  if (trimmedCode.isEmpty) {
    throw const FormatException('Missing GitHub device code.');
  }
  final body = utf8.encode(
    Uri(
      queryParameters: {
        'client_id': trimmedId,
        'device_code': trimmedCode,
        'grant_type': 'urn:ietf:params:oauth:grant-type:device_code',
      },
    ).query,
  );
  final send = request ?? transport.githubRequest;
  final response = await send(
    'POST',
    Uri.https('github.com', '/login/oauth/access_token'),
    _oauthHeaders,
    body,
    _oauthJsonLimit,
  );
  if (response.status < 200 || response.status >= 500) {
    return GitHubDeviceFailed('GitHub authentication failed (HTTP ${response.status}).');
  }
  final json = _decodeJsonObject(response);
  if (json == null) {
    return const GitHubDeviceFailed('GitHub returned an unexpected response.');
  }
  final accessToken = (json['access_token'] as String? ?? '').trim();
  if (accessToken.isNotEmpty) {
    return GitHubDeviceAuthorized(accessToken);
  }
  final error = (json['error'] as String? ?? '').trim();
  final description = (json['error_description'] as String?)?.trim();
  switch (error) {
    case 'authorization_pending':
      return const GitHubDevicePending();
    case 'slow_down':
      final interval = (json['interval'] as num?)?.toInt();
      return GitHubDevicePending(slowDownSeconds: interval != null && interval > 0 ? interval : 5);
    case 'expired_token':
      return GitHubDeviceFailed(
        description?.isNotEmpty == true
            ? description!
            : 'The device code expired. Start sign-in again.',
      );
    case 'access_denied':
      return GitHubDeviceFailed(
        description?.isNotEmpty == true ? description! : 'GitHub sign-in was cancelled.',
      );
    case 'incorrect_client_credentials':
      return GitHubDeviceFailed(
        description?.isNotEmpty == true ? description! : 'Invalid GitHub OAuth Client ID.',
      );
    case 'incorrect_device_code':
      return GitHubDeviceFailed(
        description?.isNotEmpty == true
            ? description!
            : 'Invalid device code. Start sign-in again.',
      );
    default:
      if (error.isNotEmpty) {
        return GitHubDeviceFailed(
          description?.isNotEmpty == true ? description! : 'GitHub sign-in failed ($error).',
        );
      }
      return GitHubDeviceFailed('GitHub authentication failed (HTTP ${response.status}).');
  }
}
