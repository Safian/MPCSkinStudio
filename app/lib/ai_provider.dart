// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:async';
import 'dart:math';
import 'dart:io';
import 'dart:typed_data';

import 'tool_bridge.dart';
import 'ai_settings.dart';

enum CloudAi {
  openai('OpenAI'),
  gemini('Gemini'),
  claude('Claude');

  const CloudAi(this.label);
  final String label;
  bool get supportsImages => this != claude;
  AiProvider text(String key, {AiBudget? budget}) => switch (this) {
    openai => AiProvider(
      'https://api.openai.com/v1',
      'gpt-6.1-terra',
      key,
      budget: budget,
      protocol: AiProtocol.openai,
    ),
    gemini => AiProvider(
      'https://generativelanguage.googleapis.com/v1beta/openai',
      'gemini-4-hydrogen',
      key,
      budget: budget,
      protocol: AiProtocol.geminiText,
    ),
    claude => AiProvider(
      'https://api.anthropic.com/v1',
      'claude-haiku-5-5',
      key,
      budget: budget,
      protocol: AiProtocol.claude,
    ),
  };
  AiProvider image(String key, {AiBudget? budget}) => switch (this) {
    openai => AiProvider(
      'https://api.openai.com/v1',
      'gpt-image-2.6-flare',
      key,
      budget: budget,
      protocol: AiProtocol.openai,
    ),
    gemini => AiProvider(
      'https://generativelanguage.googleapis.com/v1beta',
      'gemini-3.1-flash-image',
      key,
      budget: budget,
      protocol: AiProtocol.geminiImage,
    ),
    claude => throw const BridgeException(
      'Claude does not generate raster images. Select OpenAI, Gemini or a local image provider.',
    ),
  };
  static CloudAi? fromName(Object? name) => values.where((v) => v.name == name).firstOrNull;
}

const claudeApiVersion = '2026-10-21';

enum AiProtocol { compatible, openai, geminiText, geminiImage, claude }

class AiEmptyTextException extends BridgeException {
  const AiEmptyTextException({required this.retryable})
    : super('The provider returned no action. You can try the request again.');

  final bool retryable;
}

class AiHttpException extends BridgeException {
  AiHttpException(this.status, AiProtocol protocol) : super(_message(status, protocol));

  final int status;

  static String _message(int status, AiProtocol protocol) {
    final service = switch (protocol) {
      AiProtocol.openai => 'OpenAI',
      AiProtocol.geminiText || AiProtocol.geminiImage => 'Gemini',
      AiProtocol.claude => 'Claude',
      AiProtocol.compatible => 'The provider',
    };
    return switch (status) {
      401 =>
        '$service rejected the API credentials (HTTP 401). Check the saved key in AI settings.',
      403 => '$service denied access (HTTP 403). Check project permissions and model access.',
      429 =>
        '$service rate limit or quota reached (HTTP 429). Check provider usage or retry later.',
      502 || 503 || 504 =>
        '$service is temporarily unavailable (HTTP $status). Retry or choose another saved agent in AI settings.',
      _ => '$service returned HTTP $status.',
    };
  }
}

/// Independent cloud presets and advanced user-selected compatible endpoints.
/// No implicit provider fallback, redirects, remote image downloads or key storage.
class AiProvider {
  AiProvider(
    this.base,
    this.model,
    this.key, {
    this.budget,
    this.protocol = AiProtocol.compatible,
    this.effort,
  });
  final String? effort;
  final AiProtocol protocol;
  final AiBudget? budget;
  final String base, model, key;
  final Set<HttpClient> _clients = {};
  WebSocket? _socket;

  bool _cancelled = false;

  void _ensureActive() {
    if (_cancelled) throw const BridgeException('Cancelled');
  }

  Uri endpoint(String operation) {
    _ensureActive();
    if (protocol != AiProtocol.compatible && key.trim().isEmpty) {
      throw const BridgeException('Enter the API key for the selected provider.');
    }
    final uri = Uri.parse(base.trim());
    final loopback = ['localhost', '127.0.0.1', '::1'].contains(uri.host);
    if (uri.host.isEmpty ||
        uri.userInfo.isNotEmpty ||
        uri.hasQuery ||
        uri.hasFragment ||
        !(uri.scheme == 'https' || (uri.scheme == 'http' && loopback))) {
      throw const BridgeException('Use HTTPS or an explicitly configured loopback HTTP endpoint.');
    }
    if (model.trim().isEmpty) throw const BridgeException('Select an exact model ID.');
    return uri.replace(path: '${uri.path.replaceFirst(RegExp(r'/+$'), '')}/$operation');
  }

  void cancel() {
    _cancelled = true;
    for (final client in List.of(_clients)) {
      client.close(force: true);
    }
    _clients.clear();
    _socket?.close();
  }

  Future<Json> _request(String operation, Json body, {bool includeModel = true}) async {
    _ensureActive();
    final url = endpoint(operation);
    final client = HttpClient()..connectionTimeout = const Duration(seconds: 15);
    _clients.add(client);
    try {
      final request = await client.postUrl(url).timeout(const Duration(seconds: 20));
      request.followRedirects = false;
      request.headers.contentType = ContentType.json;
      headers.forEach(request.headers.set);
      request.add(utf8.encode(jsonEncode({if (includeModel) 'model': model, ...body})));
      final response = await request.close().timeout(const Duration(minutes: 5));
      if (response.statusCode != 200) {
        throw AiHttpException(response.statusCode, protocol);
      }
      final bytes = BytesBuilder(copy: false);
      await for (final chunk in response.timeout(const Duration(minutes: 2))) {
        if (bytes.length + chunk.length > 32 * 1024 * 1024) {
          throw const BridgeException('Provider response exceeds size limit.');
        }
        bytes.add(chunk);
      }
      return jsonDecode(utf8.decode(bytes.takeBytes())) as Json;
    } on HttpException {
      if (_cancelled) throw const BridgeException('Cancelled');
      rethrow;
    } on SocketException {
      if (_cancelled) throw const BridgeException('Cancelled');
      rethrow;
    } finally {
      client.close(force: true);
      _clients.remove(client);
    }
  }

  Map<String, String> get headers => {
    if (key.trim().isNotEmpty &&
        protocol != AiProtocol.geminiImage &&
        protocol != AiProtocol.claude)
      HttpHeaders.authorizationHeader: 'Bearer ${key.trim()}',
    if (protocol == AiProtocol.claude) ...{
      'x-api-key': key.trim(),
      'anthropic-version': claudeApiVersion,
    },
    if (protocol == AiProtocol.geminiImage) 'x-goog-api-key': key.trim(),
  };

  (String, Json) chatRequest(List<Json> messages, int maxTokens) {
    if (protocol == AiProtocol.claude) {
      return (
        'messages',
        {
          'system': messages
              .where((m) => m['role'] == 'system')
              .map((m) => m['content'])
              .join('\n'),
          'messages': messages.where((m) => m['role'] != 'system').toList(),
          'stream': false,
          'max_tokens': maxTokens,
          if (effort != null) 'output_config': {'effort': effort},
        },
      );
    }
    return (
      'chat/completions',
      {
        'messages': messages,
        'stream': false,
        if (protocol == AiProtocol.openai) ...{
          'max_completion_tokens': maxTokens,
          'reasoning_effort': effort ?? 'none',
        } else
          'max_tokens': maxTokens,
        if (protocol == AiProtocol.geminiText && effort != null) 'reasoning_effort': effort,
      },
    );
  }

  Json decodeChat(Json result) {
    final choices = (result['choices'] as List?)?.whereType<Json>();
    final choice = choices?.firstOrNull;
    final message = choice?['message'];
    final text = protocol == AiProtocol.claude
        ? (result['content'] as List? ?? const [])
              .whereType<Json>()
              .where((block) => block['type'] == 'text')
              .map((block) => block['text'])
              .whereType<String>()
              .join('\n')
        : message is Json
        ? message['content']
        : null;
    if (text is! String || text.trim().isEmpty) {
      final reason = choice?['finish_reason'] ?? result['stop_reason'];
      throw AiEmptyTextException(
        retryable:
            choice != null &&
            const {null, 'stop', 'length'}.contains(reason) &&
            (message is! Json || message['refusal'] == null),
      );
    }
    return {'text': text, 'usage': result['usage']};
  }

  Future<Json> chat(List<Json> messages, {int maxTokens = 2048}) async {
    final request = chatRequest(messages, maxTokens);
    endpoint(request.$1);
    budget?.reserve(model, tokens: maxTokens);
    return decodeChat(await _request(request.$1, request.$2));
  }

  Json geminiImageRequest(String prompt, Uint8List? reference) => {
    'contents': [
      {
        'role': 'user',
        'parts': [
          {'text': prompt},
          if (reference != null)
            {
              'inlineData': {'mimeType': 'image/png', 'data': base64Encode(reference)},
            },
        ],
      },
    ],
    'generationConfig': {
      'responseModalities': ['TEXT', 'IMAGE'],
      'imageConfig': {'imageSize': '1K'},
    },
  };

  Uint8List decodeGeminiImage(Json result) {
    for (final item in (result['candidates'] as List? ?? [])) {
      for (final part in (item['content']?['parts'] as List? ?? [])) {
        final data = part['inlineData'];
        if (data is Map &&
            data['data'] is String &&
            data['mimeType'] is String &&
            (data['mimeType'] as String).startsWith('image/')) {
          return base64Decode(data['data'] as String);
        }
      }
    }
    throw const BridgeException('Gemini did not return an image.');
  }

  /// Explicitly selected local ComfyUI API workflow. Never read it from a skin.
  Future<Uint8List> comfyImage(Json workflow, String prompt) async {
    final baseUri = endpoint('prompt');
    if (baseUri.scheme != 'http' || !['127.0.0.1', '::1'].contains(baseUri.host)) {
      throw const BridgeException('ComfyUI requires an explicit HTTP loopback IP.');
    }
    var modelSlots = 0, promptSlots = 0;
    dynamic substitute(dynamic value) {
      if (value is String) {
        if (value.contains('{{model}}')) modelSlots++;
        if (value.contains('{{prompt}}')) promptSlots++;
        return value.replaceAll('{{model}}', model).replaceAll('{{prompt}}', prompt);
      }
      if (value is Map) return {for (final e in value.entries) e.key: substitute(e.value)};
      if (value is List) return value.map(substitute).toList();
      return value;
    }

    final resolved = substitute(workflow);
    if (modelSlots == 0 || promptSlots == 0) {
      throw const BridgeException(
        'Workflow must contain explicit {{model}} and {{prompt}} inputs.',
      );
    }
    budget?.reserve(model, image: true);
    final clientId =
        'studio-${Random.secure().nextInt(1 << 31)}-${DateTime.now().microsecondsSinceEpoch}';
    final ws = await WebSocket.connect(
      endpoint('ws').replace(scheme: 'ws', queryParameters: {'clientId': clientId}).toString(),
    ).timeout(const Duration(seconds: 15));
    if (_cancelled) {
      await ws.close();
      throw const BridgeException('Cancelled');
    }
    _socket = ws;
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
          completed.completeError(const BridgeException('ComfyUI connection closed.'));
        }
      },
      onError: (Object e) {
        if (!completed.isCompleted) {
          completed.completeError(const BridgeException('ComfyUI connection failed.'));
        }
      },
    );
    // Attach an error handler immediately, including if queue submission fails.
    unawaited(completed.future.then<void>((_) {}, onError: (Object e) {}));
    try {
      final submitted = await _request('prompt', {
        'prompt': resolved,
        'client_id': clientId,
      }, includeModel: false);
      promptId = submitted['prompt_id'] as String;
      if (!RegExp(r'^[A-Za-z0-9_-]{1,128}$').hasMatch(promptId)) {
        throw const BridgeException('Invalid ComfyUI prompt ID.');
      }
      for (final event in early) {
        inspect(event);
      }
      await completed.future.timeout(const Duration(minutes: 5));
      final history =
          jsonDecode(utf8.decode(await _getBounded(endpoint('history/$promptId')))) as Json;
      final outputs = (history[promptId] as Json)['outputs'] as Json;
      for (final node in outputs.values) {
        final images = (node as Json)['images'] as List?;
        if (images == null || images.isEmpty) continue;
        final image = images.first as Json;
        final filename = image['filename'], subfolder = image['subfolder'], type = image['type'];
        if (filename is! String ||
            subfolder is! String ||
            type is! String ||
            !['output', 'temp'].contains(type)) {
          throw const BridgeException('Invalid ComfyUI output.');
        }
        return await _getBounded(
          endpoint(
            'view',
          ).replace(queryParameters: {'filename': filename, 'subfolder': subfolder, 'type': type}),
        );
      }
      throw const BridgeException('ComfyUI returned no image.');
    } finally {
      await subscription.cancel();
      await ws.close();
      if (identical(_socket, ws)) _socket = null;
    }
  }

  Future<Uint8List> _getBounded(Uri uri) async {
    _ensureActive();
    final client = HttpClient()..connectionTimeout = const Duration(seconds: 15);
    _clients.add(client);
    try {
      final req = await client.getUrl(uri);
      req.followRedirects = false;
      final trimmed = key.trim();
      if (trimmed.isNotEmpty) {
        req.headers.set(HttpHeaders.authorizationHeader, 'Bearer $trimmed');
      }
      final res = await req.close().timeout(const Duration(seconds: 30));
      if (res.statusCode != 200) throw const BridgeException('ComfyUI output request failed.');
      final bytes = BytesBuilder(copy: false);
      await for (final chunk in res.timeout(const Duration(seconds: 30))) {
        if (bytes.length + chunk.length > 32 * 1024 * 1024) {
          throw const BridgeException('ComfyUI output exceeds size budget.');
        }
        bytes.add(chunk);
      }
      return bytes.takeBytes();
    } on HttpException {
      if (_cancelled) throw const BridgeException('Cancelled');
      rethrow;
    } on SocketException {
      if (_cancelled) throw const BridgeException('Cancelled');
      rethrow;
    } finally {
      client.close(force: true);
      _clients.remove(client);
    }
  }

  Future<Uint8List> image(String prompt, {bool webUi = false, Uint8List? reference}) async {
    if (protocol == AiProtocol.claude || protocol == AiProtocol.geminiText) {
      throw const BridgeException('This provider does not generate images.');
    }
    if (protocol == AiProtocol.geminiImage) {
      if (reference != null && reference.length > 12 * 1024 * 1024) {
        throw const BridgeException('Reference image exceeds size limit.');
      }
      final operation = 'models/$model:generateContent';
      endpoint(operation);
      budget?.reserve(model, image: true);
      return decodeGeminiImage(
        await _request(operation, geminiImageRequest(prompt, reference), includeModel: false),
      );
    }
    endpoint(webUi ? 'sdapi/v1/txt2img' : 'images/generations');
    if (reference != null && (!webUi || reference.length > 12 * 1024 * 1024)) {
      throw const BridgeException('Reference input requires a bounded WebUI image.');
    }
    budget?.reserve(model, image: true);
    if (webUi) {
      final result = await _request(reference == null ? 'sdapi/v1/txt2img' : 'sdapi/v1/img2img', {
        if (reference != null) 'init_images': ['data:image/png;base64,${base64Encode(reference)}'],
        if (reference != null) 'denoising_strength': 0.55,
        'prompt': prompt,
        'batch_size': 1,
        'n_iter': 1,
        'override_settings': {'sd_model_checkpoint': model},
        'override_settings_restore_afterwards': true,
      }, includeModel: false);
      final images = result['images'];
      if (images is! List || images.isEmpty || images.first is! String) {
        throw const BridgeException('Image endpoint returned no images.');
      }
      return base64Decode(images.first as String);
    }
    final result = await _request('images/generations', {
      'prompt': prompt,
      'n': 1,
      if (!model.startsWith('gpt-image')) 'response_format': 'b64_json',
    });
    final data = result['data'];
    final first = data is List && data.isNotEmpty ? data.first : null;
    final encoded = first is Json ? first['b64_json'] : null;
    if (encoded is! String) throw const BridgeException('Image endpoint must return b64_json.');
    return base64Decode(encoded);
  }
}
