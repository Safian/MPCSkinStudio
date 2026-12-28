// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:file_picker/file_picker.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../mpc/mpc_remote_models.dart';
import '../mpc/mpc_remote_stub.dart'
    if (dart.library.io) '../mpc/mpc_remote_projects.dart'
    as remote_mpc;
import '../platform/platform_info.dart';
import '../state/ui_effect_cubit.dart';
import '../studio_theme.dart';
import '../widgets/studio_chrome.dart';

class MpcFileBrowserScreen extends StatefulWidget {
  const MpcFileBrowserScreen({
    super.key,
    required this.endpoint,
    this.deviceTitle,
  });

  final String endpoint;
  final String? deviceTitle;

  @override
  State<MpcFileBrowserScreen> createState() => _MpcFileBrowserScreenState();
}

class _MpcFileBrowserScreenState extends State<MpcFileBrowserScreen> {
  List<MpcDrive> _drives = const [];
  String? _currentDriveRoot;
  String? _currentDir;
  bool _loadingDrives = true;
  bool _loadingDir = false;
  String? _error;

  List<MpcFileEntry> _entries = const [];
  String _query = '';
  final Set<String> _selectedPaths = <String>{};

  bool _transferring = false;
  String? _transferLabel;
  double? _transferFraction;

  @override
  void initState() {
    super.initState();
    unawaited(_loadDrives());
  }

  Future<void> _loadDrives() async {
    if (!remote_mpc.remoteMpcSupported) {
      setState(() => _loadingDrives = false);
      return;
    }
    setState(() {
      _loadingDrives = true;
      _error = null;
    });
    try {
      final drives = await remote_mpc.listMpcDrives(widget.endpoint);
      if (!mounted) return;
      setState(() {
        _drives = drives;
        _loadingDrives = false;
      });
      if (drives.isNotEmpty) {
        final target = drives.first.path;
        _currentDriveRoot = target;
        await _openDirectory(target);
      }
    } catch (error) {
      if (!mounted) return;
      setState(() {
        _loadingDrives = false;
        _error = error.toString();
      });
    }
  }

  Future<void> _openDirectory(String dirPath) async {
    setState(() {
      _currentDir = dirPath;
      _loadingDir = true;
      _error = null;
      _selectedPaths.clear();
      _query = '';
    });
    try {
      final entries = await remote_mpc.listMpcDirectory(widget.endpoint, dirPath);
      if (!mounted || _currentDir != dirPath) return;
      setState(() {
        _entries = entries;
        _loadingDir = false;
      });
    } catch (error) {
      if (!mounted || _currentDir != dirPath) return;
      setState(() {
        _loadingDir = false;
        _error = error.toString();
      });
    }
  }

  void _selectDrive(MpcDrive drive) {
    _currentDriveRoot = drive.path;
    unawaited(_openDirectory(drive.path));
  }

  bool get _canGoUp {
    final dir = _currentDir;
    final root = _currentDriveRoot;
    if (dir == null || root == null) return false;
    return dir != root && dir.length > root.length;
  }

  void _goUp() {
    if (!_canGoUp || _currentDir == null) return;
    final parent = p.posix.dirname(_currentDir!);
    unawaited(_openDirectory(parent));
  }

  List<MpcFileEntry> get _filteredEntries {
    final q = _query.trim().toLowerCase();
    if (q.isEmpty) return _entries;
    return [
      for (final entry in _entries)
        if (entry.name.toLowerCase().contains(q)) entry,
    ];
  }

  List<MpcFileEntry> get _selectedFiles => [
    for (final entry in _entries)
      if (!entry.isDirectory && _selectedPaths.contains(entry.remotePath)) entry,
  ];

  Future<void> _createFolder() async {
    final dir = _currentDir;
    if (dir == null || _transferring) return;
    final name = await _promptName(
      title: 'New folder',
      hint: 'Folder name',
      confirmLabel: 'Create',
    );
    if (name == null || !mounted) return;
    try {
      await remote_mpc.createMpcDirectory(widget.endpoint, dir, name);
      if (!mounted) return;
      showStudioSnackBar(context, 'Created folder "$name".');
      await _openDirectory(dir);
    } catch (error) {
      if (mounted) showStudioSnackBar(context, 'Could not create folder: $error');
    }
  }

  Future<void> _renameEntry(MpcFileEntry entry) async {
    final dir = _currentDir;
    if (dir == null || _transferring) return;
    final newName = await _promptName(
      title: 'Rename ${entry.isDirectory ? 'folder' : 'file'}',
      initialValue: entry.name,
      hint: 'New name',
      confirmLabel: 'Rename',
    );
    if (newName == null || newName.trim() == entry.name || !mounted) return;
    try {
      await remote_mpc.renameMpcEntry(widget.endpoint, entry.remotePath, newName);
      if (!mounted) return;
      showStudioSnackBar(context, 'Renamed to "$newName".');
      await _openDirectory(dir);
    } catch (error) {
      if (mounted) showStudioSnackBar(context, 'Rename failed: $error');
    }
  }

  Future<void> _deleteEntry(MpcFileEntry entry) async {
    final dir = _currentDir;
    if (dir == null || _transferring) return;
    final confirmed = await showDialog<bool>(
      context: context,
      builder: (c) => AlertDialog(
        title: Text('Delete ${entry.isDirectory ? 'folder' : 'file'}?'),
        content: Text(
          entry.isDirectory
              ? 'Permanently delete "${entry.name}" and all of its contents on the MPC?'
              : 'Permanently delete "${entry.name}" on the MPC?',
        ),
        actions: [
          TextButton(onPressed: () => Navigator.pop(c, false), child: const Text('Cancel')),
          FilledButton(
            onPressed: () => Navigator.pop(c, true),
            style: FilledButton.styleFrom(backgroundColor: Theme.of(c).colorScheme.error),
            child: const Text('Delete'),
          ),
        ],
      ),
    );
    if (confirmed != true || !mounted) return;
    try {
      await remote_mpc.deleteMpcEntry(widget.endpoint, entry);
      if (!mounted) return;
      showStudioSnackBar(context, 'Deleted "${entry.name}".');
      await _openDirectory(dir);
    } catch (error) {
      if (mounted) showStudioSnackBar(context, 'Delete failed: $error');
    }
  }

  Future<void> _uploadFiles() async {
    final dir = _currentDir;
    if (dir == null || _transferring) return;
    final picked = await FilePicker.platform.pickFiles(allowMultiple: true);
    if (picked == null || picked.files.isEmpty || !mounted) return;

    final items = <({String name, String localPath})>[
      for (final f in picked.files)
        if (f.path != null && f.name.isNotEmpty) (name: f.name, localPath: f.path!),
    ];
    if (items.isEmpty) return;

    setState(() {
      _transferring = true;
      _transferLabel = 'Uploading…';
      _transferFraction = 0.0;
    });
    try {
      final count = await remote_mpc.uploadMpcFiles(
        endpoint: widget.endpoint,
        targetDir: dir,
        files: items,
        onProgress: (done, total, current) {
          if (!mounted) return;
          setState(() {
            _transferFraction = total > 0 ? done / total : null;
            _transferLabel = 'Uploading $done / $total · $current';
          });
        },
      );
      if (!mounted) return;
      showStudioSnackBar(context, 'Uploaded $count file${count == 1 ? '' : 's'}.');
      await _openDirectory(dir);
    } catch (error) {
      if (mounted) showStudioSnackBar(context, 'Upload failed: $error');
    } finally {
      if (mounted) {
        setState(() {
          _transferring = false;
          _transferLabel = null;
          _transferFraction = null;
        });
      }
    }
  }

  Future<void> _downloadFiles(List<MpcFileEntry> files) async {
    if (files.isEmpty || _transferring) return;
    String? destinationDir;
    if (isDesktop) {
      destinationDir = await FilePicker.platform.getDirectoryPath(
        dialogTitle: 'Choose download folder',
      );
      if (destinationDir == null || !mounted) return;
    }

    setState(() {
      _transferring = true;
      _transferLabel = 'Downloading…';
      _transferFraction = 0.0;
    });
    try {
      final count = await remote_mpc.downloadMpcFiles(
        endpoint: widget.endpoint,
        files: files,
        destinationDir: destinationDir,
        onProgress: (done, total, current) {
          if (!mounted) return;
          setState(() {
            _transferFraction = total > 0 ? done / total : null;
            _transferLabel = 'Downloading $done / $total · $current';
          });
        },
      );
      if (!mounted) return;
      showStudioSnackBar(
        context,
        destinationDir != null
            ? 'Downloaded $count file${count == 1 ? '' : 's'}.'
            : 'Prepared $count file${count == 1 ? '' : 's'} for sharing.',
      );
    } catch (error) {
      if (mounted) showStudioSnackBar(context, 'Download failed: $error');
    } finally {
      if (mounted) {
        setState(() {
          _transferring = false;
          _transferLabel = null;
          _transferFraction = null;
        });
      }
    }
  }

  Future<String?> _promptName({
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
            decoration: InputDecoration(
              hintText: hint,
              border: const OutlineInputBorder(),
            ),
            onSubmitted: (value) {
              final text = value.trim();
              if (text.isNotEmpty) Navigator.pop(c, text);
            },
          ),
        );
      },
    ).whenComplete(controller.dispose);
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final colours = Theme.of(context).colorScheme;

    return Scaffold(
      backgroundColor: colours.surfaceContainerLow,
      appBar: AppBar(
        centerTitle: false,
        title: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            const Text('File Browser', style: TextStyle(fontSize: 16, fontWeight: FontWeight.w700)),
            Text(widget.deviceTitle ?? widget.endpoint, style: tokens.caption),
          ],
        ),
        actions: [
          if (remote_mpc.remoteMpcSupported) ...[
            IconButton(
              tooltip: 'Upload files',
              onPressed: _currentDir == null || _transferring ? null : () => unawaited(_uploadFiles()),
              icon: const Icon(Icons.upload_file_outlined, size: 20),
            ),
            IconButton(
              tooltip: 'New folder',
              onPressed: _currentDir == null || _transferring ? null : () => unawaited(_createFolder()),
              icon: const Icon(Icons.create_new_folder_outlined, size: 20),
            ),
            IconButton(
              tooltip: 'Refresh',
              onPressed: _loadingDir || _transferring
                  ? null
                  : () {
                      final dir = _currentDir;
                      if (dir != null) {
                        unawaited(_openDirectory(dir));
                      } else {
                        unawaited(_loadDrives());
                      }
                    },
              icon: const Icon(Icons.refresh, size: 20),
            ),
          ],
          const SizedBox(width: 8),
        ],
      ),
      body: SafeArea(
        child: !remote_mpc.remoteMpcSupported
            ? Center(
                child: Padding(
                  padding: EdgeInsets.all(tokens.spaceXl),
                  child: Text(
                    'MPC File Browser requires desktop or mobile.',
                    style: tokens.body,
                  ),
                ),
              )
            : LayoutBuilder(
                builder: (context, bounds) {
                  final hPad = bounds.maxWidth < 600 ? 16.0 : 32.0;
                  return Center(
                    child: ConstrainedBox(
                      constraints: const BoxConstraints(maxWidth: 1384),
                      child: Padding(
                        padding: EdgeInsets.fromLTRB(hPad, 16, hPad, 20),
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.stretch,
                          children: [
                            _buildDrivesBar(tokens),
                            SizedBox(height: tokens.spaceSm),
                            _buildNavBar(tokens),
                            if (_transferring) ...[
                              SizedBox(height: tokens.spaceSm),
                              LinearProgressIndicator(value: _transferFraction),
                              if (_transferLabel != null) ...[
                                SizedBox(height: tokens.spaceXs),
                                Text(_transferLabel!, style: tokens.caption),
                              ],
                            ],
                            SizedBox(height: tokens.spaceSm),
                            Expanded(child: _buildEntriesList(tokens)),
                          ],
                        ),
                      ),
                    ),
                  );
                },
              ),
      ),
    );
  }

  Widget _buildDrivesBar(StudioTokens tokens) {
    return Wrap(
      spacing: tokens.spaceSm,
      runSpacing: tokens.spaceXs,
      crossAxisAlignment: WrapCrossAlignment.center,
      children: [
        Icon(Icons.storage_outlined, size: 17, color: tokens.accent),
        Text('Drives:', style: tokens.bodyStrong),
        if (_loadingDrives)
          const SizedBox(
            width: 16,
            height: 16,
            child: CircularProgressIndicator(strokeWidth: 2),
          )
        else if (_drives.isEmpty)
          Text('No mounted drives found', style: tokens.caption)
        else
          for (final drive in _drives)
            ChoiceChip(
              label: Text(drive.label),
              selected: _currentDriveRoot == drive.path,
              onSelected: _transferring ? null : (_) => _selectDrive(drive),
            ),
      ],
    );
  }

  Widget _buildNavBar(StudioTokens tokens) {
    final selected = _selectedFiles;
    return Container(
      padding: EdgeInsets.symmetric(horizontal: tokens.spaceMd, vertical: tokens.spaceSm),
      decoration: BoxDecoration(
        color: tokens.surface2,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: tokens.borderSubtle),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            children: [
              IconButton(
                tooltip: 'Up one folder',
                visualDensity: VisualDensity.compact,
                onPressed: _canGoUp && !_transferring ? _goUp : null,
                icon: const Icon(Icons.arrow_upward, size: 18),
              ),
              SizedBox(width: tokens.spaceXs),
              Expanded(child: _buildBreadcrumbs(tokens)),
            ],
          ),
          SizedBox(height: tokens.spaceSm),
          Row(
            children: [
              Expanded(
                child: TextField(
                  decoration: const InputDecoration(
                    isDense: true,
                    prefixIcon: Icon(Icons.search, size: 18),
                    hintText: 'Filter current folder…',
                    border: OutlineInputBorder(),
                    contentPadding: EdgeInsets.symmetric(horizontal: 10, vertical: 8),
                  ),
                  onChanged: (v) => setState(() => _query = v),
                ),
              ),
              if (selected.isNotEmpty) ...[
                SizedBox(width: tokens.spaceSm),
                FilledButton.icon(
                  onPressed: _transferring ? null : () => unawaited(_downloadFiles(selected)),
                  icon: const Icon(Icons.download_outlined, size: 17),
                  label: Text('Download (${selected.length})'),
                ),
                SizedBox(width: tokens.spaceXs),
                TextButton(
                  onPressed: () => setState(() => _selectedPaths.clear()),
                  child: const Text('Clear'),
                ),
              ],
            ],
          ),
        ],
      ),
    );
  }

  Widget _buildBreadcrumbs(StudioTokens tokens) {
    final dir = _currentDir;
    final root = _currentDriveRoot;
    if (dir == null || root == null) {
      return Text('Select a drive', style: tokens.caption);
    }
    final rootLabel = _drives.where((d) => d.path == root).firstOrNull?.label ?? root;
    final rel = dir == root
        ? ''
        : (dir.startsWith('$root/') ? dir.substring(root.length + 1) : dir);
    final parts = rel.isEmpty ? const <String>[] : rel.split('/');

    final crumbs = <({String label, String path})>[
      (label: rootLabel, path: root),
      for (var i = 0; i < parts.length; i++)
        (
          label: parts[i],
          path: p.posix.joinAll([root, ...parts.take(i + 1)]),
        ),
    ];

    return SingleChildScrollView(
      scrollDirection: Axis.horizontal,
      child: Row(
        children: [
          for (var i = 0; i < crumbs.length; i++) ...[
            if (i > 0) Icon(Icons.chevron_right, size: 16, color: tokens.textMuted),
            TextButton(
              style: TextButton.styleFrom(
                minimumSize: const Size(0, 28),
                padding: const EdgeInsets.symmetric(horizontal: 6),
              ),
              onPressed: i == crumbs.length - 1 || _transferring
                  ? null
                  : () => unawaited(_openDirectory(crumbs[i].path)),
              child: Text(
                crumbs[i].label,
                style: i == crumbs.length - 1 ? tokens.bodyStrong : tokens.body,
              ),
            ),
          ],
        ],
      ),
    );
  }

  Widget _buildEntriesList(StudioTokens tokens) {
    final visible = _filteredEntries;
    return Container(
      decoration: BoxDecoration(
        color: tokens.surface1,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: tokens.borderSubtle),
      ),
      child: _loadingDir
          ? const Center(child: CircularProgressIndicator())
          : _error != null
          ? Center(
              child: Padding(
                padding: EdgeInsets.all(tokens.spaceLg),
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    Text(_error!, textAlign: TextAlign.center, style: tokens.body.copyWith(color: tokens.danger)),
                    SizedBox(height: tokens.spaceSm),
                    OutlinedButton.icon(
                      onPressed: () {
                        final dir = _currentDir;
                        if (dir != null) {
                          unawaited(_openDirectory(dir));
                        } else {
                          unawaited(_loadDrives());
                        }
                      },
                      icon: const Icon(Icons.refresh, size: 16),
                      label: const Text('Retry'),
                    ),
                  ],
                ),
              ),
            )
          : visible.isEmpty
          ? Center(
              child: Text(
                _entries.isEmpty ? 'This folder is empty.' : 'No matching files.',
                style: tokens.caption,
              ),
            )
          : ListView.separated(
              itemCount: visible.length,
              separatorBuilder: (_, _) => Divider(height: 1, color: tokens.borderSubtle),
              itemBuilder: (_, i) {
                final entry = visible[i];
                final checked = _selectedPaths.contains(entry.remotePath);
                return ListTile(
                  dense: true,
                  leading: entry.isDirectory
                      ? Icon(Icons.folder, color: tokens.accent, size: 22)
                      : Row(
                          mainAxisSize: MainAxisSize.min,
                          children: [
                            Checkbox(
                              value: checked,
                              onChanged: _transferring
                                  ? null
                                  : (v) => setState(() {
                                      if (v == true) {
                                        _selectedPaths.add(entry.remotePath);
                                      } else {
                                        _selectedPaths.remove(entry.remotePath);
                                      }
                                    }),
                            ),
                            Icon(_fileIcon(entry.name), color: tokens.textSecondary, size: 20),
                          ],
                        ),
                  title: Text(
                    entry.name,
                    maxLines: 1,
                    overflow: TextOverflow.ellipsis,
                    style: entry.isDirectory ? tokens.bodyStrong : tokens.body,
                  ),
                  subtitle: entry.isDirectory
                      ? null
                      : Text(_formatBytes(entry.sizeBytes), style: tokens.caption),
                  trailing: PopupMenuButton<String>(
                    enabled: !_transferring,
                    onSelected: (action) {
                      if (action == 'download') unawaited(_downloadFiles([entry]));
                      if (action == 'rename') unawaited(_renameEntry(entry));
                      if (action == 'delete') unawaited(_deleteEntry(entry));
                    },
                    itemBuilder: (_) => [
                      if (!entry.isDirectory)
                        const PopupMenuItem(value: 'download', child: Text('Download')),
                      const PopupMenuItem(value: 'rename', child: Text('Rename')),
                      PopupMenuItem(
                        value: 'delete',
                        child: Text('Delete', style: TextStyle(color: tokens.danger)),
                      ),
                    ],
                  ),
                  onTap: entry.isDirectory && !_transferring
                      ? () => unawaited(_openDirectory(entry.remotePath))
                      : null,
                );
              },
            ),
    );
  }
}

IconData _fileIcon(String name) {
  final lower = name.toLowerCase();
  if (lower.endsWith('.wav') || lower.endsWith('.aiff') || lower.endsWith('.flac') || lower.endsWith('.mp3')) {
    return Icons.audio_file_outlined;
  }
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

String _formatBytes(int bytes) {
  if (bytes < 1024) return '$bytes B';
  if (bytes < 1024 * 1024) return '${(bytes / 1024).toStringAsFixed(1)} KB';
  return '${(bytes / (1024 * 1024)).toStringAsFixed(2)} MB';
}
