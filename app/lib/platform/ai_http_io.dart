// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import '../tool_bridge.dart';
import 'ai_http.dart' show AiHttpCancel, AiHttpResponse;

const _maxBytes = 32 * 1024 * 1024;

bool get supportsComfyWebSocket => true;

Future<AiHttpResponse> postJson(
  Uri uri, {
  Map<String, String> headers = const {},
  required String body,
  AiHttpCancel? cancel,
  String sizeError = 'Provider response exceeds size limit.',
}) => _send(
  'POST',
  uri,
  headers: headers,
  body: utf8.encode(body),
  isJson: true,
  cancel: cancel,
  requestTimeout: const Duration(seconds: 20),
  responseTimeout: const Duration(minutes: 5),
  chunkTimeout: const Duration(minutes: 2),
  sizeError: sizeError,
);

Future<AiHttpResponse> getBytes(
  Uri uri, {
  Map<String, String> headers = const {},
  AiHttpCancel? cancel,
  Duration timeout = const Duration(seconds: 30),
  String sizeError = 'Provider response exceeds size limit.',
}) => _send(
  'GET',
  uri,
  headers: headers,
  cancel: cancel,
  requestTimeout: timeout,
  responseTimeout: timeout,
  chunkTimeout: timeout,
  sizeError: sizeError,
);

Future<AiHttpResponse> _send(
  String method,
  Uri uri, {
  required Map<String, String> headers,
  List<int>? body,
  bool isJson = false,
  AiHttpCancel? cancel,
  required Duration requestTimeout,
  required Duration responseTimeout,
  required Duration chunkTimeout,
  required String sizeError,
}) async {
  if (cancel?.isCancelled == true) throw const BridgeException('Cancelled');
  final client = HttpClient()..connectionTimeout = const Duration(seconds: 15);
  void abort() => client.close(force: true);
  cancel?.onCancel(abort);
  try {
    final request = await client.openUrl(method, uri).timeout(requestTimeout);
    request.followRedirects = false;
    if (isJson) request.headers.contentType = ContentType.json;
    headers.forEach(request.headers.set);
    if (body != null) request.add(body);
    final response = await request.close().timeout(responseTimeout);
    if (response.statusCode != 200) {
      return AiHttpResponse(response.statusCode, Uint8List(0));
    }
    final bytes = BytesBuilder(copy: false);
    await for (final chunk in response.timeout(chunkTimeout)) {
      if (bytes.length + chunk.length > _maxBytes) {
        throw BridgeException(sizeError);
      }
      bytes.add(chunk);
    }
    return AiHttpResponse(response.statusCode, bytes.takeBytes());
  } on HttpException {
    if (cancel?.isCancelled == true) throw const BridgeException('Cancelled');
    rethrow;
  } on SocketException {
    if (cancel?.isCancelled == true) throw const BridgeException('Cancelled');
    rethrow;
  } finally {
    cancel?.removeCancel(abort);
    client.close(force: true);
  }
}

Future<String> runComfyWebSocket(
  Uri wsUri,
  Future<String> Function() submitPrompt, {
  AiHttpCancel? cancel,
}) async {
  if (cancel?.isCancelled == true) throw const BridgeException('Cancelled');
  final ws = await WebSocket.connect(wsUri.toString()).timeout(const Duration(seconds: 15));
  void closeSocket() => ws.close();
  cancel?.onCancel(closeSocket);
  if (cancel?.isCancelled == true) {
    cancel?.removeCancel(closeSocket);
    await ws.close();
    throw const BridgeException('Cancelled');
  }
  final completed = Completer<void>();
  String? promptId;
  final early = <Json>[];
  void inspect(Json event) {
    final data = event['data'];
    if (data is! Map || data['prompt_id'] != promptId || completed.isCompleted) return;
    if (event['type'] == 'execution_error' || event['type'] == 'execution_interrupted') {
      completed.completeError(const BridgeException('ComfyUI execution failed.'));
    } else if (event['type'] == 'execution_success' ||
        (event['type'] == 'executing' && data['node'] == null)) {
      completed.complete();
    }
  }

  final subscription = ws.listen(
    (event) {
      if (event is! String || event.length > 1024 * 1024) return;
      try {
        final value = jsonDecode(event) as Json;
        if (promptId == null) {
          if (early.length < 128) early.add(value);
        } else {
          inspect(value);
        }
      } catch (_) {}
    },
    onDone: () {
      if (!completed.isCompleted) {
        completed.completeError(
          cancel?.isCancelled == true
              ? const BridgeException('Cancelled')
              : const BridgeException('ComfyUI connection closed.'),
        );
      }
    },
    onError: (Object e) {
      if (!completed.isCompleted) {
        completed.completeError(
          cancel?.isCancelled == true
              ? const BridgeException('Cancelled')
              : const BridgeException('ComfyUI connection failed.'),
        );
      }
    },
  );
  // Attach an error handler immediately, including if queue submission fails.
  unawaited(completed.future.then<void>((_) {}, onError: (Object e) {}));
  try {
    promptId = await submitPrompt();
    if (!RegExp(r'^[A-Za-z0-9_-]{1,128}$').hasMatch(promptId)) {
      throw const BridgeException('Invalid ComfyUI prompt ID.');
    }
    for (final event in early) {
      inspect(event);
    }
    await completed.future.timeout(const Duration(minutes: 5));
    return promptId;
  } finally {
    cancel?.removeCancel(closeSocket);
    await subscription.cancel();
    await ws.close();
  }
}
