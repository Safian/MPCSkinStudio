// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';

import 'ai_provider.dart';

class AiValidationClient {
  final _client = HttpClient()..connectionTimeout = const Duration(seconds: 5);
  static const _timeout = Duration(seconds: 6);

  Future<int?> status(CloudAi provider, String key) async {
    final (uri, headers) = switch (provider) {
      CloudAi.openai => (
        Uri.https('api.openai.com', '/v1/models'),
        {'Authorization': 'Bearer $key'},
      ),
      CloudAi.claude => (
        Uri.https('api.anthropic.com', '/v1/models', {'limit': '1'}),
        {'x-api-key': key, 'anthropic-version': claudeApiVersion},
      ),
      CloudAi.gemini => (
        Uri.https('generativelanguage.googleapis.com', '/v1beta/models', {'pageSize': '1'}),
        {'x-goog-api-key': key},
      ),
      _ => throw UnsupportedError('A command line agent has no key to check.'),
    };
    final request = await _client.getUrl(uri).timeout(_timeout);
    request.followRedirects = false;
    headers.forEach(request.headers.set);
    final reply = await request.close().timeout(_timeout);
    return reply.statusCode;
  }

  void close() => _client.close(force: true);
}
