// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import '../../core/lossless_json.dart' show CoreError;
import '../../core/wav_processor.dart';
import '../../mpc/mpc_remote_models.dart';
import '../../mpc/mpc_remote_stub.dart'
    if (dart.library.io) '../../mpc/mpc_remote_projects.dart'
    as remote_mpc;
import '../../remote/commander/commander_controller.dart';
import '../../remote/mpc_edit_sessions.dart' show isMpcAudioFile;
import '../stems/stem_separator.dart';
import 'deck_agent_models.dart';
import 'deck_cross_transfer_stub.dart'
    if (dart.library.io) 'deck_cross_transfer_io.dart'
    as cross_transfer;
import 'deck_local_paths_stub.dart' if (dart.library.io) 'deck_local_paths_io.dart';

class DeckAgentExecutor {
  /// Runs the steps from [startAt] on. [onStepDone] reports how many steps of the plan are done,
  /// so a retry does not repeat them: reversing a sample twice would undo it.
  Future<List<String>> executePlan(
    DeckAgentPlan plan, {
    int startAt = 0,
    void Function(int completed)? onStepDone,
    void Function(String status)? onStatus,
  }) async {
    final results = <String>[];
    for (var i = startAt; i < plan.steps.length; i++) {
      final step = plan.steps[i];
      onStatus?.call('Step ${i + 1}/${plan.steps.length}: ${step.summary}');
      final outcome = await _executeStep(step, onStatus: onStatus);
      results.add(outcome);
      onStepDone?.call(i + 1);
    }
    return results;
  }

  Future<String> _executeStep(
    DeckActionStep step, {
    void Function(String status)? onStatus,
  }) async {
    switch (step.kind) {
      case DeckActionKind.switchWorkspace:
        final ws = step.workspace;
        if (ws == null || ws.isEmpty) {
          throw const CoreError('Missing workspace name.');
        }
        final switcher = deckAgentRegistry.onSwitchWorkspace;
        if (switcher == null) {
          throw const CoreError('Workspace switching is not available right now.');
        }
        switcher(ws);
        return 'Switched workspace to $ws.';

      case DeckActionKind.switchDevice:
        final endpoint = step.endpoint;
        if (endpoint == null || endpoint.isEmpty) {
          throw const CoreError('Missing target MPC endpoint.');
        }
        final switcher = deckAgentRegistry.onSwitchDevice;
        if (switcher == null) {
          throw const CoreError('Device switching is not available right now.');
        }
        final ok = await switcher(endpoint);
        if (!ok) {
          throw CoreError('Could not switch to MPC $endpoint.');
        }
        return 'Switched active MPC to $endpoint.';

      case DeckActionKind.openFolder:
        await _ensureFilesWorkspace(step.endpoint);
        final commander = _requireCommander();
        final targetDir =
            step.destinationDir ?? (step.sourcePaths.isNotEmpty ? step.sourcePaths.first : null);
        if (targetDir == null || targetDir.isEmpty) {
          throw const CoreError('Missing folder path to open.');
        }
        final driveRoot = _matchingDriveRoot(commander, targetDir);
        await commander.openDir(commander.mpc, targetDir, root: driveRoot);
        return 'Opened $targetDir.';

      case DeckActionKind.searchFiles:
        await _ensureFilesWorkspace(step.endpoint);
        final commander = _requireCommander();
        final dir = step.destinationDir;
        if (dir != null && dir.isNotEmpty && commander.mpc.dir != dir) {
          await commander.openDir(
            commander.mpc,
            dir,
            root: _matchingDriveRoot(commander, dir),
          );
        }
        await commander.runRecursiveSearch(
          commander.mpc,
          step.query ?? '',
          extension: step.extension,
        );
        return 'Searched for ${step.query ?? step.extension ?? 'files'}.';

      case DeckActionKind.playPreview:
        await _ensureFilesWorkspace(step.endpoint);
        final commander = _requireCommander();
        if (step.sourcePaths.isEmpty) {
          throw const CoreError('Missing audio file path to preview.');
        }
        final targetPath = step.sourcePaths.first;
        final resolved = await _findPreviewEntry(commander, targetPath, step.endpoint);
        await commander.previewEntry(resolved.entry, fromMpc: resolved.fromMpc);
        return 'Previewing ${resolved.entry.name}.';

      case DeckActionKind.refresh:
        final commander = _activeCommander();
        if (commander == null) {
          return 'No active file browser to refresh.';
        }
        await commander.refresh(commander.mpc);
        if (commander.local.dir != null) {
          await commander.refresh(commander.local);
        }
        return 'Refreshed file browser.';

      case DeckActionKind.createFolder:
        final endpoint = _requireEndpoint(step.endpoint);
        final parentDir = step.destinationDir ?? _activeCommanderFor(endpoint)?.mpc.dir;
        final name = step.newName;
        if (parentDir == null || parentDir.isEmpty || name == null || name.isEmpty) {
          throw const CoreError('Missing parent folder or new folder name.');
        }
        await remote_mpc.createMpcDirectory(endpoint, parentDir, name);
        await _refreshMpcIfMatching(endpoint);
        return 'Created folder "$name" in $parentDir.';

      case DeckActionKind.moveFiles:
        final endpoint = _requireEndpoint(step.endpoint);
        final dest = step.destinationDir;
        if (dest == null || dest.isEmpty || step.sourcePaths.isEmpty) {
          throw const CoreError('Missing source paths or destination folder for move.');
        }
        final entries = await _resolveMpcEntries(endpoint, step.sourcePaths);
        await remote_mpc.moveMpcEntries(
          endpoint,
          entries,
          dest,
          includeProjectData: step.includeProjectData,
        );
        await _refreshMpcIfMatching(endpoint);
        return 'Moved ${entries.length} item(s) to $dest.';

      case DeckActionKind.copyFiles:
        final endpoint = _requireEndpoint(step.endpoint);
        final dest = step.destinationDir;
        if (dest == null || dest.isEmpty || step.sourcePaths.isEmpty) {
          throw const CoreError('Missing source paths or destination folder for copy.');
        }
        final entries = await _resolveMpcEntries(endpoint, step.sourcePaths);
        await remote_mpc.copyMpcEntries(endpoint, entries, dest);
        await _refreshMpcIfMatching(endpoint);
        return 'Copied ${entries.length} item(s) to $dest.';

      case DeckActionKind.renameFile:
        final endpoint = _requireEndpoint(step.endpoint);
        final newName = step.newName;
        if (step.sourcePaths.isEmpty || newName == null || newName.isEmpty) {
          throw const CoreError('Missing source path or new name for rename.');
        }
        await remote_mpc.renameMpcEntry(
          endpoint,
          step.sourcePaths.first,
          newName,
          includeProjectData: step.includeProjectData,
        );
        await _refreshMpcIfMatching(endpoint);
        return 'Renamed to "$newName".';

      case DeckActionKind.deleteFiles:
        final endpoint = _requireEndpoint(step.endpoint);
        if (step.sourcePaths.isEmpty) {
          throw const CoreError('Missing source paths to delete.');
        }
        final entries = await _resolveMpcEntries(endpoint, step.sourcePaths);
        await remote_mpc.deleteMpcEntries(
          endpoint,
          entries,
          includeProjectData: step.includeProjectData,
        );
        await _refreshMpcIfMatching(endpoint);
        return 'Deleted ${entries.length} item(s).';

      case DeckActionKind.uploadToMpc:
        final endpoint = _requireEndpoint(step.endpoint);
        final dest = step.destinationDir ?? _activeCommanderFor(endpoint)?.mpc.dir;
        if (dest == null || dest.isEmpty || step.sourcePaths.isEmpty) {
          throw const CoreError('Missing local source paths or MPC destination folder.');
        }
        for (final path in step.sourcePaths) {
          await requireAgentLocalPath(path);
        }
        final count = await remote_mpc.uploadLocalPathsToMpc(
          endpoint: endpoint,
          targetDir: dest,
          localPaths: step.sourcePaths,
          checkSource: requireAgentLocalPath,
          onProgress: (p) => onStatus?.call(
            'Uploading (${p.filesDone}/${p.filesTotal}): ${p.currentName}',
          ),
        );
        await _refreshMpcIfMatching(endpoint);
        return 'Uploaded $count file(s) to $dest.';

      case DeckActionKind.downloadToLocal:
        final endpoint = _requireEndpoint(step.endpoint);
        final dest = step.destinationDir ?? _activeCommander()?.local.dir;
        if (dest == null || dest.isEmpty || step.sourcePaths.isEmpty) {
          throw const CoreError('Missing MPC source paths or local destination folder.');
        }
        await requireAgentLocalPath(dest);
        final entries = await _resolveMpcEntries(endpoint, step.sourcePaths);
        final count = await remote_mpc.downloadMpcEntriesToLocal(
          endpoint: endpoint,
          entries: entries,
          destinationDir: dest,
          checkTarget: (target) => requireInsideLocalFolder(dest, target),
          onProgress: (p) => onStatus?.call(
            'Downloading (${p.filesDone}/${p.filesTotal}): ${p.currentName}',
          ),
        );
        final commander = _activeCommander();
        if (commander != null && commander.local.dir != null) {
          await commander.refresh(commander.local);
        }
        return 'Downloaded $count file(s) to $dest.';

      case DeckActionKind.transferBetweenDevices:
        final sourceEndpoint = _requireEndpoint(step.endpoint);
        final targetEndpoint = step.targetEndpoint;
        final dest = step.destinationDir;
        if (targetEndpoint == null ||
            targetEndpoint.isEmpty ||
            dest == null ||
            dest.isEmpty ||
            step.sourcePaths.isEmpty) {
          throw const CoreError(
            'Missing source paths, target MPC endpoint, or destination folder.',
          );
        }
        final entries = await _resolveMpcEntries(sourceEndpoint, step.sourcePaths);
        final count = await cross_transfer.transferBetweenMpcDevices(
          sourceEndpoint: sourceEndpoint,
          targetEndpoint: targetEndpoint,
          entries: entries,
          destinationDir: dest,
          move: step.move,
          includeProjectData: step.includeProjectData,
          onStatus: onStatus,
        );
        await _refreshMpcIfMatching(sourceEndpoint);
        await _refreshMpcIfMatching(targetEndpoint);
        return '${step.move ? 'Moved' : 'Copied'} $count file(s) from $sourceEndpoint to '
            '$targetEndpoint:$dest.';

      case DeckActionKind.processWav:
        final endpoint = _requireEndpoint(step.endpoint);
        if (step.sourcePaths.isEmpty) {
          throw const CoreError('Missing WAV file paths to process.');
        }
        final ops = <SampleProcessOp>[];
        if (step.normalizeDb != null) {
          ops.add(NormalizeOp(targetDb: step.normalizeDb!.clamp(-48.0, 0.0).toDouble()));
        }
        if (step.reverse) {
          ops.add(const ReverseOp());
        }
        if (step.bpm != null) {
          ops.add(SetBpmOp(bpm: step.bpm!.clamp(20.0, 300.0).toDouble()));
        } else if (step.autoDetectBpm) {
          ops.add(const AutoDetectBpmOp());
        }
        final keyLabel = step.rootNote?.trim();
        if (keyLabel != null && keyLabel.isNotEmpty) {
          final midi = parseMusicalKeyToMidiNote(keyLabel);
          if (midi != null) {
            ops.add(SetRootNoteOp(midiNote: midi));
          }
          ops.add(SetKeyLabelOp(keyLabel: keyLabel));
        } else if (step.autoDetectKey) {
          ops.add(const AutoDetectKeyOp());
        }
        if (ops.isEmpty) {
          throw const CoreError('No WAV processing operations specified.');
        }
        final resolved = await _resolveMpcEntries(endpoint, step.sourcePaths);
        final wavEntries = [
          for (final e in resolved)
            if (isWavEntry(e)) e,
        ];
        if (wavEntries.isEmpty) {
          throw const CoreError('No .wav files found in the target paths.');
        }
        final samples = [
          for (final e in wavEntries)
            MpcRemoteSample(
              name: e.name,
              relativePath: e.name,
              remotePath: e.remotePath,
              sizeBytes: e.sizeBytes,
              modifiedEpochSec: e.modifiedEpochSec,
            ),
        ];
        final progress = await remote_mpc.batchProcessSamples(
          endpoint: endpoint,
          samples: samples,
          ops: ops,
          cancelToken: BatchCancelToken(),
          onProgress: (p) => onStatus?.call(
            'Processing WAV (${p.completed}/${p.total}): ${p.currentFile ?? ''}',
          ),
        );
        await _refreshMpcIfMatching(endpoint);
        if (progress.failed > 0 && progress.succeeded == 0) {
          throw CoreError('WAV processing failed for ${progress.failed} file(s).');
        }
        final summaryParts = <String>[
          '${progress.succeeded} processed',
          if (progress.skipped > 0) '${progress.skipped} unchanged',
          if (progress.failed > 0) '${progress.failed} failed',
        ];
        return 'Processed WAVs (${summaryParts.join(', ')}).';

      case DeckActionKind.separateStems:
        final endpoint = _requireEndpoint(step.endpoint);
        if (step.sourcePaths.isEmpty) {
          throw const CoreError('Missing audio file path for stem separation.');
        }
        final resolved = await _resolveMpcEntries(endpoint, [step.sourcePaths.first]);
        final entry = resolved.first;
        if (entry.isDirectory || !isMpcAudioFile(entry.name)) {
          throw CoreError('Not an audio file: ${entry.name}');
        }
        final selectedStems = _parseStemTracks(step.stems);
        final result = await separateMpcAudioToStems(
          endpoint: endpoint,
          entry: entry,
          selectedStems: selectedStems,
          createSubfolder: step.createSubfolder,
          onProgress: (status, _) => onStatus?.call(status),
          cancelToken: BatchCancelToken(),
        );
        await _refreshMpcIfMatching(endpoint);
        final names = [for (final t in result.stemPaths.keys) t.name];
        return 'Separated ${result.stemPaths.length} stem(s) (${names.join(', ')}) '
            'into ${result.destinationDir}.';
    }
  }

  Set<StemTrack> _parseStemTracks(List<String> raw) {
    if (raw.isEmpty) return StemTrack.values.toSet();
    final tracks = <StemTrack>{};
    for (final item in raw) {
      switch (item.trim().toLowerCase()) {
        case 'vocals' || 'vocal' || 'voice' || 'ének' || 'enek':
          tracks.add(StemTrack.vocals);
        case 'drums' || 'drum' || 'dob' || 'dobok':
          tracks.add(StemTrack.drums);
        case 'bass' || 'basszus':
          tracks.add(StemTrack.bass);
        case 'other' || 'music' || 'melody' || 'egyéb' || 'egyeb':
          tracks.add(StemTrack.other);
      }
    }
    return tracks.isEmpty ? StemTrack.values.toSet() : tracks;
  }

  CommanderController? _activeCommander() {
    final c = deckAgentRegistry.activeCommander;
    return c != null && !c.isDisposed ? c : null;
  }

  CommanderController? _activeCommanderFor(String endpoint) {
    final c = _activeCommander();
    if (c == null) return null;
    return c.endpoint.toLowerCase() == endpoint.toLowerCase() ? c : null;
  }

  CommanderController _requireCommander() {
    final c = _activeCommander();
    if (c == null) {
      throw const CoreError('File browser is not active. Open the Files workspace first.');
    }
    return c;
  }

  String _requireEndpoint(String? stepEndpoint) {
    final ep =
        (stepEndpoint != null && stepEndpoint.trim().isNotEmpty ? stepEndpoint.trim() : null) ??
        deckAgentRegistry.getActiveEndpoint?.call() ??
        _activeCommander()?.endpoint;
    if (ep == null || ep.isEmpty) {
      throw const CoreError('No MPC device is connected.');
    }
    return ep;
  }

  Future<void> _ensureFilesWorkspace(String? endpoint) async {
    final activeEp = deckAgentRegistry.getActiveEndpoint?.call();
    if (endpoint != null &&
        endpoint.isNotEmpty &&
        activeEp != null &&
        endpoint.toLowerCase() != activeEp.toLowerCase()) {
      final switched = await deckAgentRegistry.onSwitchDevice?.call(endpoint);
      if (switched == false) {
        throw CoreError('Could not switch to MPC $endpoint.');
      }
    }
    if (deckAgentRegistry.getActiveWorkspace?.call() != 'files') {
      deckAgentRegistry.onSwitchWorkspace?.call('files');
      // Give the widget tree a brief frame to mount the file browser if needed.
      await Future<void>.delayed(const Duration(milliseconds: 50));
    }
  }

  String? _matchingDriveRoot(CommanderController commander, String path) {
    for (final drive in commander.drives) {
      if (path == drive.path || path.startsWith('${drive.path}/')) {
        return drive.path;
      }
    }
    return null;
  }

  Future<void> _refreshMpcIfMatching(String endpoint) async {
    final commander = _activeCommanderFor(endpoint);
    if (commander != null) {
      await commander.refresh(commander.mpc);
    }
  }

  Future<({MpcFileEntry entry, bool fromMpc})> _findPreviewEntry(
    CommanderController commander,
    String targetPath,
    String? stepEndpoint,
  ) async {
    for (final e in commander.mpc.entries) {
      if (e.remotePath == targetPath) return (entry: e, fromMpc: true);
    }
    for (final e in commander.local.entries) {
      if (e.remotePath == targetPath) return (entry: e, fromMpc: false);
    }
    final endpoint = _requireEndpoint(stepEndpoint);
    final stat = await remote_mpc.statMpcEntry(endpoint, targetPath);
    if (stat != null) return (entry: stat, fromMpc: true);
    throw CoreError('Audio file not found: $targetPath');
  }

  Future<List<MpcFileEntry>> _resolveMpcEntries(
    String endpoint,
    List<String> paths,
  ) async {
    final commander = _activeCommanderFor(endpoint);
    final known = <String, MpcFileEntry>{
      if (commander != null) ...{
        for (final e in commander.mpc.entries) e.remotePath: e,
        for (final e in commander.mpc2.entries) e.remotePath: e,
      },
    };

    final resolved = <MpcFileEntry>[];
    for (final path in paths) {
      final cached = known[path];
      if (cached != null) {
        resolved.add(cached);
        continue;
      }
      final stat = await remote_mpc.statMpcEntry(endpoint, path);
      if (stat == null) {
        throw CoreError('Remote path not found on $endpoint: $path');
      }
      resolved.add(stat);
    }
    return resolved;
  }
}
