// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Connects the scene agent to the configured AI provider and the renderer.
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/services.dart' show rootBundle;

import '../agent_team.dart';
import '../ai_provider.dart';
import '../core/scene/scene.dart';
import '../core/scene/scene_agent.dart';
import 'scene_renderer.dart';

/// [designer] is already routed for design work (StudioRole.designer), so that cancelling it cancels the
/// agent's requests. Its budget applies unchanged.
Future<SceneAgent> sceneAgent(AiProvider designer) async {
  return SceneAgent(
    schema: await rootBundle.loadString('assets/scene/scene.schema.json'),
    example: await rootBundle.loadString('assets/scene/fieldhand7.scene.json'),
    model: (messages, maxTokens) async =>
        (await designer.chat(messages, maxTokens: maxTokens))['text'] as String,
    // Local endpoints may not take pictures, so they get text only.
    imageMessage: designer.protocol == AiProtocol.compatible
        ? null
        : (text, png) => visualMessage(designer.protocol, text, [png]),
    render: scenePreviewPng,
  );
}

/// The first page with preview values, as PNG.
Future<Uint8List> scenePreviewPng(Scene scene) async {
  final image = await composePreview(scene, await renderScene(scene));
  final data = await image.toByteData(format: ui.ImageByteFormat.png);
  image.dispose();
  return data!.buffer.asUint8List(data.offsetInBytes, data.lengthInBytes);
}
