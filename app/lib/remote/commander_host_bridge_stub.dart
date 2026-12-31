// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import '../mpc/mpc_remote_models.dart';

class CommanderAudioState {
  const CommanderAudioState({
    this.playing = false,
    this.positionMs = 0,
    this.durationMs = 0,
    this.filePath,
  });

  final bool playing;
  final int positionMs;
  final int durationMs;
  final String? filePath;
}

class CommanderHostBridge {
  CommanderHostBridge();

  bool get audioPreviewSupported => false;
  bool get canOpenWithApps => false;

  Future<List<MpcEditorApp>> listAudioEditors() async => const [];
  Future<MpcEditorApp?> chooseApplication() async => null;
  Future<bool> openFileWithApp(String filePath, {String? appPath}) async => false;
  Future<void> revealInFinder(String filePath) async {}
  Future<int> audioPlay(String filePath) async => 0;
  Future<void> audioPause() async {}
  Future<void> audioResume() async {}
  Future<void> audioStop() async {}
  Future<void> audioSeek(int positionMs) async {}
  Future<CommanderAudioState> audioState() async => const CommanderAudioState();
}

final CommanderHostBridge commanderBridge = CommanderHostBridge();
