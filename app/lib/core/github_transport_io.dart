// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';
import 'dart:typed_data';

Future<({int status, Map<String, String> headers, Uint8List body})> githubRequest(
  String method,
  Uri uri,
  Map<String, String> headers,
  List<int>? body,
  int byteLimit,
) async {
  final client = HttpClient()..connectionTimeout = const Duration(seconds: 15);
  Future<({int status, Map<String, String> headers, Uint8List body})> send() async {
    final request = await client.openUrl(method, uri);
    request.followRedirects = false;
    headers.forEach((name, value) => request.headers.set(name, value));
    if (body != null) request.add(body);
    final response = await request.close();
    if (response.contentLength > byteLimit) throw StateError('The GitHub response is too large.');
    final bytes = BytesBuilder(copy: false);
    await for (final chunk in response) {
      if (chunk.length > byteLimit - bytes.length) {
        throw StateError('The GitHub response is too large.');
      }
      bytes.add(chunk);
    }
    final data = <String, String>{};
    response.headers.forEach((key, values) => data[key.toLowerCase()] = values.join(', '));
    return (status: response.statusCode, headers: data, body: bytes.takeBytes());
  }

  try {
    return await send().timeout(const Duration(minutes: 2));
  } finally {
    client.close(force: true);
  }
}
