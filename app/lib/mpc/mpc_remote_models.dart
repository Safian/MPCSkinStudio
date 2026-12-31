// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

class DiscoveredMpc {
  const DiscoveredMpc({
    required this.host,
    this.port = 22,
    this.hostname,
    this.banner,
    this.modelGuess,
    this.likelyMpc = false,
  });

  final String host;
  final int port;
  final String? hostname;
  final String? banner;
  final String? modelGuess;
  final bool likelyMpc;

  String get endpoint => '${host.toLowerCase()}:$port';

  String get displayTitle {
    final model = modelGuess?.trim();
    if (model != null && model.isNotEmpty) return model;
    final name = hostname?.trim();
    if (name != null && name.isNotEmpty) {
      return name.replaceFirst(RegExp(r'\.local\.?$', caseSensitive: false), '');
    }
    return host;
  }
}

class MpcDrive {
  const MpcDrive({
    required this.path,
    required this.label,
    this.totalBytes,
    this.freeBytes,
    this.fsType,
  });

  final String path;
  final String label;
  final int? totalBytes;
  final int? freeBytes;
  final String? fsType;
}

enum MpcTransportMode { unknown, sftp, sshFallback }

class MpcTransferProgress {
  const MpcTransferProgress({
    required this.bytesDone,
    required this.bytesTotal,
    required this.filesDone,
    required this.filesTotal,
    required this.currentName,
    required this.bytesPerSecond,
  });

  final int bytesDone;
  final int bytesTotal;
  final int filesDone;
  final int filesTotal;
  final String currentName;
  final double bytesPerSecond;

  double? get fraction => bytesTotal > 0 ? (bytesDone / bytesTotal).clamp(0.0, 1.0) : null;
}

class MpcEditorApp {
  const MpcEditorApp({
    required this.name,
    this.path,
    this.subtitle,
    this.isDefault = false,
    this.isAkaiMpc = false,
    this.isBuiltInTrimmer = false,
  });

  final String name;

  /// `null` means the system default application for the file type.
  final String? path;
  final String? subtitle;
  final bool isDefault;
  final bool isAkaiMpc;
  final bool isBuiltInTrimmer;
}

enum MpcEditSessionStatus {
  downloading,
  watching,
  uploading,
  synced,
  modifiedPending,
  conflict,
  offlinePending,
  error,
}

class MpcFileEntry {
  const MpcFileEntry({
    required this.name,
    required this.remotePath,
    required this.isDirectory,
    required this.sizeBytes,
    required this.modifiedEpochSec,
  });

  final String name;
  final String remotePath;
  final bool isDirectory;
  final int sizeBytes;
  final int modifiedEpochSec;
}

class MpcRemoteProject {
  const MpcRemoteProject({
    required this.name,
    required this.xpjPath,
    required this.dataDirPath,
    required this.driveLabel,
    required this.wavCount,
  });

  final String name;
  final String xpjPath;
  final String dataDirPath;
  final String driveLabel;
  final int wavCount;
}

class MpcRemoteSample {
  const MpcRemoteSample({
    required this.name,
    required this.relativePath,
    required this.remotePath,
    required this.sizeBytes,
    required this.modifiedEpochSec,
  });

  final String name;
  final String relativePath;
  final String remotePath;
  final int sizeBytes;
  final int modifiedEpochSec;
}

enum BatchItemStatus { pending, running, done, skipped, error }

class BatchItemOutcome {
  const BatchItemOutcome({
    required this.sample,
    required this.status,
    required this.message,
  });

  final MpcRemoteSample sample;
  final BatchItemStatus status;
  final String message;
}

class BatchRunProgress {
  const BatchRunProgress({
    required this.total,
    required this.completed,
    required this.succeeded,
    required this.skipped,
    required this.failed,
    required this.currentFile,
    required this.outcomes,
    this.cancelled = false,
  });

  final int total;
  final int completed;
  final int succeeded;
  final int skipped;
  final int failed;
  final String? currentFile;
  final Map<String, BatchItemOutcome> outcomes;
  final bool cancelled;

  double get fraction => total > 0 ? completed / total : 0.0;
}

class BatchCancelToken {
  bool _cancelled = false;

  bool get isCancelled => _cancelled;

  void cancel() {
    _cancelled = true;
  }
}

class MpcTransferCancelled implements Exception {
  const MpcTransferCancelled();
  @override
  String toString() => 'Transfer cancelled.';
}
