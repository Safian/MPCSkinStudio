// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter/foundation.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:tuiskindeck/ai_connection.dart';
import 'package:tuiskindeck/ai_provider.dart';

void main() {
  test('Automatic with a saved key sends Deck Agent requests to that provider', () {
    debugDefaultTargetPlatformOverride = TargetPlatform.iOS;
    addTearDown(() => debugDefaultTargetPlatformOverride = null);
    const keys = {'cloudKeys': <String, dynamic>{'gemini': 'key'}};
    expect(deckAgentDestination({...keys, 'agentDefault': 'automatic'}), CloudAi.gemini.label);
    expect(deckAgentDestination({...keys, 'agentDefault': 'apple'}), isNull);
    expect(deckAgentDestination({'agentDefault': 'automatic'}), isNull);
  });
}
