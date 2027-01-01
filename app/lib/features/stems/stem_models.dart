// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

/// Individual audio stems produced by 4-stem source separation.
enum StemTrack { vocals, drums, bass, other }

extension StemTrackInfo on StemTrack {
  String get label => switch (this) {
    StemTrack.vocals => 'Vocals',
    StemTrack.drums => 'Drums',
    StemTrack.bass => 'Bass',
    StemTrack.other => 'Other',
  };

  String get demucsName => switch (this) {
    StemTrack.vocals => 'vocals',
    StemTrack.drums => 'drums',
    StemTrack.bass => 'bass',
    StemTrack.other => 'other',
  };

  String get fileSuffix => switch (this) {
    StemTrack.vocals => '_Vocals',
    StemTrack.drums => '_Drums',
    StemTrack.bass => '_Bass',
    StemTrack.other => '_Other',
  };
}

/// Separation quality preset controlling which Demucs model is used.
enum StemQuality { fast, high }

extension StemQualityInfo on StemQuality {
  String get label => switch (this) {
    StemQuality.fast => 'Standard (htdemucs)',
    StemQuality.high => 'High (htdemucs_ft)',
  };

  String get modelName => switch (this) {
    StemQuality.fast => 'htdemucs',
    StemQuality.high => 'htdemucs_ft',
  };
}

/// Availability and diagnostic metadata for the local stem separation engine.
class StemEngineStatus {
  const StemEngineStatus({
    required this.available,
    required this.engineName,
    required this.detail,
    this.installHint,
  });

  final bool available;
  final String engineName;
  final String detail;
  final String? installHint;
}

/// Result of a completed stem separation run (either on an MPC or locally).
class StemSeparationResult {
  const StemSeparationResult({
    required this.stemPaths,
    required this.destinationDir,
    required this.durationMs,
  });

  /// Remote paths on MPC or local filesystem paths for each generated stem.
  final Map<StemTrack, String> stemPaths;
  final String destinationDir;
  final int durationMs;
}
