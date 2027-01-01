// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../mpc/mpc_remote_models.dart';
import '../mpc/mpc_remote_stub.dart'
    if (dart.library.io) '../mpc/mpc_remote_projects.dart'
    as remote_mpc;
import '../studio_theme.dart';
import '../widgets/studio_chrome.dart';
import 'commander_host_bridge.dart';
import 'mpc_edit_sessions.dart';

String formatBytes(int bytes) {
  if (bytes < 1024) return '$bytes B';
  if (bytes < 1024 * 1024) return '${(bytes / 1024).toStringAsFixed(1)} KB';
  if (bytes < 1024 * 1024 * 1024) return '${(bytes / (1024 * 1024)).toStringAsFixed(1)} MB';
  return '${(bytes / (1024 * 1024 * 1024)).toStringAsFixed(2)} GB';
}

String formatClock(int ms) {
  final total = (ms / 1000).floor();
  final m = total ~/ 60;
  final s = total % 60;
  return '$m:${s.toString().padLeft(2, '0')}';
}

IconData commanderFileIcon(String name) {
  final lower = name.toLowerCase();
  if (isMpcAudioFile(name)) return Icons.audio_file_outlined;
  if (lower.endsWith('.xpj') || lower.endsWith('.xpm') || lower.endsWith('.sxq')) {
    return Icons.library_music_outlined;
  }
  if (lower.endsWith('.png') || lower.endsWith('.jpg') || lower.endsWith('.jpeg')) {
    return Icons.image_outlined;
  }
  if (lower.endsWith('.json') || lower.endsWith('.xml') || lower.endsWith('.txt')) {
    return Icons.description_outlined;
  }
  return Icons.insert_drive_file_outlined;
}

// ---------------------------------------------------------------------------
// Simple dialogs
// ---------------------------------------------------------------------------

Future<String?> promptName(
  BuildContext context, {
  required String title,
  String initialValue = '',
  required String hint,
  required String confirmLabel,
}) {
  final controller = TextEditingController(text: initialValue);
  return showDialog<String>(
    context: context,
    builder: (c) {
      final tokens = c.studio;
      return StudioModal(
        title: title,
        width: 400,
        footer: Row(
          mainAxisAlignment: MainAxisAlignment.end,
          children: [
            TextButton(onPressed: () => Navigator.pop(c), child: const Text('Cancel')),
            SizedBox(width: tokens.spaceSm),
            FilledButton(
              onPressed: () {
                final text = controller.text.trim();
                if (text.isNotEmpty) Navigator.pop(c, text);
              },
              child: Text(confirmLabel),
            ),
          ],
        ),
        child: TextField(
          controller: controller,
          autofocus: true,
          decoration: InputDecoration(hintText: hint, border: const OutlineInputBorder()),
          onSubmitted: (value) {
            final text = value.trim();
            if (text.isNotEmpty) Navigator.pop(c, text);
          },
        ),
      );
    },
  ).whenComplete(controller.dispose);
}

/// A confirmation with an optional checkbox. Returns `null` when cancelled.
Future<({bool checked})?> confirmDialog(
  BuildContext context, {
  required String title,
  required String message,
  required String confirmLabel,
  bool destructive = false,
  String? checkboxLabel,
  bool checkboxDefault = true,
  IconData? icon,
}) {
  var checked = checkboxDefault;
  return showDialog<({bool checked})>(
    context: context,
    builder: (c) {
      final tokens = c.studio;
      return StatefulBuilder(
        builder: (c, setState) => StudioModal(
          title: title,
          titleIcon: icon,
          width: 460,
          footer: Row(
            mainAxisAlignment: MainAxisAlignment.end,
            children: [
              TextButton(onPressed: () => Navigator.pop(c), child: const Text('Cancel')),
              SizedBox(width: tokens.spaceSm),
              FilledButton(
                style: destructive ? FilledButton.styleFrom(backgroundColor: tokens.danger) : null,
                onPressed: () => Navigator.pop(c, (checked: checked)),
                child: Text(confirmLabel),
              ),
            ],
          ),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(message, style: tokens.body),
              if (checkboxLabel != null) ...[
                SizedBox(height: tokens.spaceSm),
                CheckboxListTile(
                  contentPadding: EdgeInsets.zero,
                  dense: true,
                  controlAffinity: ListTileControlAffinity.leading,
                  value: checked,
                  onChanged: (v) => setState(() => checked = v ?? false),
                  title: Text(checkboxLabel, style: tokens.body),
                ),
              ],
            ],
          ),
        ),
      );
    },
  );
}

// ---------------------------------------------------------------------------
// Open With…
// ---------------------------------------------------------------------------

Future<({MpcEditorApp app, bool remember})?> showOpenWithDialog(BuildContext context, String fileName) async {
  final editors = [...await commanderBridge.listAudioEditors()];
  if (!context.mounted) return null;
  var selected = editors.isEmpty ? null : editors.first;
  var remember = false;
  return showDialog<({MpcEditorApp app, bool remember})>(
    context: context,
    builder: (c) {
      final tokens = c.studio;
      return StatefulBuilder(
        builder: (c, setState) => StudioModal(
          title: 'Open With…',
          titleIcon: Icons.edit_outlined,
          width: 460,
          height: 520,
          footer: Row(
            children: [
              if (commanderBridge.canOpenWithApps)
                TextButton.icon(
                  onPressed: () async {
                    final chosen = await commanderBridge.chooseApplication();
                    if (chosen == null) return;
                    setState(() {
                      editors.insert(0, chosen);
                      selected = chosen;
                    });
                  },
                  icon: const Icon(Icons.search, size: 16),
                  label: const Text('Choose application…'),
                ),
              const Spacer(),
              TextButton(onPressed: () => Navigator.pop(c), child: const Text('Cancel')),
              SizedBox(width: tokens.spaceSm),
              FilledButton(
                onPressed: selected == null ? null : () => Navigator.pop(c, (app: selected!, remember: remember)),
                child: const Text('Open'),
              ),
            ],
          ),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Text(
                'Open "$fileName" from the MPC in a program. Every time you save, the change is sent back to the MPC.',
                style: tokens.caption,
              ),
              SizedBox(height: tokens.spaceSm),
              Expanded(
                child: ListView(
                  children: [
                    for (final app in editors)
                      ListTile(
                        dense: true,
                        selected: identical(app, selected),
                        selectedTileColor: tokens.accent.withValues(alpha: 0.12),
                        leading: Icon(
                          app.isAkaiMpc
                              ? Icons.graphic_eq
                              : app.isBuiltInTrimmer
                              ? Icons.content_cut
                              : app.path == null
                              ? Icons.open_in_new
                              : Icons.apps_outlined,
                          color: tokens.accent,
                        ),
                        title: Text(app.name, style: tokens.bodyStrong),
                        subtitle: app.subtitle == null ? null : Text(app.subtitle!, style: tokens.caption),
                        trailing: identical(app, selected) ? Icon(Icons.check, color: tokens.accent) : null,
                        onTap: () => setState(() => selected = app),
                      ),
                  ],
                ),
              ),
              CheckboxListTile(
                contentPadding: EdgeInsets.zero,
                dense: true,
                controlAffinity: ListTileControlAffinity.leading,
                value: remember,
                onChanged: (v) => setState(() => remember = v ?? false),
                title: Text('Remember as my default for audio files', style: tokens.body),
              ),
            ],
          ),
        ),
      );
    },
  );
}

// ---------------------------------------------------------------------------
// MPC folder picker (copy / move destination)
// ---------------------------------------------------------------------------

Future<String?> showMpcFolderPicker(
  BuildContext context, {
  required String endpoint,
  required List<MpcDrive> drives,
  required String startDir,
  required String title,
}) {
  return showDialog<String>(
    context: context,
    builder: (_) => _MpcFolderPicker(endpoint: endpoint, drives: drives, startDir: startDir, title: title),
  );
}

class _MpcFolderPicker extends StatefulWidget {
  const _MpcFolderPicker({
    required this.endpoint,
    required this.drives,
    required this.startDir,
    required this.title,
  });

  final String endpoint;
  final List<MpcDrive> drives;
  final String startDir;
  final String title;

  @override
  State<_MpcFolderPicker> createState() => _MpcFolderPickerState();
}

class _MpcFolderPickerState extends State<_MpcFolderPicker> {
  late String _dir = widget.startDir;
  List<MpcFileEntry> _folders = const [];
  bool _loading = true;
  String? _error;

  String? get _root {
    for (final drive in widget.drives) {
      if (_dir == drive.path || _dir.startsWith('${drive.path}/')) return drive.path;
    }
    return null;
  }

  @override
  void initState() {
    super.initState();
    unawaited(_load(_dir));
  }

  Future<void> _load(String dir) async {
    setState(() {
      _dir = dir;
      _loading = true;
      _error = null;
    });
    try {
      final entries = await remote_mpc.listMpcDirectory(widget.endpoint, dir);
      if (!mounted || _dir != dir) return;
      setState(() {
        _folders = [
          for (final e in entries)
            if (e.isDirectory) e,
        ];
        _loading = false;
      });
    } catch (error) {
      if (!mounted || _dir != dir) return;
      setState(() {
        _error = error.toString();
        _loading = false;
      });
    }
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final root = _root;
    return StudioModal(
      title: widget.title,
      titleIcon: Icons.folder_open_outlined,
      width: 480,
      height: 520,
      footer: Row(
        children: [
          Expanded(
            child: Text(_dir, maxLines: 1, overflow: TextOverflow.ellipsis, style: tokens.caption),
          ),
          TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
          SizedBox(width: tokens.spaceSm),
          FilledButton(onPressed: () => Navigator.pop(context, _dir), child: const Text('Choose this folder')),
        ],
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Wrap(
            spacing: tokens.spaceSm,
            children: [
              for (final drive in widget.drives)
                ChoiceChip(
                  label: Text(drive.label),
                  selected: root == drive.path,
                  onSelected: (_) => unawaited(_load(drive.path)),
                ),
            ],
          ),
          SizedBox(height: tokens.spaceSm),
          Row(
            children: [
              IconButton(
                tooltip: 'Up one folder',
                onPressed: root == null || _dir == root ? null : () => unawaited(_load(p.posix.dirname(_dir))),
                icon: const Icon(Icons.arrow_upward, size: 18),
              ),
              Expanded(child: Text(p.posix.basename(_dir), style: tokens.bodyStrong)),
            ],
          ),
          Expanded(
            child: _loading
                ? const Center(child: CircularProgressIndicator())
                : _error != null
                ? Center(child: Text(_error!, style: tokens.body.copyWith(color: tokens.danger)))
                : _folders.isEmpty
                ? Center(child: Text('No subfolders here.', style: tokens.caption))
                : ListView.separated(
                    itemCount: _folders.length,
                    separatorBuilder: (_, _) => Divider(height: 1, color: tokens.borderSubtle),
                    itemBuilder: (_, i) => ListTile(
                      dense: true,
                      leading: Icon(Icons.folder, color: tokens.accent, size: 22),
                      title: Text(_folders[i].name, style: tokens.body),
                      onTap: () => unawaited(_load(_folders[i].remotePath)),
                    ),
                  ),
          ),
        ],
      ),
    );
  }
}

// ---------------------------------------------------------------------------
// Docked bars
// ---------------------------------------------------------------------------

class TransferBar extends StatelessWidget {
  const TransferBar({super.key, required this.label, required this.progress, required this.onCancel});

  final String label;
  final MpcTransferProgress? progress;
  final VoidCallback onCancel;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final pr = progress;
    final detail = pr == null
        ? label
        : '$label ${pr.filesDone} / ${pr.filesTotal} files · ${formatBytes(pr.bytesDone)} / ${formatBytes(pr.bytesTotal)}'
              '${pr.bytesPerSecond > 0 ? ' (${formatBytes(pr.bytesPerSecond.round())}/s)' : ''}'
              '${pr.currentName.isEmpty ? '' : ' · ${pr.currentName}'}';
    return Container(
      padding: EdgeInsets.symmetric(horizontal: tokens.spaceMd, vertical: tokens.spaceSm),
      decoration: BoxDecoration(
        color: tokens.surface2,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: tokens.borderSubtle),
      ),
      child: Row(
        children: [
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              mainAxisSize: MainAxisSize.min,
              children: [
                Text(detail, maxLines: 1, overflow: TextOverflow.ellipsis, style: tokens.caption),
                SizedBox(height: tokens.spaceXs),
                LinearProgressIndicator(value: pr?.fraction),
              ],
            ),
          ),
          SizedBox(width: tokens.spaceSm),
          TextButton(onPressed: onCancel, child: const Text('Cancel')),
        ],
      ),
    );
  }
}

class AudioPreviewBar extends StatelessWidget {
  const AudioPreviewBar({
    super.key,
    required this.name,
    required this.fromMpc,
    required this.loading,
    required this.state,
    required this.onToggle,
    required this.onStop,
    required this.onSeek,
  });

  final String name;
  final bool fromMpc;
  final bool loading;
  final CommanderAudioState state;
  final VoidCallback onToggle;
  final VoidCallback onStop;
  final ValueChanged<int> onSeek;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final duration = state.durationMs <= 0 ? 1 : state.durationMs;
    final position = state.positionMs.clamp(0, duration);
    return Container(
      padding: EdgeInsets.symmetric(horizontal: tokens.spaceMd, vertical: 2),
      decoration: BoxDecoration(
        color: tokens.surface2,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: tokens.borderSubtle),
      ),
      child: Row(
        children: [
          if (loading)
            const Padding(
              padding: EdgeInsets.all(12),
              child: SizedBox(width: 18, height: 18, child: CircularProgressIndicator(strokeWidth: 2)),
            )
          else
            IconButton(
              tooltip: state.playing ? 'Pause' : 'Play',
              onPressed: onToggle,
              icon: Icon(state.playing ? Icons.pause : Icons.play_arrow, color: tokens.accent),
            ),
          IconButton(tooltip: 'Stop', onPressed: onStop, icon: const Icon(Icons.stop, size: 20)),
          Container(
            padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 2),
            decoration: BoxDecoration(
              color: tokens.accent.withValues(alpha: 0.14),
              borderRadius: BorderRadius.circular(tokens.radiusPill),
            ),
            child: Text(fromMpc ? 'MPC' : 'Local', style: tokens.caption),
          ),
          SizedBox(width: tokens.spaceSm),
          Flexible(
            flex: 2,
            child: Text(name, maxLines: 1, overflow: TextOverflow.ellipsis, style: tokens.bodyStrong),
          ),
          Expanded(
            flex: 3,
            child: Slider(
              value: position.toDouble(),
              max: duration.toDouble(),
              onChanged: loading || state.durationMs <= 0 ? null : (v) => onSeek(v.round()),
            ),
          ),
          Text('${formatClock(position)} / ${formatClock(state.durationMs)}', style: tokens.caption),
          SizedBox(width: tokens.spaceSm),
        ],
      ),
    );
  }
}

class EditSessionsBar extends StatelessWidget {
  const EditSessionsBar({super.key, required this.endpoint, required this.onMessage});

  final String endpoint;
  final void Function(String message, {bool isError}) onMessage;

  String _statusLabel(MpcEditSession s) {
    return switch (s.status) {
      MpcEditSessionStatus.downloading => 'Downloading…',
      MpcEditSessionStatus.watching => 'Watching',
      MpcEditSessionStatus.uploading =>
        s.uploadFraction == null ? 'Uploading…' : 'Uploading ${(s.uploadFraction! * 100).round()}%',
      MpcEditSessionStatus.synced =>
        s.lastSyncedAt == null
            ? 'Synced'
            : 'Synced ${s.lastSyncedAt!.hour.toString().padLeft(2, '0')}:${s.lastSyncedAt!.minute.toString().padLeft(2, '0')}',
      MpcEditSessionStatus.modifiedPending => 'Modified',
      MpcEditSessionStatus.conflict => 'Conflict',
      MpcEditSessionStatus.offlinePending => 'Offline · pending',
      MpcEditSessionStatus.error => 'Error',
    };
  }

  Color _statusColour(StudioTokens tokens, MpcEditSession s) {
    return switch (s.status) {
      MpcEditSessionStatus.synced => tokens.success,
      MpcEditSessionStatus.conflict || MpcEditSessionStatus.error => tokens.danger,
      MpcEditSessionStatus.modifiedPending || MpcEditSessionStatus.offlinePending => tokens.warning,
      _ => tokens.accent,
    };
  }

  Future<void> _run(Future<void> Function() task) async {
    try {
      await task();
    } catch (error) {
      onMessage(error.toString(), isError: true);
    }
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return ListenableBuilder(
      listenable: mpcEditSessions,
      builder: (context, _) {
        final sessions = [
          for (final s in mpcEditSessions.sessions)
            if (s.endpoint == endpoint) s,
        ];
        if (sessions.isEmpty) return const SizedBox.shrink();
        return Container(
          margin: EdgeInsets.only(bottom: tokens.spaceSm),
          padding: EdgeInsets.all(tokens.spaceSm),
          decoration: BoxDecoration(
            color: tokens.surface2,
            borderRadius: BorderRadius.circular(tokens.radiusMd),
            border: Border.all(color: tokens.borderSubtle),
          ),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            mainAxisSize: MainAxisSize.min,
            children: [
              Text('Active edits', style: tokens.sectionHeader),
              for (final s in sessions)
                Padding(
                  padding: EdgeInsets.only(top: tokens.spaceXs),
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Wrap(
                        spacing: tokens.spaceSm,
                        runSpacing: 2,
                        crossAxisAlignment: WrapCrossAlignment.center,
                        children: [
                          Icon(Icons.edit_note, size: 18, color: tokens.accent),
                          ConstrainedBox(
                            constraints: const BoxConstraints(maxWidth: 220),
                            child: Text(s.remoteName, overflow: TextOverflow.ellipsis, style: tokens.bodyStrong),
                          ),
                          Container(
                            padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 2),
                            decoration: BoxDecoration(
                              color: _statusColour(tokens, s).withValues(alpha: 0.14),
                              borderRadius: BorderRadius.circular(tokens.radiusPill),
                            ),
                            child: Text(
                              _statusLabel(s),
                              style: tokens.caption.copyWith(color: _statusColour(tokens, s)),
                            ),
                          ),
                          Row(
                            mainAxisSize: MainAxisSize.min,
                            children: [
                              Switch(
                                value: s.autoSync,
                                materialTapTargetSize: MaterialTapTargetSize.shrinkWrap,
                                onChanged: (v) => mpcEditSessions.setAutoSync(s.id, v),
                              ),
                              Text('Auto-sync', style: tokens.caption),
                            ],
                          ),
                          if (s.status == MpcEditSessionStatus.conflict) ...[
                            FilledButton(
                              style: FilledButton.styleFrom(backgroundColor: tokens.danger),
                              onPressed: () => _run(() => mpcEditSessions.syncSession(s.id, forceOverwrite: true)),
                              child: const Text('Overwrite MPC'),
                            ),
                            OutlinedButton(
                              onPressed: () async {
                                final base = p.posix.basenameWithoutExtension(s.remoteName);
                                final ext = p.posix.extension(s.remoteName);
                                final name = await promptName(
                                  context,
                                  title: 'Save as copy on the MPC',
                                  initialValue: '$base edited$ext',
                                  hint: 'File name',
                                  confirmLabel: 'Save copy',
                                );
                                if (name != null) await _run(() => mpcEditSessions.saveSessionAsCopy(s.id, name));
                              },
                              child: const Text('Save copy'),
                            ),
                            OutlinedButton(
                              onPressed: () async {
                                final ok = await confirmDialog(
                                  context,
                                  title: 'Keep the MPC version?',
                                  message:
                                      'Your changes to "${s.remoteName}" on this computer are replaced with the file on the MPC.',
                                  confirmLabel: 'Discard changes',
                                  destructive: true,
                                );
                                if (ok != null) {
                                  await _run(() => mpcEditSessions.keepMpcVersion(s.id));
                                }
                              },
                              child: const Text('Keep MPC'),
                            ),
                          ] else ...[
                            TextButton(
                              onPressed:
                                  s.status == MpcEditSessionStatus.uploading ||
                                      s.status == MpcEditSessionStatus.downloading
                                  ? null
                                  : () => _run(() => mpcEditSessions.syncSession(s.id)),
                              child: const Text('Sync now'),
                            ),
                            TextButton(
                              onPressed: () => _run(() => mpcEditSessions.reopenSession(s.id)),
                              child: const Text('Open'),
                            ),
                            TextButton(
                              onPressed: () async {
                                if (s.lastSyncedAt != null ||
                                    await mpcEditSessions.hasUnsyncedChanges(s.id)) {
                                  if (!context.mounted) return;
                                  final ok = await confirmDialog(
                                    context,
                                    title: 'Revert to the original?',
                                    message:
                                        '"${s.remoteName}" goes back to how it was when you opened it, here and on the MPC. Your changes are lost.',
                                    confirmLabel: 'Discard changes',
                                    destructive: true,
                                  );
                                  if (ok == null) return;
                                }
                                await _run(() => mpcEditSessions.revertSession(s.id));
                              },
                              child: const Text('Revert original'),
                            ),
                          ],
                          IconButton(
                            tooltip: 'Close this edit',
                            visualDensity: VisualDensity.compact,
                            onPressed: () async {
                              if (await mpcEditSessions.hasUnsyncedChanges(s.id)) {
                                if (!context.mounted) return;
                                final ok = await confirmDialog(
                                  context,
                                  title: 'Close without syncing?',
                                  message:
                                      'Your latest changes to "${s.remoteName}" have not reached the MPC. Closing discards the local copy.',
                                  confirmLabel: 'Discard changes',
                                  destructive: true,
                                );
                                if (ok == null) return;
                              }
                              await mpcEditSessions.closeSession(s.id);
                            },
                            icon: const Icon(Icons.close, size: 16),
                          ),
                        ],
                      ),
                      if (s.message != null &&
                          s.status != MpcEditSessionStatus.synced &&
                          s.status != MpcEditSessionStatus.watching)
                        Padding(
                          padding: const EdgeInsets.only(left: 26),
                          child: Text(
                            s.message!,
                            style: tokens.caption.copyWith(
                              color: s.status == MpcEditSessionStatus.error ? tokens.danger : tokens.textSecondary,
                            ),
                          ),
                        ),
                    ],
                  ),
                ),
            ],
          ),
        );
      },
    );
  }
}
