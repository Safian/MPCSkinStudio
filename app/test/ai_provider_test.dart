// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:synthyboy_skin_studio/ai_provider.dart';
import 'package:synthyboy_skin_studio/ai_settings.dart';

void main() {
  test('repair and assistant share limits without resetting session usage', () {
    final budget = AiBudget()..reserve('local', tokens: 10);
    budget.restoreLimits({
      'allowlist': ['local'],
      'maxImages': 0,
      'maxRequests': 2,
    });
    expect(() => budget.reserve('remote'), throwsException);
    expect(() => budget.reserve('local', image: true), throwsException);
    budget.restoreLimits({'maxImages': 8, 'maxRequests': 20});
    expect(budget.maxImages, 0);
    budget.reserve('local');
    expect(() => budget.reserve('local'), throwsException);
    expect(budget.outputTokens, 10);
  });

  test('cancel before transport prevents later requests and reservations', () async {
    final budget = AiBudget();
    final provider = AiProvider('http://127.0.0.1:8188', 'local', '', budget: budget)..cancel();
    await expectLater(provider.image('asset'), throwsException);
    await expectLater(provider.chat([]), throwsException);
    expect(budget.requests, 0);
  });

  test('cancel interrupts a text request after the server receives it', () async {
    final server = await HttpServer.bind(InternetAddress.loopbackIPv4, 0);
    addTearDown(() => server.close(force: true));
    final arrived = server.first;
    final budget = AiBudget()..maxRequests = 1;
    final provider = AiProvider('http://127.0.0.1:${server.port}/v1', 'local', '', budget: budget);
    final interrupted = expectLater(
      provider.chat([
        {'role': 'user', 'content': 'draft'},
      ]),
      throwsException,
    );
    final request = await arrived.timeout(const Duration(seconds: 5));
    await request.drain<void>();
    expect(request.uri.path, '/v1/chat/completions');
    provider.cancel();
    await interrupted.timeout(const Duration(seconds: 5));
    await expectLater(provider.chat([]), throwsException);
    expect(budget.requests, 1);
  });

  test('cloud presets bind a key to the correct service and choose models automatically', () {
    final openai = CloudAi.openai.text('oa-key');
    final gemini = CloudAi.gemini.text('g-key');
    final claude = CloudAi.claude.text('c-key');
    expect(
      openai.endpoint('chat/completions').toString(),
      'https://api.openai.com/v1/chat/completions',
    );
    expect(
      gemini.endpoint('chat/completions').toString(),
      'https://generativelanguage.googleapis.com/v1beta/openai/chat/completions',
    );
    expect(claude.endpoint('messages').toString(), 'https://api.anthropic.com/v1/messages');
    expect(openai.headers['authorization'], 'Bearer oa-key');
    expect(gemini.headers['authorization'], 'Bearer g-key');
    expect(claude.headers['x-api-key'], 'c-key');
    expect(claude.headers['anthropic-version'], isNotEmpty);
    expect(() => CloudAi.openai.text('').endpoint('chat/completions'), throwsException);
    final messages = [
      {'role': 'system', 'content': 'design rules'},
      {'role': 'user', 'content': 'design a screen'},
    ];
    final request = claude.chatRequest(messages, 2048);
    expect(request.$1, 'messages');
    expect(request.$2['system'], 'design rules');
    expect(request.$2['messages'], [messages.last]);
    expect(request.$2['max_tokens'], 2048);
    expect(openai.chatRequest(messages, 2048).$2['max_completion_tokens'], 2048);
    expect(
      claude.decodeChat({
        'content': [
          {'type': 'thinking', 'thinking': 'hidden'},
          {'type': 'text', 'text': 'draft'},
        ],
        'usage': {'output_tokens': 10},
      })['text'],
      'draft',
    );
    expect(() => CloudAi.claude.image('c-key'), throwsException);
    final image = CloudAi.gemini.image('g-key');
    expect(image.headers, {'x-goog-api-key': 'g-key'});
    expect(image.model, 'gemini-3.1-flash-image');
    expect(
      image.endpoint('models/${image.model}:generateContent').host,
      'generativelanguage.googleapis.com',
    );
    final body = image.geminiImageRequest('asset', Uint8List.fromList([1, 2, 3]));
    expect(body['contents'][0]['parts'][1]['inlineData']['data'], 'AQID');
    expect(
      image.decodeGeminiImage({
        'candidates': [
          {
            'content': {
              'parts': [
                {'text': 'description'},
                {
                  'inlineData': {'mimeType': 'image/png', 'data': 'AQID'},
                },
              ],
            },
          },
        ],
      }),
      [1, 2, 3],
    );
    expect(CloudAi.openai.image('oa-key').model, startsWith('gpt-image'));
  });
  test('temporary upstream failure is identified separately from rejected credentials', () async {
    final server = await HttpServer.bind(InternetAddress.loopbackIPv4, 0);
    addTearDown(() => server.close(force: true));
    server.listen((request) async {
      await request.drain<void>();
      request.response.statusCode = HttpStatus.serviceUnavailable;
      await request.response.close();
    });
    final provider = AiProvider(
      'http://127.0.0.1:${server.port}/v1',
      'claude-haiku-5-5',
      'test-key',
      protocol: AiProtocol.claude,
    );
    await expectLater(
      provider.chat([
        {'role': 'user', 'content': 'OK'},
      ], maxTokens: 24),
      throwsA(
        isA<AiHttpException>()
            .having((error) => error.status, 'status', 503)
            .having(
              (error) => error.message,
              'message',
              contains('Claude is temporarily unavailable'),
            ),
      ),
    );
  });

  test('saved keys are isolated by provider and preserve profile settings', () async {
    FlutterSecureStorage.setMockInitialValues({});
    await AiSettings.save({
      'cloud': 'claude',
      'cloudKeys': {'claude': 'c-key'},
      'maxImages': 3,
    });
    await AiSettings.saveCloudKey('gemini', 'g-key');
    final profile = await AiSettings.load();
    expect(profile?['cloud'], 'claude');
    expect(profile?['cloudKeys'], {'claude': 'c-key', 'gemini': 'g-key'});
    expect(profile?['maxImages'], 3);
    await AiSettings.clear();
    expect(await AiSettings.load(), isNull);
  });
  test(
    'budget rejects unapproved models and excess requests without charging rejected requests',
    () {
      final budget = AiBudget()
        ..maxRequests = 2
        ..maxOutputTokens = 10
        ..maxImages = 1;
      budget.allowedModels.add('local');
      expect(() => budget.reserve('remote'), throwsException);
      budget.reserve('local', tokens: 7);
      expect(() => budget.reserve('local', tokens: 4), throwsException);
      budget.reserve('local', image: true);
      expect(() => budget.reserve('local'), throwsException);
      expect(budget.requests, 2);
      expect(budget.outputTokens, 7);
      expect(budget.images, 1);
    },
  );
  test('independent local text and image API calls', () async {
    final server = await HttpServer.bind(InternetAddress.loopbackIPv4, 0);
    addTearDown(() => server.close(force: true));
    final seen = <String>[];
    server.listen((request) async {
      seen.add(request.uri.path);
      final body = jsonDecode(await utf8.decoder.bind(request).join());
      if (request.uri.path.endsWith('img2img')) {
        expect(body['init_images'], ['data:image/png;base64,AQID']);
        expect(body['denoising_strength'], 0.55);
      }
      request.response.headers.contentType = ContentType.json;
      request.response.write(
        jsonEncode(
          request.uri.path.endsWith('completions')
              ? {
                  'choices': [
                    {
                      'message': {'content': body['model']},
                    },
                  ],
                }
              : (request.uri.path.endsWith('txt2img') || request.uri.path.endsWith('img2img'))
              ? {
                  'images': [
                    base64Encode([1, 2, 3]),
                  ],
                }
              : {
                  'data': [
                    {
                      'b64_json': base64Encode([1, 2, 3]),
                    },
                  ],
                },
        ),
      );
      await request.response.close();
    });
    final base = 'http://127.0.0.1:${server.port}/v1';
    expect(
      (await AiProvider(base, 'local-text', '').chat([
        {'role': 'user', 'content': 'hello'},
      ]))['text'],
      'local-text',
    );
    expect(await AiProvider(base, 'local-image', '').image('concept'), [1, 2, 3]);
    expect(
      await AiProvider(
        'http://127.0.0.1:${server.port}',
        'checkpoint',
        '',
      ).image('concept', webUi: true),
      [1, 2, 3],
    );
    expect(
      await AiProvider(
        'http://127.0.0.1:${server.port}',
        'checkpoint',
        '',
      ).image('variant', webUi: true, reference: Uint8List.fromList([1, 2, 3])),
      [1, 2, 3],
    );
    expect(seen, [
      '/v1/chat/completions',
      '/v1/images/generations',
      '/sdapi/v1/txt2img',
      '/sdapi/v1/img2img',
    ]);
  });
  test('reject remote insecure endpoint', () {
    expect(
      () => AiProvider('http://example.com/v1', 'model', '').endpoint('chat/completions'),
      throwsException,
    );
  });
}
