// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import '../../core/lossless_json.dart' show CoreError;
import '../../mpc/mpc_remote_models.dart';
import 'stem_models.dart';

Future<StemEngineStatus> checkStemEngine() async => const StemEngineStatus(
  available: false,
  engineName: 'Unavailable on Web',
  detail: 'Audio stem separation requires the desktop app with Demucs installed.',
  installHint: null,
);

Future<StemSeparationResult> separateMpcAudioToStems({
  required String endpoint,
  required MpcFileEntry entry,
  Set<StemTrack> selectedStems = const {
    StemTrack.vocals,
    StemTrack.drums,
    StemTrack.bass,
    StemTrack.other,
  },
  StemQuality quality = StemQuality.fast,
  bool createSubfolder = true,
  void Function(String status, double? progress)? onProgress,
  BatchCancelToken? cancelToken,
}) async {
  throw const CoreError('Stem separation is not available on Web.');
}

Future<StemSeparationResult> separateLocalAudioToStems({
  required String localFilePath,
  Set<StemTrack> selectedStems = const {
    StemTrack.vocals,
    StemTrack.drums,
    StemTrack.bass,
    StemTrack.other,
  },
  StemQuality quality = StemQuality.fast,
  bool createSubfolder = true,
  void Function(String status, double? progress)? onProgress,
  BatchCancelToken? cancelToken,
}) async {
  throw const CoreError('Stem separation is not available on Web.');
}
