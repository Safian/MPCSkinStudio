// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/rendering.dart';
import 'package:flutter/widgets.dart';

import 'ai_provider.dart';
import 'tool_bridge.dart';

enum StudioRole {
  designer('Designer', 'high'),
  architect('Architect', 'high'),
  developer('Developer', 'medium'),
  reviewer('Reviewer', 'high'),
  quick('Quick edit', 'low');

  const StudioRole(this.label, this.effort);
  final String label, effort;

  AiProvider? route(AiProvider? provider) {
    if (provider == null || provider.protocol == AiProtocol.compatible) return provider;
    final advanced = effort == 'high';
    final preferred = switch (provider.protocol) {
      AiProtocol.claude when advanced => 'claude-sonnet-5-5',
      AiProtocol.openai when advanced && this != reviewer => 'gpt-6.3-astra',
      AiProtocol.geminiText when advanced => 'gemini-4-neon',
      AiProtocol.cli when advanced && provider.base == 'antigravity' => 'gemini-4-neon',
      AiProtocol.cli when advanced && provider.base == 'claudeCode' => 'claude-sonnet-5-5',
      _ => provider.model,
    };
    final allowed = provider.budget?.allowedModels;
    final model = allowed == null || allowed.isEmpty || allowed.contains(preferred)
        ? preferred
        : provider.model;
    return AiProvider(
      provider.base,
      model,
      provider.key,
      protocol: provider.protocol,
      budget: provider.budget,
      effort: effort,
    );
  }
}

bool needsDesignTeam(String input) => RegExp(
  r'design|redesign|restyle|makeover|áttervez|tervez|dizájn|arculat|teljes (skin|képernyő)|egységes|full (screen|skin)|new look',
  caseSensitive: false,
).hasMatch(input);
bool finishRequest(String input) =>
    RegExp(r'pot[ií]|knob|dial|gomb|button|keret|frame', caseSensitive: false).hasMatch(input) &&
    RegExp(
      r'skin|projekt|project|összes|minden|egész|egységes|across',
      caseSensitive: false,
    ).hasMatch(input);

const controlReadability =
    'Keep small captions and inactive dial arcs distinct from the panel. '
    'Separate button rims from fills, make selected states unmistakable and '
    'align corner radii across adjoining panels.';

const finishContract =
    '''Return one JSON object. Use "kind":"controlFinish" for the shared Studio controls.
Include "text" describing the materials in the user's language. Include six opaque six-digit RGB hex strings:
"dial", "edge" (metal rim), "accent" (bright LEDs), "button" (dark), "panel" (dark), "ink" (bright labels).
$controlReadability
Add "cut" (turned, brushed or satin) and integer "flutes" from 16 to 72. No files or changes to geometry.''';

const localActions = '''Return JSON only after the scope line. For direct edits use
{"kind":"add","mode":"edit","text":"description","elements":[{"widget":"label-text","label":"Label","rect":[20,20,140,36]}]}.
Widgets: label-text, knob-generic, slider-generic, button-toggle, envelope-adsr. Omit unknown parameter IDs.
For explanations use {"kind":"say","text":"answer"}. For existing project-wide dial/button styling:
$finishContract''';

// Only the live editor owns a capture boundary. Exclude shell, chat,
// selections and device photo overlays, including in expanded chat.
final _boards = Expando<GlobalKey>();
GlobalKey reviewBoard(Object doc) => _boards[doc] ??= GlobalKey();

class BoardShot {
  BoardShot(this.png, this.metrics);
  final Uint8List png;
  final String metrics;
  static Future<BoardShot> capture(Object doc) async {
    await WidgetsBinding.instance.endOfFrame;
    final board = reviewBoard(doc).currentContext?.findRenderObject();
    if (board is! RenderRepaintBoundary ||
        !board.attached ||
        !board.hasSize ||
        board.size.isEmpty) {
      throw const BridgeException('Open the canvas to review it.');
    }
    final image = await board.toImage(pixelRatio: (1280 / board.size.width).clamp(0.1, 10.0));
    try {
      final bytes = await image.toByteData(format: ui.ImageByteFormat.rawRgba);
      final png = await image.toByteData(format: ui.ImageByteFormat.png);
      if (bytes == null || png == null) throw const BridgeException('Canvas capture failed.');
      final hist = List.filled(256, 0);
      var warm = 0;
      for (int i = 0; i < bytes.lengthInBytes; i += 4) {
        final r = bytes.getUint8(i), g = bytes.getUint8(i + 1), b = bytes.getUint8(i + 2);
        hist[(r * 54 + g * 183 + b * 19) >> 8]++;
        if (r > b + 15 && r > g) warm++;
      }
      final total = image.width * image.height;
      int percentile(double p) {
        int sum = 0;
        for (var i = 0; i < 256; i++) {
          sum += hist[i];
          if (sum >= total * p) return i;
        }
        return 255;
      }

      return BoardShot(
        Uint8List.sublistView(png),
        '${image.width}x${image.height}, luma 0..255 p05/50/99: ${percentile(.05)}/${percentile(.5)}/${percentile(.99)}, warm pixels ${(warm * 100 / total).round()}%',
      );
    } finally {
      image.dispose();
    }
  }
}

Json visualMessage(AiProtocol protocol, String text, List<Uint8List> images) => {
  'role': 'user',
  'content': [
    {'type': 'text', 'text': text},
    for (final png in images)
      if (protocol == AiProtocol.claude)
        {
          'type': 'image',
          'source': {'type': 'base64', 'media_type': 'image/png', 'data': base64Encode(png)},
        }
      else
        {
          'type': 'image_url',
          'image_url': {'url': 'data:image/png;base64,${base64Encode(png)}'},
        },
  ],
};
