// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

import '../tool_bridge.dart';

const _channel = MethodChannel('org.synthyboy.skin_studio/apple_agent');
bool get supportsAppleAgent => !kIsWeb && defaultTargetPlatform == TargetPlatform.iOS;
int _requestNumber = 0;

Future<String> appleModelStatus() async {
  if (!supportsAppleAgent) return 'unavailable';
  try {
    return await _channel.invokeMethod<String>('modelStatus') ?? 'unavailable';
  } on PlatformException {
    return 'unavailable';
  } on MissingPluginException {
    return 'unavailable';
  }
}

class AppleAgentRequest {
  final String _id = (++_requestNumber).toString();

  Future<Json> chat(List<Json> messages, {required int maxTokens}) async {
    final instructions = messages
        .where((m) => m['role'] == 'system')
        .map((m) => m['content'])
        .join('\n');
    final prompt = messages
        .where((m) => m['role'] != 'system')
        .map((m) => '${m['role']}: ${m['content']}')
        .join('\n\n');
    try {
      final text = await _channel.invokeMethod<String>('chat', {
        'id': _id,
        'instructions': instructions,
        'prompt': prompt,
        'maxTokens': maxTokens,
      });
      return {'text': text ?? '', 'usage': null};
    } on PlatformException catch (error) {
      throw BridgeException(error.message ?? 'Apple Intelligence is unavailable.');
    } on MissingPluginException {
      throw const BridgeException('Apple Intelligence is unavailable.');
    }
  }

  void cancel() {
    unawaited(_channel.invokeMethod<void>('cancel', _id).catchError((Object _) {}));
  }
}

VoidCallback listenForVoiceLabel(Future<void> Function(String) onLabel) {
  if (!supportsAppleAgent) return () {};
  var closed = false, draining = false, requested = false;
  Future<void> drain() async {
    requested = true;
    if (draining || closed) return;
    draining = true;
    try {
      while (requested && !closed) {
        requested = false;
        final label = await _channel.invokeMethod<String>('takeVoiceLabel');
        if (label != null && !closed) await onLabel(label);
      }
    } on PlatformException {
      // The app can still be used with typed labels.
    } on MissingPluginException {
      // Older iOS runners have no voice channel.
    } finally {
      draining = false;
    }
  }

  _channel.setMethodCallHandler((call) async {
    if (call.method == 'voiceLabelReady') unawaited(drain());
  });
  unawaited(drain());
  return () {
    closed = true;
    _channel.setMethodCallHandler(null);
  };
}
