// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';
import 'dart:js_interop';
import 'dart:typed_data';

import 'package:web/web.dart' as web;

import '../tool_bridge.dart';
import 'ai_http.dart' show AiHttpCancel, AiHttpResponse;

const _maxBytes = 32 * 1024 * 1024;

bool get supportsComfyWebSocket => false;

Future<AiHttpResponse> postJson(
  Uri uri, {
  Map<String, String> headers = const {},
  required String body,
  AiHttpCancel? cancel,
  String sizeError = 'Provider response exceeds size limit.',
}) => _fetch(
  'POST',
  uri,
  headers: headers,
  body: body,
  isJson: true,
  cancel: cancel,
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
}) => _fetch(
  'GET',
  uri,
  headers: headers,
  cancel: cancel,
  responseTimeout: timeout,
  chunkTimeout: timeout,
  sizeError: sizeError,
);

Future<AiHttpResponse> _fetch(
  String method,
  Uri uri, {
  required Map<String, String> headers,
  String? body,
  bool isJson = false,
  AiHttpCancel? cancel,
  required Duration responseTimeout,
  required Duration chunkTimeout,
  required String sizeError,
}) async {
  if (cancel?.isCancelled == true) throw const BridgeException('Cancelled');
  final controller = web.AbortController();
  void abort() => controller.abort();
  cancel?.onCancel(abort);
  try {
    final webHeaders = web.Headers();
    if (isJson) webHeaders.set('content-type', 'application/json');
    headers.forEach((key, value) => webHeaders.set(key, value));
    final init = web.RequestInit(
      method: method,
      headers: webHeaders,
      redirect: 'error',
      signal: controller.signal,
    );
    if (body != null) init.body = body.toJS;
    final response = await web.window.fetch(uri.toString().toJS, init).toDart.timeout(
      responseTimeout,
      onTimeout: () {
        controller.abort();
        throw TimeoutException('Request timed out.', responseTimeout);
      },
    );
    if (response.status != 200) {
      final stream = response.body;
      if (stream != null) {
        unawaited(stream.cancel().toDart.then<void>((_) {}, onError: (Object _) {}));
      }
      return AiHttpResponse(response.status, Uint8List(0));
    }
    final bodyStream = response.body;
    if (bodyStream == null) {
      return AiHttpResponse(response.status, Uint8List(0));
    }
    final reader = bodyStream.getReader() as web.ReadableStreamDefaultReader;
    final bytes = BytesBuilder(copy: false);
    try {
      while (true) {
        final chunkResult = await reader.read().toDart.timeout(
          chunkTimeout,
          onTimeout: () {
            controller.abort();
            throw TimeoutException('Response timed out.', chunkTimeout);
          },
        );
        if (chunkResult.done) break;
        final value = chunkResult.value;
        if (value == null) continue;
        final chunk = (value as JSUint8Array).toDart;
        if (bytes.length + chunk.length > _maxBytes) {
          controller.abort();
          throw BridgeException(sizeError);
        }
        bytes.add(chunk);
      }
    } finally {
      try {
        reader.releaseLock();
      } catch (_) {}
    }
    return AiHttpResponse(response.status, bytes.takeBytes());
  } catch (error) {
    if (cancel?.isCancelled == true) {
      throw const BridgeException('Cancelled');
    }
    if (error is BridgeException || error is TimeoutException) rethrow;
    throw BridgeException('Network request failed: $error');
  } finally {
    cancel?.removeCancel(abort);
  }
}

Future<String> runComfyWebSocket(
  Uri wsUri,
  Future<String> Function() submitPrompt, {
  AiHttpCancel? cancel,
}) async {
  throw const BridgeException('ComfyUI local workflows require the desktop app.');
}
