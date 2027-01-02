// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:math';
import 'dart:typed_data';

import 'platform/agent_cli.dart';
import 'platform/ai_http.dart';
import 'tool_bridge.dart';
import 'ai_settings.dart';

enum CloudAi {
  openai('OpenAI'),
  gemini('Gemini'),
  claude('Claude'),
  antigravityCli('Gemini (Antigravity CLI)', AgentCli.antigravity),
  claudeCodeCli('Claude Code', AgentCli.claudeCode),
  codexCli('Codex CLI', AgentCli.codex);

  const CloudAi(this.label, [this.cli]);
  final String label;

  /// Set for a command line agent: it signs in on its own and has no key here.
  final AgentCli? cli;
  bool get supportsImages => this == openai || this == gemini;

  /// The providers that take an API key.
  static List<CloudAi> get keyed => [openai, gemini, claude];

  /// The providers this platform can run.
  static List<CloudAi> get available => supportsAgentCli ? values : keyed;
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
    // The same models as the API presets; Codex keeps its own default.
    antigravityCli => AiProvider(
      cli!.name,
      'gemini-4-hydrogen',
      '',
      budget: budget,
      protocol: AiProtocol.cli,
    ),
    claudeCodeCli => AiProvider(
      cli!.name,
      'claude-haiku-5-5',
      '',
      budget: budget,
      protocol: AiProtocol.cli,
    ),
    codexCli => AiProvider(
      cli!.name,
      codexDefaultModel,
      '',
      budget: budget,
      protocol: AiProtocol.cli,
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
    antigravityCli || claudeCodeCli || codexCli => throw const BridgeException(
      'Command line agents do not generate images. Select OpenAI, Gemini or a local image provider.',
    ),
  };
  static CloudAi? fromName(Object? name) => values.where((v) => v.name == name).firstOrNull;
}

const claudeApiVersion = '2026-10-21';

/// Stands for whatever model Codex is set to use.
const codexDefaultModel = 'codex-default';

enum AiProtocol { compatible, openai, geminiText, geminiImage, claude, cli }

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
      AiProtocol.compatible || AiProtocol.cli => 'The provider',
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
  final _cancel = AiHttpCancel();

  void _ensureActive() {
    if (_cancel.isCancelled) throw const BridgeException('Cancelled');
  }

  Uri endpoint(String operation) {
    _ensureActive();
    // A command line agent has no address; [base] names the program.
    if (protocol == AiProtocol.cli) return Uri(scheme: 'cli', host: base);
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

  void cancel() => _cancel.cancel();

  Future<Json> _request(String operation, Json body, {bool includeModel = true}) async {
    _ensureActive();
    final url = endpoint(operation);
    final response = await postJson(
      url,
      headers: headers,
      body: jsonEncode({if (includeModel) 'model': model, ...body}),
      cancel: _cancel,
    );
    if (response.statusCode != 200) {
      throw AiHttpException(response.statusCode, protocol);
    }
    return jsonDecode(utf8.decode(response.body)) as Json;
  }

  Map<String, String> get headers => {
    if (key.trim().isNotEmpty &&
        protocol != AiProtocol.geminiImage &&
        protocol != AiProtocol.claude)
      'authorization': 'Bearer ${key.trim()}',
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
    if (protocol == AiProtocol.cli) return _cliChat(messages, maxTokens);
    final request = chatRequest(messages, maxTokens);
    endpoint(request.$1);
    budget?.reserve(model, tokens: maxTokens);
    return decodeChat(await _request(request.$1, request.$2));
  }

  Future<Json> _cliChat(List<Json> messages, int maxTokens) async {
    _ensureActive();
    final cli = AgentCli.values.byName(base);
    budget?.reserve(model, tokens: maxTokens);
    final text = await runAgentCli(
      cli,
      messages,
      cancel: _cancel,
      model: model == codexDefaultModel ? null : model,
      effort: effort,
    );
    return {'text': text, 'usage': null};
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
    if (!supportsComfyWebSocket) {
      throw const BridgeException('ComfyUI local workflows require the desktop app.');
    }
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
    final promptId = await runComfyWebSocket(
      endpoint('ws').replace(scheme: 'ws', queryParameters: {'clientId': clientId}),
      () async {
        final submitted = await _request('prompt', {
          'prompt': resolved,
          'client_id': clientId,
        }, includeModel: false);
        return submitted['prompt_id'] as String;
      },
      cancel: _cancel,
    );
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
        endpoint('view')
            .replace(queryParameters: {'filename': filename, 'subfolder': subfolder, 'type': type}),
      );
    }
    throw const BridgeException('ComfyUI returned no image.');
  }

  Future<Uint8List> _getBounded(Uri uri) async {
    _ensureActive();
    final trimmed = key.trim();
    final response = await getBytes(
      uri,
      headers: {if (trimmed.isNotEmpty) 'authorization': 'Bearer $trimmed'},
      cancel: _cancel,
      timeout: const Duration(seconds: 30),
      sizeError: 'ComfyUI output exceeds size budget.',
    );
    if (response.statusCode != 200) throw const BridgeException('ComfyUI output request failed.');
    return response.body;
  }

  Future<Uint8List> image(String prompt, {bool webUi = false, Uint8List? reference}) async {
    if (const {AiProtocol.claude, AiProtocol.geminiText, AiProtocol.cli}.contains(protocol)) {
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
