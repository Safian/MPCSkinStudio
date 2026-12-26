// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/ai_connection.dart';
import 'package:synthyboy_skin_studio/ai_provider.dart';
import 'package:synthyboy_skin_studio/ai_settings.dart';
import 'package:synthyboy_skin_studio/platform/ai_http.dart';
import 'package:synthyboy_skin_studio/tool_bridge.dart';

void main() {
  test('AI connection is enabled on web and desktop', () {
    expect(supportsAiConnection, isTrue);
  });

  test('AiProvider headers, chatRequest, decodeChat, geminiImageRequest, and cancel work', () async {
    final openai = CloudAi.openai.text('oa-key');
    final gemini = CloudAi.gemini.text('g-key');
    final claude = CloudAi.claude.text('c-key');
    final geminiImage = CloudAi.gemini.image('gi-key');

    expect(openai.headers, {'authorization': 'Bearer oa-key'});
    expect(gemini.headers, {'authorization': 'Bearer g-key'});
    expect(claude.headers, {'x-api-key': 'c-key', 'anthropic-version': claudeApiVersion});
    expect(geminiImage.headers, {'x-goog-api-key': 'gi-key'});

    final messages = [
      {'role': 'system', 'content': 'system prompt'},
      {'role': 'user', 'content': 'user prompt'},
    ];
    final openAiReq = openai.chatRequest(messages, 512);
    expect(openAiReq.$1, 'chat/completions');
    expect(openAiReq.$2['max_completion_tokens'], 512);
    expect(openAiReq.$2['reasoning_effort'], 'none');

    final claudeReq = claude.chatRequest(messages, 512);
    expect(claudeReq.$1, 'messages');
    expect(claudeReq.$2['system'], 'system prompt');
    expect(claudeReq.$2['messages'], [messages.last]);
    expect(claudeReq.$2['max_tokens'], 512);

    expect(
      openai.decodeChat({
        'choices': [
          {
            'message': {'content': 'ok'},
          },
        ],
        'usage': {'total_tokens': 5},
      }),
      {
        'text': 'ok',
        'usage': {'total_tokens': 5},
      },
    );
    expect(
      claude.decodeChat({
        'content': [
          {'type': 'text', 'text': 'hello'},
        ],
        'usage': {'output_tokens': 1},
      })['text'],
      'hello',
    );
    expect(
      () => openai.decodeChat({
        'choices': [
          {
            'message': {'content': ''},
            'finish_reason': 'stop',
          },
        ],
      }),
      throwsA(isA<AiEmptyTextException>().having((e) => e.retryable, 'retryable', isTrue)),
    );

    final imagePayload = geminiImage.geminiImageRequest('pad texture', Uint8List.fromList([4, 5]));
    expect(imagePayload['contents'][0]['parts'][0]['text'], 'pad texture');
    expect(imagePayload['contents'][0]['parts'][1]['inlineData']['data'], 'BAU=');

    final budget = AiBudget();
    final provider = CloudAi.openai.text('oa-key', budget: budget)..cancel();
    await expectLater(
      provider.chat(messages),
      throwsA(isA<BridgeException>().having((e) => e.message, 'message', 'Cancelled')),
    );
    expect(budget.requests, 0);
  });

  test('AiHttpCancel invokes registered callbacks once and tracks cancelled state', () {
    final cancel = AiHttpCancel();
    var calls = 0;
    void onCancel() => calls++;

    expect(cancel.isCancelled, isFalse);
    cancel.onCancel(onCancel);
    cancel.cancel();
    cancel.cancel();
    expect(cancel.isCancelled, isTrue);
    expect(calls, 1);

    cancel.onCancel(onCancel);
    expect(calls, 2);
  });

  test('AiBudget reservation limits are enforced', () {
    final budget = AiBudget()
      ..configureLimits({
        'allowlist': ['gpt-6.1-terra', 'gpt-image-2.6-flare'],
        'maxRequests': 2,
        'maxOutputTokens': 100,
        'maxImages': 1,
      });

    expect(() => budget.reserve('other-model', tokens: 10), throwsA(isA<BridgeException>()));
    budget.reserve('gpt-6.1-terra', tokens: 60);
    expect(() => budget.reserve('gpt-6.1-terra', tokens: 50), throwsA(isA<BridgeException>()));
    budget.reserve('gpt-image-2.6-flare', image: true);
    expect(() => budget.reserve('gpt-image-2.6-flare', image: true), throwsA(isA<BridgeException>()));
    expect(() => budget.reserve('gpt-6.1-terra', tokens: 10), throwsA(isA<BridgeException>()));
    expect(budget.requests, 2);
    expect(budget.outputTokens, 60);
    expect(budget.images, 1);
  });
}
