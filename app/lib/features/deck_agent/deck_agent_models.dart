// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import '../../mpc/mpc_remote_models.dart';
import '../../mpc/mpc_remote_stub.dart'
    if (dart.library.io) '../../mpc/mpc_remote_projects.dart'
    as remote_mpc;
import '../../remote/commander/commander_controller.dart';

enum DeckActionKind {
  openFolder,
  searchFiles,
  playPreview,
  switchWorkspace,
  switchDevice,
  refresh,
  createFolder,
  moveFiles,
  copyFiles,
  renameFile,
  deleteFiles,
  uploadToMpc,
  downloadToLocal,
  transferBetweenDevices,
  processWav,
  separateStems,
}

extension DeckActionKindX on DeckActionKind {
  bool get isMutating => switch (this) {
    DeckActionKind.openFolder ||
    DeckActionKind.searchFiles ||
    DeckActionKind.playPreview ||
    DeckActionKind.switchWorkspace ||
    DeckActionKind.switchDevice ||
    DeckActionKind.refresh => false,
    DeckActionKind.createFolder ||
    DeckActionKind.moveFiles ||
    DeckActionKind.copyFiles ||
    DeckActionKind.renameFile ||
    DeckActionKind.deleteFiles ||
    DeckActionKind.uploadToMpc ||
    DeckActionKind.downloadToLocal ||
    DeckActionKind.transferBetweenDevices ||
    DeckActionKind.processWav ||
    DeckActionKind.separateStems => true,
  };

  bool get isDestructive => this == DeckActionKind.deleteFiles;

  String get label => switch (this) {
    DeckActionKind.openFolder => 'Open folder',
    DeckActionKind.searchFiles => 'Search files',
    DeckActionKind.playPreview => 'Preview audio',
    DeckActionKind.switchWorkspace => 'Switch workspace',
    DeckActionKind.switchDevice => 'Switch MPC device',
    DeckActionKind.refresh => 'Refresh',
    DeckActionKind.createFolder => 'Create folder',
    DeckActionKind.moveFiles => 'Move files',
    DeckActionKind.copyFiles => 'Copy files',
    DeckActionKind.renameFile => 'Rename',
    DeckActionKind.deleteFiles => 'Delete files',
    DeckActionKind.uploadToMpc => 'Upload to MPC',
    DeckActionKind.downloadToLocal => 'Download to device',
    DeckActionKind.transferBetweenDevices => 'Transfer between MPCs',
    DeckActionKind.processWav => 'Process WAV',
    DeckActionKind.separateStems => 'Separate Stems',
  };

  static DeckActionKind? fromWire(String? raw) {
    if (raw == null) return null;
    final normalized = raw.trim().replaceAll('_', '').replaceAll('-', '').toLowerCase();
    for (final kind in DeckActionKind.values) {
      if (kind.name.toLowerCase() == normalized) return kind;
    }
    return null;
  }
}

class DeckActionStep {
  const DeckActionStep({
    required this.kind,
    required this.summary,
    this.endpoint,
    this.targetEndpoint,
    this.sourcePaths = const [],
    this.destinationDir,
    this.newName,
    this.query,
    this.extension,
    this.includeProjectData = true,
    this.move = false,
    this.workspace,
    this.normalizeDb,
    this.bpm,
    this.autoDetectBpm = false,
    this.rootNote,
    this.autoDetectKey = false,
    this.reverse = false,
    this.stems = const [],
    this.createSubfolder = true,
  });

  final DeckActionKind kind;
  final String summary;
  final String? endpoint;
  final String? targetEndpoint;
  final List<String> sourcePaths;
  final String? destinationDir;
  final String? newName;
  final String? query;
  final String? extension;
  final bool includeProjectData;
  final bool move;
  final String? workspace;
  final double? normalizeDb;
  final double? bpm;
  final bool autoDetectBpm;
  final String? rootNote;
  final bool autoDetectKey;
  final bool reverse;
  final List<String> stems;
  final bool createSubfolder;

  bool get requiresConfirmation => kind.isMutating;
}

class DeckAgentPlan {
  const DeckAgentPlan({
    required this.reply,
    this.steps = const [],
    this.warnings = const [],
  });

  final String reply;
  final List<DeckActionStep> steps;
  final List<String> warnings;

  bool get requiresConfirmation => steps.any((s) => s.requiresConfirmation);
  bool get hasDestructive => steps.any((s) => s.kind.isDestructive);
  bool get isEmpty => steps.isEmpty;
}

enum DeckPlanStatus { pending, running, applied, cancelled, failed }

class DeckAgentMessage {
  DeckAgentMessage({
    required this.id,
    required this.isUser,
    required this.text,
    this.plan,
    this.status = DeckPlanStatus.pending,
    this.statusDetail,
    this.reconTrace = const [],
  });

  final String id;
  final bool isUser;
  final String text;
  final DeckAgentPlan? plan;
  DeckPlanStatus status;
  String? statusDetail;
  final List<String> reconTrace;

  /// Steps of [plan] that have run, so that a retry continues after them.
  int completedSteps = 0;
}

class DeckDeviceInfo {
  const DeckDeviceInfo({
    required this.endpoint,
    required this.title,
    required this.connected,
    this.drives = const [],
  });

  final String endpoint;
  final String title;
  final bool connected;
  final List<String> drives;

  DeckDeviceInfo copyWith({List<String>? drives}) => DeckDeviceInfo(
    endpoint: endpoint,
    title: title,
    connected: connected,
    drives: drives ?? this.drives,
  );
}

class DeckAgentContextSnapshot {
  const DeckAgentContextSnapshot({
    required this.activeWorkspace,
    this.activeEndpoint,
    this.activeDeviceTitle,
    this.devices = const [],
    this.mpcDir,
    this.mpcRoot,
    this.mpcEntries = const [],
    this.mpcSelected = const {},
    this.localDir,
    this.localEntries = const [],
    this.localSelected = const {},
  });

  static const int _maxPromptEntries = 120;

  final String activeWorkspace;
  final String? activeEndpoint;
  final String? activeDeviceTitle;
  final List<DeckDeviceInfo> devices;
  final String? mpcDir;
  final String? mpcRoot;
  final List<MpcFileEntry> mpcEntries;
  final Set<String> mpcSelected;
  final String? localDir;
  final List<MpcFileEntry> localEntries;
  final Set<String> localSelected;

  static Map<String, dynamic> _encodeEntry(MpcFileEntry entry) => {
    'name': entry.name,
    'path': entry.remotePath,
    'dir': entry.isDirectory,
    if (!entry.isDirectory) 'bytes': entry.sizeBytes,
  };

  static Map<String, dynamic> _encodePane({
    required String? dir,
    String? root,
    required List<MpcFileEntry> entries,
    required Set<String> selected,
  }) {
    final capped = entries.length > _maxPromptEntries
        ? entries.sublist(0, _maxPromptEntries)
        : entries;
    return {
      if (dir != null) 'dir': dir,
      if (root != null) 'root': root,
      'entryCount': entries.length,
      if (entries.length > _maxPromptEntries) 'truncated': entries.length - _maxPromptEntries,
      'entries': [for (final e in capped) _encodeEntry(e)],
      if (selected.isNotEmpty) 'selected': selected.toList(growable: false),
    };
  }

  Map<String, dynamic> toPromptJson() => {
    'activeWorkspace': activeWorkspace,
    if (activeEndpoint != null) 'activeEndpoint': activeEndpoint,
    if (activeDeviceTitle != null) 'activeDeviceTitle': activeDeviceTitle,
    'devices': [
      for (final d in devices)
        {
          'endpoint': d.endpoint,
          'title': d.title,
          'connected': d.connected,
          if (d.drives.isNotEmpty) 'drives': d.drives,
        },
    ],
    if (mpcDir != null || mpcEntries.isNotEmpty)
      'mpcPane': _encodePane(
        dir: mpcDir,
        root: mpcRoot,
        entries: mpcEntries,
        selected: mpcSelected,
      ),
    if (localDir != null || localEntries.isNotEmpty)
      'localPane': _encodePane(
        dir: localDir,
        entries: localEntries,
        selected: localSelected,
      ),
  };
}

class DeckAgentRegistry {
  CommanderController? activeCommander;
  String Function()? getActiveWorkspace;
  String? Function()? getActiveEndpoint;
  String? Function()? getActiveDeviceTitle;
  List<DeckDeviceInfo> Function()? getDevices;
  void Function(String workspace)? onSwitchWorkspace;
  Future<bool> Function(String endpoint)? onSwitchDevice;

  Future<DeckAgentContextSnapshot> captureContext() async {
    final workspace = getActiveWorkspace?.call() ?? 'devices';
    final commander = activeCommander != null && !activeCommander!.isDisposed
        ? activeCommander
        : null;
    final activeEndpoint = getActiveEndpoint?.call() ?? commander?.endpoint;
    final activeDeviceTitle = getActiveDeviceTitle?.call() ?? commander?.deviceTitle;
    final rawDevices = getDevices?.call() ?? const <DeckDeviceInfo>[];

    List<String> activeDrives = const [];
    if (commander != null && commander.drives.isNotEmpty) {
      activeDrives = [for (final d in commander.drives) '${d.label} (${d.path})'];
    } else if (activeEndpoint != null && remote_mpc.remoteMpcSupported) {
      try {
        final fetched = await remote_mpc.listMpcDrives(activeEndpoint);
        activeDrives = [for (final d in fetched) '${d.label} (${d.path})'];
      } catch (_) {
        // Context capture is best-effort and must not fail when an MPC is unreachable.
      }
    }

    final devices = <DeckDeviceInfo>[
      for (final d in rawDevices)
        if (activeEndpoint != null &&
            d.endpoint.toLowerCase() == activeEndpoint.toLowerCase() &&
            d.drives.isEmpty &&
            activeDrives.isNotEmpty)
          d.copyWith(drives: activeDrives)
        else
          d,
    ];

    return DeckAgentContextSnapshot(
      activeWorkspace: workspace,
      activeEndpoint: activeEndpoint,
      activeDeviceTitle: activeDeviceTitle,
      devices: devices,
      mpcDir: commander?.mpc.dir,
      mpcRoot: commander?.mpc.root,
      mpcEntries: commander != null ? List<MpcFileEntry>.of(commander.mpc.entries) : const [],
      mpcSelected: commander != null ? Set<String>.of(commander.mpc.selected) : const {},
      localDir: commander?.local.dir,
      localEntries: commander != null ? List<MpcFileEntry>.of(commander.local.entries) : const [],
      localSelected: commander != null ? Set<String>.of(commander.local.selected) : const {},
    );
  }
}

final deckAgentRegistry = DeckAgentRegistry();
