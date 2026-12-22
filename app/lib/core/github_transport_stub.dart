// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:typed_data';

Future<({int status, Map<String, String> headers, Uint8List body})> githubRequest(
  String method,
  Uri uri,
  Map<String, String> headers,
  List<int>? body,
  int byteLimit,
) async => throw UnsupportedError('GitHub exchange is available in the installed app.');
