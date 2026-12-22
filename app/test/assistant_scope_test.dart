// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/ai_provider.dart';
import 'package:synthyboy_skin_studio/assistant_scope.dart';
import 'package:synthyboy_skin_studio/issue_report.dart';

void main() {
  test('unclassified or declined replies do not reach the draft or chat', () {
    expect(studioAssistantBody('Unrelated text'), isNull);
    expect(studioAssistantBody('STUDIO_OUT_OF_SCOPE\nUnexpected body'), isNull);
    expect(studioAssistantBody('STUDIO_IN_SCOPE'), isNull);
    expect(studioAssistantBody('STUDIO_IN_SCOPE\r\n{"batches":[]}'), '{"batches":[]}');
  });

  test('only official chat destinations are used', () {
    expect(onlineAssistant(CloudAi.claude)?.host, 'claude.ai');
    expect(onlineAssistant(CloudAi.gemini)?.host, 'gemini.google.com');
    expect(onlineAssistant(CloudAi.openai)?.host, 'chatgpt.com');
    expect(onlineAssistant(null), isNull);
  });

  test('GitHub issue data is encoded into the fixed repository form', () {
    final url = skinStudioIssueUrl('Broken slider & title=other', 'Steps?\n#text');
    expect(url.host, 'github.com');
    expect(url.path, '/Safian/MPCSkinStudio/issues/new');
    expect(url.queryParameters, {'title': 'Broken slider & title=other', 'body': 'Steps?\n#text'});
  });
}
