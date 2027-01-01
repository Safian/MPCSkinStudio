// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:file_picker/file_picker.dart';
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../mpc/mpc_remote_models.dart';
import '../mpc/mpc_remote_stub.dart'
    if (dart.library.io) '../mpc/mpc_remote_projects.dart'
    as remote_mpc;
import '../platform/platform_info.dart';
import '../state/ui_effect_cubit.dart';
import '../studio_theme.dart';
import 'commander_host_bridge.dart';
import 'commander_widgets.dart';
import 'local_fs.dart' as local_fs;
import 'mpc_edit_sessions.dart';

enum _SortColumn { name, ext, size, modified }

enum _ViewMode { commander, list }

/// One side of the commander: either the MPC or this computer.
class _Pane {
  _Pane({required this.isMpc});

  final bool isMpc;
  String? dir;
  String? root;
  List<MpcFileEntry> entries = const [];
  bool loading = false;
  String? error;
  String query = '';
  String? activeSearchLabel;
  final Set<String> selected = <String>{};
  int? anchor;
  final TextEditingController filter = TextEditingController();

  List<MpcFileEntry> visibleEntries({
    required _SortColumn sortBy,
    required bool sortAsc,
    required bool showHidden,
  }) {
    final q = query.trim().toLowerCase();
    final filtered = <MpcFileEntry>[
      for (final e in entries)
        if ((showHidden || !e.name.startsWith('.')) && (q.isEmpty || e.name.toLowerCase().contains(q))) e,
    ];
    filtered.sort((a, b) {
      if (a.isDirectory != b.isDirectory) return a.isDirectory ? -1 : 1;
      int cmp;
      switch (sortBy) {
        case _SortColumn.name:
          cmp = a.name.toLowerCase().compareTo(b.name.toLowerCase());
        case _SortColumn.ext:
          final extA = a.isDirectory ? '' : p.extension(a.name).toLowerCase();
          final extB = b.isDirectory ? '' : p.extension(b.name).toLowerCase();
          cmp = extA.compareTo(extB);
          if (cmp == 0) cmp = a.name.toLowerCase().compareTo(b.name.toLowerCase());
        case _SortColumn.size:
          cmp = a.sizeBytes.compareTo(b.sizeBytes);
          if (cmp == 0) cmp = a.name.toLowerCase().compareTo(b.name.toLowerCase());
        case _SortColumn.modified:
          cmp = a.modifiedEpochSec.compareTo(b.modifiedEpochSec);
          if (cmp == 0) cmp = a.name.toLowerCase().compareTo(b.name.toLowerCase());
      }
      return sortAsc ? cmp : -cmp;
    });
    return filtered;
  }

  List<MpcFileEntry> get selectedEntries => [
    for (final e in entries)
      if (selected.contains(e.remotePath)) e,
  ];
}

class MpcFileBrowserScreen extends StatefulWidget {
  const MpcFileBrowserScreen({super.key, required this.endpoint, this.deviceTitle});

  final String endpoint;
  final String? deviceTitle;

  @override
  State<MpcFileBrowserScreen> createState() => _MpcFileBrowserScreenState();
}

class _PreviewTarget {
  _PreviewTarget({required this.name, required this.fromMpc, required this.sourcePath});
  final String name;
  final bool fromMpc;
  final String sourcePath;
  bool loading = true;
}

class _DragPayload {
  const _DragPayload({required this.source, required this.entries});
  final _Pane source;
  final List<MpcFileEntry> entries;
}

class _MpcFileBrowserScreenState extends State<MpcFileBrowserScreen> {
  final _Pane _mpc = _Pane(isMpc: true);
  final _Pane _mpc2 = _Pane(isMpc: true);
  final _Pane _local = _Pane(isMpc: false);
  bool _mpcActive = true;

  List<MpcDrive> _drives = const [];
  bool _loadingDrives = true;
  MpcTransportMode _mode = MpcTransportMode.unknown;
  List<({String label, String path})> _quickFolders = const [];

  String? _transferLabel;
  MpcTransferProgress? _progress;
  BatchCancelToken? _cancel;

  _PreviewTarget? _preview;
  CommanderAudioState _audio = const CommanderAudioState();
  Timer? _audioTimer;

  _SortColumn _sortBy = _SortColumn.name;
  bool _sortAsc = true;
  bool _showHidden = false;
  bool _dragMoves = false;
  bool _leftIsLocal = true;
  _ViewMode _viewMode = _ViewMode.commander;

  final FocusNode _focus = FocusNode(debugLabel: 'commander');
  final TextEditingController _searchController = TextEditingController();

  bool get _transferring => _cancel != null;
  _Pane get _leftPane => (isDesktop || _leftIsLocal) ? _local : _mpc2;
  _Pane get _activePane => _mpcActive ? _mpc : _leftPane;

  List<MpcFileEntry> _visible(_Pane pane) =>
      pane.visibleEntries(sortBy: _sortBy, sortAsc: _sortAsc, showHidden: _showHidden);

  void _toggleSort(_SortColumn column) {
    setState(() {
      if (_sortBy == column) {
        _sortAsc = !_sortAsc;
      } else {
        _sortBy = column;
        _sortAsc = column == _SortColumn.name || column == _SortColumn.ext;
      }
    });
  }

  @override
  void initState() {
    super.initState();
    unawaited(mpcEditSessions.loadPreferences());
    unawaited(_loadDrives());
    unawaited(_initLocal());
  }

  @override
  void dispose() {
    _audioTimer?.cancel();
    unawaited(commanderBridge.audioStop());
    _focus.dispose();
    _searchController.dispose();
    _mpc.filter.dispose();
    _mpc2.filter.dispose();
    _local.filter.dispose();
    super.dispose();
  }

  void _say(String message, {bool isError = false}) {
    if (!mounted) return;
    showStudioSnackBar(context, message, isError: isError);
  }

  // -- Loading -----------------------------------------------------------------

  Future<void> _initLocal() async {
    if (!local_fs.localFsSupported) return;
    final folders = await local_fs.localQuickFolders();
    if (!mounted) return;
    setState(() => _quickFolders = folders);
    if (folders.isNotEmpty) {
      final start = folders.firstWhere(
        (f) => f.label == (isDesktop ? 'Downloads' : 'App Files'),
        orElse: () => folders.first,
      );
      await _openDir(_local, start.path, root: isDesktop ? '/' : start.path);
    }
  }

  Future<void> _loadDrives() async {
    if (!remote_mpc.remoteMpcSupported) {
      setState(() => _loadingDrives = false);
      return;
    }
    setState(() {
      _loadingDrives = true;
      _mpc.error = null;
    });
    try {
      final drives = await remote_mpc.listMpcDrives(widget.endpoint);
      final mode = await remote_mpc.probeMpcTransport(widget.endpoint);
      if (!mounted) return;
      setState(() {
        _drives = drives;
        _mode = mode;
        _loadingDrives = false;
      });
      if (drives.isNotEmpty) {
        final current = _mpc.root;
        final keep = current != null ? drives.where((d) => d.path == current).firstOrNull : null;
        if (_mpc.dir != null && keep != null) {
          await _openDir(_mpc, _mpc.dir!, root: keep.path);
        } else {
          final start = await remote_mpc.resolveMpcStartDir(widget.endpoint, drives);
          if (!mounted) return;
          final targetRoot = start?.root ?? drives.first.path;
          final targetDir = start?.dir ?? targetRoot;
          await _openDir(_mpc, targetDir, root: targetRoot);
        }
        if (!isDesktop && _mpc2.dir == null) {
          final alt = drives.length > 1 ? drives[1] : drives.first;
          await _openDir(_mpc2, alt.path, root: alt.path);
        }
      }
    } catch (error) {
      if (!mounted) return;
      setState(() {
        _loadingDrives = false;
        _mpc.error = error.toString();
      });
    }
  }

  Future<void> _openDir(_Pane pane, String path, {String? root}) async {
    setState(() {
      pane.dir = path;
      if (root != null) pane.root = root;
      pane.loading = true;
      pane.error = null;
      pane.selected.clear();
      pane.anchor = null;
      pane.query = '';
      pane.activeSearchLabel = null;
      pane.filter.clear();
    });
    try {
      final entries = pane.isMpc
          ? await remote_mpc.listMpcDirectory(widget.endpoint, path)
          : await local_fs.listLocalDirectory(path);
      if (!mounted || pane.dir != path) return;
      final mode = pane.isMpc ? remote_mpc.getMpcTransportMode(widget.endpoint) : _mode;
      setState(() {
        pane.entries = entries;
        pane.loading = false;
        _mode = mode;
      });
    } catch (error) {
      if (!mounted || pane.dir != path) return;
      setState(() {
        pane.loading = false;
        pane.entries = const [];
        pane.error = error.toString();
      });
    }
  }

  Future<void> _runRecursiveSearch(
    _Pane pane,
    String query, {
    String? extension,
    int? minBytes,
    bool? includeHidden,
  }) async {
    final dir = pane.dir;
    if (dir == null || _transferring) return;
    final q = query.trim();
    final ext = (extension ?? '').trim();
    if (q.isEmpty && ext.isEmpty && (minBytes ?? 0) <= 0) {
      await _openDir(pane, dir);
      return;
    }
    setState(() {
      pane.loading = true;
      pane.error = null;
      pane.selected.clear();
      pane.anchor = null;
      pane.query = '';
      pane.activeSearchLabel = q.isNotEmpty ? q : '.$ext';
    });
    try {
      final showDot = includeHidden ?? _showHidden;
      final results = pane.isMpc
          ? await remote_mpc.searchMpcDirectory(
              widget.endpoint,
              dir,
              q,
              extension: ext,
              minBytes: minBytes,
              includeHidden: showDot,
            )
          : await local_fs.searchLocalDirectory(
              dir,
              q,
              extension: ext,
              minBytes: minBytes,
              includeHidden: showDot,
            );
      if (!mounted || pane.dir != dir) return;
      setState(() {
        pane.entries = results;
        pane.loading = false;
      });
    } catch (error) {
      if (!mounted || pane.dir != dir) return;
      setState(() {
        pane.loading = false;
        pane.error = error.toString();
      });
    }
  }

  Future<void> _showSearchPopup() async {
    final pane = _activePane;
    if (pane.dir == null) return;
    final nameCtrl = TextEditingController(text: _searchController.text);
    final extCtrl = TextEditingController();
    var minMb = 0;
    var includeHidden = _showHidden;
    final run = await showDialog<bool>(
      context: context,
      builder: (c) => StatefulBuilder(
        builder: (c, setLocal) => AlertDialog(
          title: Text('Search in ${p.basename(pane.dir!)} & subfolders'),
          content: SingleChildScrollView(
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                TextField(
                  controller: nameCtrl,
                  autofocus: true,
                  decoration: const InputDecoration(
                    labelText: 'File or folder name',
                    hintText: 'e.g. kick, bass, xpj',
                    border: OutlineInputBorder(),
                  ),
                ),
                const SizedBox(height: 10),
                TextField(
                  controller: extCtrl,
                  decoration: const InputDecoration(
                    labelText: 'Extension (optional)',
                    hintText: 'e.g. wav, xpj, xpm',
                    border: OutlineInputBorder(),
                  ),
                ),
                const SizedBox(height: 10),
                DropdownButtonFormField<int>(
                  initialValue: minMb,
                  decoration: const InputDecoration(labelText: 'Minimum file size', border: OutlineInputBorder()),
                  items: const [
                    DropdownMenuItem(value: 0, child: Text('Any size')),
                    DropdownMenuItem(value: 1, child: Text('>= 1 MB')),
                    DropdownMenuItem(value: 10, child: Text('>= 10 MB')),
                    DropdownMenuItem(value: 50, child: Text('>= 50 MB')),
                  ],
                  onChanged: (v) => setLocal(() => minMb = v ?? 0),
                ),
                CheckboxListTile(
                  contentPadding: EdgeInsets.zero,
                  value: includeHidden,
                  onChanged: (v) => setLocal(() => includeHidden = v ?? false),
                  title: const Text('Include hidden files (.*)'),
                ),
              ],
            ),
          ),
          actions: [
            TextButton(onPressed: () => Navigator.pop(c, false), child: const Text('Cancel')),
            FilledButton.icon(
              onPressed: () => Navigator.pop(c, true),
              icon: const Icon(Icons.search, size: 16),
              label: const Text('Search'),
            ),
          ],
        ),
      ),
    );
    if (run == true && mounted) {
      _searchController.text = nameCtrl.text.trim();
      await _runRecursiveSearch(
        pane,
        nameCtrl.text,
        extension: extCtrl.text,
        minBytes: minMb * 1024 * 1024,
        includeHidden: includeHidden,
      );
    }
    nameCtrl.dispose();
    extCtrl.dispose();
  }

  Future<void> _pickLocalFilesToPhonePane() async {
    if (_transferring) return;
    final result = await FilePicker.platform.pickFiles(allowMultiple: true);
    if (result == null || !mounted) return;
    final paths = [for (final f in result.files) if (f.path != null) f.path!];
    if (paths.isEmpty) return;
    final firstDir = p.dirname(paths.first);
    await _openDir(_local, firstDir, root: firstDir);
    if (!mounted) return;
    setState(() {
      _local.selected
        ..clear()
        ..addAll(paths);
    });
  }

  Future<void> _refresh(_Pane pane) async {
    final dir = pane.dir;
    if (dir == null) {
      if (pane.isMpc) await _loadDrives();
      return;
    }
    await _openDir(pane, dir);
  }

  bool _canGoUp(_Pane pane) {
    final dir = pane.dir, root = pane.root;
    if (dir == null || root == null) return false;
    if (pane.isMpc) return dir != root && dir.length > root.length;
    return p.dirname(dir) != dir;
  }

  void _goUp(_Pane pane) {
    if (!_canGoUp(pane) || pane.dir == null) return;
    final parent = pane.isMpc ? p.posix.dirname(pane.dir!) : p.dirname(pane.dir!);
    unawaited(_openDir(pane, parent));
  }

  Future<void> _chooseLocalFolder() async {
    final dir = await FilePicker.platform.getDirectoryPath(dialogTitle: 'Choose a folder on this computer');
    if (dir == null || !mounted) return;
    setState(() => _mpcActive = false);
    await _openDir(_local, dir, root: '/');
  }

  // -- Selection -----------------------------------------------------------------

  void _toggle(_Pane pane, List<MpcFileEntry> visible, int index, bool value) {
    final shift = HardwareKeyboard.instance.isShiftPressed;
    setState(() {
      _mpcActive = pane.isMpc;
      if (shift && pane.anchor != null && pane.anchor! < visible.length) {
        final a = pane.anchor! < index ? pane.anchor! : index;
        final b = pane.anchor! > index ? pane.anchor! : index;
        for (var i = a; i <= b; i++) {
          if (value) {
            pane.selected.add(visible[i].remotePath);
          } else {
            pane.selected.remove(visible[i].remotePath);
          }
        }
      } else if (value) {
        pane.selected.add(visible[index].remotePath);
      } else {
        pane.selected.remove(visible[index].remotePath);
      }
      pane.anchor = index;
    });
  }

  void _selectAll(_Pane pane) {
    setState(() {
      final all = _visible(pane).map((e) => e.remotePath).toSet();
      if (pane.selected.containsAll(all) && all.isNotEmpty) {
        pane.selected.clear();
      } else {
        pane.selected.addAll(all);
      }
    });
  }

  void _invertSelection(_Pane pane) {
    setState(() {
      final visible = _visible(pane).map((e) => e.remotePath).toSet();
      final next = <String>{};
      for (final path in visible) {
        if (!pane.selected.contains(path)) next.add(path);
      }
      pane.selected
        ..clear()
        ..addAll(next);
    });
  }

  Future<void> _openProjectRoot() async {
    if (_drives.isEmpty || _transferring) return;
    final start = await remote_mpc.resolveMpcStartDir(widget.endpoint, _drives);
    if (!mounted || start == null) return;
    await _openDir(_mpc, start.dir, root: start.root);
  }

  // -- Task runner -----------------------------------------------------------------

  Future<bool> _runTransfer(
    String label,
    Future<void> Function(BatchCancelToken token, void Function(MpcTransferProgress) onProgress) body,
  ) async {
    final token = BatchCancelToken();
    setState(() {
      _cancel = token;
      _transferLabel = label;
      _progress = null;
    });
    var ok = false;
    try {
      await body(token, (progress) {
        if (mounted) setState(() => _progress = progress);
      });
      ok = true;
    } on MpcTransferCancelled {
      _say('Transfer cancelled.');
    } catch (error) {
      _say(error.toString(), isError: true);
    } finally {
      if (mounted) {
        setState(() {
          _cancel = null;
          _transferLabel = null;
          _progress = null;
        });
      }
    }
    return ok;
  }

  Future<T?> _attempt<T>(Future<T> Function() body) async {
    try {
      return await body();
    } catch (error) {
      _say(error.toString(), isError: true);
      return null;
    }
  }

  // -- Transfers ---------------------------------------------------------------------

  Future<bool> _confirmOverwrite(List<String> names, _Pane target, String where) async {
    final existing = target.entries.map((e) => e.name.toLowerCase()).toSet();
    final clashes = [
      for (final n in names)
        if (existing.contains(n.toLowerCase())) n,
    ];
    if (clashes.isEmpty) return true;
    final shown = clashes.take(5).join(', ');
    final more = clashes.length > 5 ? ' and ${clashes.length - 5} more' : '';
    final answer = await confirmDialog(
      context,
      title: 'Replace existing items?',
      message: '$shown$more already exist${clashes.length == 1 ? 's' : ''} $where. Replace ${clashes.length == 1 ? 'it' : 'them'}?',
      confirmLabel: 'Replace',
      destructive: true,
      icon: Icons.warning_amber_rounded,
    );
    return answer != null;
  }

  Future<void> _uploadPaths(List<String> paths) async {
    final dir = _mpc.dir;
    if (dir == null || paths.isEmpty || _transferring) return;
    final names = [for (final path in paths) p.basename(path)];
    if (!await _confirmOverwrite(names, _mpc, 'in this MPC folder')) return;
    final ok = await _runTransfer(
      'Uploading',
      (token, onProgress) async {
        await remote_mpc.uploadLocalPathsToMpc(
          endpoint: widget.endpoint,
          targetDir: dir,
          localPaths: paths,
          onProgress: onProgress,
          cancelToken: token,
        );
      },
    );
    if (ok) _say('Upload finished.');
    await _refresh(_mpc);
  }

  Future<void> _uploadFromLocalPane() async {
    final selected = _local.selectedEntries;
    if (selected.isEmpty) {
      _say('Select files or folders on your computer first.');
      return;
    }
    await _uploadPaths([for (final e in selected) e.remotePath]);
  }

  Future<void> _uploadWithPicker({bool folder = false}) async {
    if (folder) {
      final dir = await FilePicker.platform.getDirectoryPath(dialogTitle: 'Choose a folder to upload');
      if (dir == null) return;
      await _uploadPaths([dir]);
      return;
    }
    final picked = await FilePicker.platform.pickFiles(allowMultiple: true);
    if (picked == null || !mounted) return;
    await _uploadPaths([
      for (final f in picked.files)
        if (f.path != null) f.path!,
    ]);
  }

  Future<void> _downloadSelected({List<MpcFileEntry>? only, bool shareOnly = false}) async {
    final entries = only ?? _mpc.selectedEntries;
    if (entries.isEmpty) {
      _say('Select files or folders on the MPC first.');
      return;
    }
    if (_transferring) return;
    String? destination;
    var refreshLocal = false;
    if (_isDual && _local.dir != null) {
      destination = _local.dir;
      refreshLocal = true;
      if (!await _confirmOverwrite([for (final e in entries) e.name], _local, 'in the local folder')) return;
    } else if (isDesktop) {
      destination = await FilePicker.platform.getDirectoryPath(dialogTitle: 'Choose download folder');
      if (destination == null) return;
    }
    var savedToFiles = false;
    final ok = await _runTransfer(
      destination != null || !shareOnly ? 'Downloading' : 'Preparing share',
      (token, onProgress) async {
        if (destination != null) {
          await remote_mpc.downloadMpcEntriesToLocal(
            endpoint: widget.endpoint,
            entries: entries,
            destinationDir: destination,
            onProgress: onProgress,
            cancelToken: token,
          );
        } else if (shareOnly) {
          await remote_mpc.downloadMpcEntriesForSharing(
            endpoint: widget.endpoint,
            entries: entries,
            onProgress: onProgress,
            cancelToken: token,
          );
        } else {
          savedToFiles = await remote_mpc.saveMpcEntriesToFiles(
            endpoint: widget.endpoint,
            entries: entries,
            onProgress: onProgress,
            cancelToken: token,
          );
        }
      },
    );
    if (ok) {
      if (destination != null) {
        _say('Download finished.');
      } else if (shareOnly) {
        _say('Prepared for sharing.');
      } else if (savedToFiles) {
        _say('Saved to Files.');
      }
    }
    if (refreshLocal) await _refresh(_local);
  }

  void _transferAcross() {
    if (_mpcActive) {
      unawaited(_downloadSelected());
    } else {
      unawaited(_uploadFromLocalPane());
    }
  }

  // -- File operations -----------------------------------------------------------------

  List<MpcFileEntry> _linkedProjectData(List<MpcFileEntry> selected, _Pane pane) {
    final names = {for (final e in pane.entries) e.name: e};
    final chosen = selected.map((e) => e.remotePath).toSet();
    final linked = <MpcFileEntry>[];
    for (final e in selected) {
      if (e.isDirectory || !e.name.toLowerCase().endsWith('.xpj')) continue;
      final sibling = names['${p.posix.basenameWithoutExtension(e.name)}_[ProjectData]'];
      if (sibling != null && sibling.isDirectory && !chosen.contains(sibling.remotePath)) linked.add(sibling);
    }
    return linked;
  }

  Future<bool> _confirmIfOpenOnMpc(List<MpcFileEntry> entries, String action) async {
    final files = [
      for (final e in entries)
        if (!e.isDirectory) e,
    ];
    if (files.isEmpty) return true;
    final results = await Future.wait([
      for (final f in files) remote_mpc.checkMpcOpenFile(widget.endpoint, f.remotePath),
    ]);
    final open = [
      for (var i = 0; i < files.length; i++)
        if (results[i]) files[i].name,
    ];
    if (open.isEmpty || !mounted) return true;
    final answer = await confirmDialog(
      context,
      title: 'The MPC is using this file',
      message:
          '${open.take(3).join(', ')}${open.length > 3 ? ' and ${open.length - 3} more' : ''} '
          '${open.length == 1 ? 'is' : 'are'} open in the MPC app right now. $action may break the open project or be '
          'overwritten when the MPC saves.',
      confirmLabel: 'Continue anyway',
      destructive: true,
      icon: Icons.warning_amber_rounded,
    );
    return answer != null;
  }

  Future<void> _newFolder(_Pane pane) async {
    final dir = pane.dir;
    if (dir == null || _transferring) return;
    final name = await promptName(context, title: 'New folder', hint: 'Folder name', confirmLabel: 'Create');
    if (name == null || !mounted) return;
    final ok = await _attempt(() async {
      if (pane.isMpc) {
        await remote_mpc.createMpcDirectory(widget.endpoint, dir, name);
      } else {
        await local_fs.createLocalDirectory(dir, name);
      }
      return true;
    });
    if (ok == true) {
      _say('Created folder "$name".');
      await _refresh(pane);
    }
  }

  Future<void> _rename(_Pane pane, MpcFileEntry entry) async {
    if (_transferring) return;
    final newName = await promptName(
      context,
      title: 'Rename ${entry.isDirectory ? 'folder' : 'file'}',
      initialValue: entry.name,
      hint: 'New name',
      confirmLabel: 'Rename',
    );
    if (newName == null || newName == entry.name || !mounted) return;
    var includeData = false;
    if (pane.isMpc) {
      final linked = _linkedProjectData([entry], pane);
      if (linked.isNotEmpty) {
        final answer = await confirmDialog(
          context,
          title: 'Rename linked project data?',
          message: 'This project has a data folder "${linked.first.name}". Rename it as well so the project keeps working.',
          confirmLabel: 'Rename',
          checkboxLabel: 'Also rename "${linked.first.name}"',
        );
        if (answer == null) return;
        includeData = answer.checked;
      }
      if (!await _confirmIfOpenOnMpc([entry], 'Renaming')) return;
    }
    final ok = await _attempt(() async {
      if (pane.isMpc) {
        await remote_mpc.renameMpcEntry(widget.endpoint, entry.remotePath, newName, includeProjectData: includeData);
      } else {
        await local_fs.renameLocalEntry(entry.remotePath, newName);
      }
      return true;
    });
    if (ok == true) {
      _say('Renamed to "$newName".');
      await _refresh(pane);
    }
  }

  Future<void> _delete(_Pane pane, List<MpcFileEntry> entries) async {
    if (entries.isEmpty || _transferring) return;
    final linked = pane.isMpc ? _linkedProjectData(entries, pane) : const <MpcFileEntry>[];
    final label = entries.length == 1 ? '"${entries.first.name}"' : '${entries.length} items';
    final answer = await confirmDialog(
      context,
      title: 'Delete $label?',
      message: pane.isMpc
          ? 'This permanently deletes ${entries.length == 1 ? 'it' : 'them'} from the MPC drive. Folders are deleted with everything inside.'
          : 'This permanently deletes ${entries.length == 1 ? 'it' : 'them'} from your computer. Folders are deleted with everything inside.',
      confirmLabel: 'Delete',
      destructive: true,
      icon: Icons.delete_outline,
      checkboxLabel: linked.isEmpty ? null : 'Also delete linked folder ${linked.map((e) => e.name).join(', ')}',
    );
    if (answer == null || !mounted) return;
    if (pane.isMpc && !await _confirmIfOpenOnMpc(entries, 'Deleting')) return;
    final ok = await _attempt(() async {
      if (pane.isMpc) {
        await remote_mpc.deleteMpcEntries(widget.endpoint, entries, includeProjectData: linked.isNotEmpty && answer.checked);
      } else {
        await local_fs.deleteLocalEntries(entries);
      }
      return true;
    });
    if (ok == true) {
      _say('Deleted $label.');
      await _refresh(pane);
    }
  }

  Future<void> _executeMpcMoveOrCopy(
    _Pane sourcePane,
    List<MpcFileEntry> entries,
    String dest, {
    required bool move,
    _Pane? refreshAlso,
  }) async {
    if (entries.isEmpty || _transferring) return;
    if (sourcePane.dir == dest) return;
    var includeData = false;
    if (move) {
      final linked = _linkedProjectData(entries, sourcePane);
      if (linked.isNotEmpty) {
        final answer = await confirmDialog(
          context,
          title: 'Move linked project data?',
          message: 'This project has a data folder "${linked.first.name}". Move it too so the project keeps working.',
          confirmLabel: 'Move',
          checkboxLabel: 'Also move "${linked.first.name}"',
        );
        if (answer == null) return;
        includeData = answer.checked;
      }
      if (!await _confirmIfOpenOnMpc(entries, 'Moving')) return;
    }
    final ok = await _attempt(() async {
      if (move) {
        await remote_mpc.moveMpcEntries(widget.endpoint, entries, dest, includeProjectData: includeData);
      } else {
        await remote_mpc.copyMpcEntries(widget.endpoint, entries, dest);
      }
      return true;
    });
    if (ok == true) {
      _say('${move ? 'Moved' : 'Copied'} ${entries.length} item${entries.length == 1 ? '' : 's'}.');
      await _refresh(sourcePane);
      if (refreshAlso != null && refreshAlso != sourcePane) {
        await _refresh(refreshAlso);
      }
    }
  }

  Future<void> _moveOrCopy(List<MpcFileEntry> entries, {required bool move}) async {
    if (entries.isEmpty || _transferring || _drives.isEmpty) return;
    final pane = _activePane;
    final dest = await showMpcFolderPicker(
      context,
      endpoint: widget.endpoint,
      drives: _drives,
      startDir: pane.dir ?? _drives.first.path,
      title: move ? 'Move to…' : 'Copy to…',
    );
    if (dest == null || !mounted) return;
    await _executeMpcMoveOrCopy(pane, entries, dest, move: move);
  }

  Future<void> _handleDrop(_DragPayload payload, _Pane targetPane, String targetDir) async {
    if (_transferring) return;
    if (payload.source.isMpc && targetPane.isMpc) {
      await _executeMpcMoveOrCopy(
        payload.source,
        payload.entries,
        targetDir,
        move: _dragMoves,
        refreshAlso: targetPane,
      );
      return;
    }
    if (!payload.source.isMpc && targetPane.isMpc) {
      await _uploadPaths([for (final e in payload.entries) e.remotePath]);
      return;
    }
    if (payload.source.isMpc && !targetPane.isMpc) {
      await _downloadSelected(only: payload.entries);
    }
  }

  // -- Edit with live sync -----------------------------------------------------------------

  Future<void> _edit(MpcFileEntry entry, {String? appPath}) async {
    if (entry.isDirectory || !isDesktop) return;
    if (!await _confirmIfOpenOnMpc([entry], 'Editing')) return;
    try {
      await mpcEditSessions.openForEdit(endpoint: widget.endpoint, entry: entry, appPath: appPath);
      _say('Opened "${entry.name}". Save it in the editor and it goes back to the MPC.');
    } catch (error) {
      _say(error.toString(), isError: true);
    }
  }

  Future<void> _openWith(MpcFileEntry entry) async {
    if (entry.isDirectory) return;
    final choice = await showOpenWithDialog(context, entry.name);
    if (choice == null || !mounted) return;
    if (choice.remember) await mpcEditSessions.setPreferredEditor(choice.app.path);
    await _edit(entry, appPath: choice.app.path);
  }

  // -- Audio preview -----------------------------------------------------------------

  Future<void> _previewEntry(MpcFileEntry entry, {required bool fromMpc}) async {
    final current = _preview;
    if (current != null && current.sourcePath == entry.remotePath && current.fromMpc == fromMpc && !current.loading) {
      await _togglePreview();
      return;
    }
    await commanderBridge.audioStop();
    final target = _PreviewTarget(name: entry.name, fromMpc: fromMpc, sourcePath: entry.remotePath);
    setState(() {
      _preview = target;
      _audio = const CommanderAudioState();
    });
    try {
      final path = fromMpc
          ? await remote_mpc.prepareMpcPreviewFile(endpoint: widget.endpoint, entry: entry)
          : entry.remotePath;
      if (!mounted || _preview != target) return;
      final duration = await commanderBridge.audioPlay(path);
      target.loading = false;
      _audioTimer?.cancel();
      _audioTimer = Timer.periodic(const Duration(milliseconds: 250), (_) => unawaited(_pollAudio()));
      setState(() => _audio = CommanderAudioState(playing: true, durationMs: duration, filePath: path));
    } catch (error) {
      if (!mounted || _preview != target) return;
      setState(() => _preview = null);
      _say(error.toString(), isError: true);
    }
  }

  Future<void> _pollAudio() async {
    final target = _preview;
    if (target == null || target.loading) return;
    try {
      final state = await commanderBridge.audioState();
      if (!mounted || _preview != target) return;
      setState(() => _audio = state);
    } catch (_) {}
  }

  Future<void> _togglePreview() async {
    final target = _preview;
    if (target == null || target.loading) return;
    final state = await commanderBridge.audioState();
    if (state.playing) {
      await commanderBridge.audioPause();
    } else if (state.durationMs > 0 && state.positionMs >= state.durationMs - 200 && state.filePath != null) {
      await commanderBridge.audioPlay(state.filePath!);
    } else if (state.filePath == null) {
      return;
    } else {
      await commanderBridge.audioResume();
    }
    await _pollAudio();
  }

  Future<void> _stopPreview() async {
    _audioTimer?.cancel();
    await commanderBridge.audioStop();
    if (mounted) {
      setState(() {
        _preview = null;
        _audio = const CommanderAudioState();
      });
    }
  }

  // -- Keyboard -----------------------------------------------------------------

  bool get _isDual {
    final size = MediaQuery.sizeOf(context);
    if (isDesktop) return size.width >= 900 && local_fs.localFsSupported;
    return size.width >= 700 && size.width > size.height;
  }

  KeyEventResult _onKey(FocusNode node, KeyEvent event) {
    if (event is! KeyDownEvent) return KeyEventResult.ignored;
    final typing = FocusManager.instance.primaryFocus?.context?.widget is EditableText;
    final key = event.logicalKey;
    final pane = _activePane;
    final selected = pane.selectedEntries;
    if (key == LogicalKeyboardKey.tab && _isDual && !typing) {
      setState(() => _mpcActive = !_mpcActive);
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.backspace && !typing && _canGoUp(pane) && !_transferring) {
      _goUp(pane);
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.escape && !typing) {
      if (pane.selected.isNotEmpty) {
        setState(pane.selected.clear);
        return KeyEventResult.handled;
      }
      if (_preview != null) {
        unawaited(_stopPreview());
        return KeyEventResult.handled;
      }
    }
    if ((key == LogicalKeyboardKey.space || key == LogicalKeyboardKey.f3) && !typing) {
      final audio = selected.where((e) => !e.isDirectory && isMpcAudioFile(e.name)).firstOrNull;
      if (audio != null) {
        unawaited(_previewEntry(audio, fromMpc: pane.isMpc));
      } else if (_preview != null) {
        unawaited(_togglePreview());
      }
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.f4 && pane.isMpc) {
      final file = selected.where((e) => !e.isDirectory).firstOrNull;
      if (file != null) unawaited(_edit(file));
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.f5 && _isDual) {
      _transferAcross();
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.f6 && selected.length == 1) {
      unawaited(_rename(pane, selected.first));
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.f7) {
      unawaited(_newFolder(pane));
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.f8 && selected.isNotEmpty) {
      unawaited(_delete(pane, selected));
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.keyA &&
        (HardwareKeyboard.instance.isMetaPressed || HardwareKeyboard.instance.isControlPressed) &&
        !typing) {
      _selectAll(pane);
      return KeyEventResult.handled;
    }
    return KeyEventResult.ignored;
  }

  // -- UI -----------------------------------------------------------------

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final colours = Theme.of(context).colorScheme;
    final dual = _isDual;

    final scaffold = Scaffold(
      backgroundColor: colours.surfaceContainerLow,
      appBar: AppBar(
        toolbarHeight: !isDesktop && dual ? 40 : null,
        centerTitle: false,
        title: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            const Text('File Commander', style: TextStyle(fontSize: 16, fontWeight: FontWeight.w700)),
            Text(widget.deviceTitle ?? widget.endpoint, style: tokens.caption),
          ],
        ),
        actions: [
          if (!isDesktop) ...[
            IconButton(
              tooltip: 'Search in folder & subfolders',
              onPressed: _transferring ? null : () => unawaited(_showSearchPopup()),
              icon: const Icon(Icons.search, size: 20),
            ),
            if (dual)
              TextButton.icon(
                style: TextButton.styleFrom(
                  padding: const EdgeInsets.symmetric(horizontal: 8),
                  minimumSize: const Size(0, 32),
                  foregroundColor: _dragMoves ? tokens.warning : tokens.accent,
                ),
                onPressed: _transferring ? null : () => setState(() => _dragMoves = !_dragMoves),
                icon: Icon(
                  _dragMoves ? Icons.drive_file_move_outlined : Icons.content_copy_outlined,
                  size: 16,
                ),
                label: Text(_dragMoves ? 'Move' : 'Copy', style: const TextStyle(fontSize: 12, fontWeight: FontWeight.w600)),
              ),
            _buildMobileAppBarMenu(tokens),
          ],
          if (remote_mpc.remoteMpcSupported && !dual) ...[
            PopupMenuButton<String>(
              tooltip: 'Upload',
              enabled: _mpc.dir != null && !_transferring,
              icon: const Icon(Icons.upload_file_outlined, size: 20),
              onSelected: (v) => unawaited(_uploadWithPicker(folder: v == 'folder')),
              itemBuilder: (_) => [
                const PopupMenuItem(value: 'files', child: Text('Upload files…')),
                if (isDesktop) const PopupMenuItem(value: 'folder', child: Text('Upload folder…')),
              ],
            ),
            IconButton(
              tooltip: 'New folder',
              onPressed: _mpc.dir == null || _transferring ? null : () => unawaited(_newFolder(_mpc)),
              icon: const Icon(Icons.create_new_folder_outlined, size: 20),
            ),
          ],
          IconButton(
            tooltip: 'Refresh',
            onPressed: _transferring
                ? null
                : () {
                    unawaited(_refresh(_mpc));
                    if (dual) unawaited(_refresh(_leftPane));
                  },
            icon: const Icon(Icons.refresh, size: 20),
          ),
          const SizedBox(width: 8),
        ],
      ),
      body: Focus(
        focusNode: _focus,
        autofocus: true,
        onKeyEvent: _onKey,
        child: SafeArea(
          child: !remote_mpc.remoteMpcSupported
              ? Center(
                  child: Padding(
                    padding: EdgeInsets.all(tokens.spaceXl),
                    child: Text('The MPC File Commander requires the desktop or mobile app.', style: tokens.body),
                  ),
                )
              : LayoutBuilder(
                  builder: (context, bounds) {
                    final hPad = bounds.maxWidth < 600 ? 10.0 : (dual && !isDesktop ? 10.0 : 24.0);
                    return Padding(
                      padding: EdgeInsets.fromLTRB(hPad, dual && !isDesktop ? 4 : 8, hPad, dual && !isDesktop ? 4 : 8),
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.stretch,
                        children: [
                          if (isDesktop) ...[
                            _buildCommanderMenuBar(tokens, dual),
                            SizedBox(height: tokens.spaceXs),
                          ],
                          Expanded(
                            child: dual
                                ? Row(
                                    crossAxisAlignment: CrossAxisAlignment.stretch,
                                    children: [
                                      Expanded(child: _buildPane(_leftPane, dual: true)),
                                      _buildCentreButtons(tokens),
                                      Expanded(child: _buildPane(_mpc, dual: true)),
                                    ],
                                  )
                                : _buildPane(_mpc, dual: false),
                          ),
                          SizedBox(height: tokens.spaceXs),
                          EditSessionsBar(endpoint: widget.endpoint, onMessage: _say),
                          if (_preview != null) ...[
                            AudioPreviewBar(
                              name: _preview!.name,
                              fromMpc: _preview!.fromMpc,
                              loading: _preview!.loading,
                              state: _audio,
                              onToggle: () => unawaited(_togglePreview()),
                              onStop: () => unawaited(_stopPreview()),
                              onSeek: (ms) => unawaited(commanderBridge.audioSeek(ms).then((_) => _pollAudio())),
                            ),
                            SizedBox(height: tokens.spaceXs),
                          ],
                          if (_transferring) ...[
                            TransferBar(
                              label: _transferLabel ?? 'Working',
                              progress: _progress,
                              onCancel: () => _cancel?.cancel(),
                            ),
                            SizedBox(height: tokens.spaceXs),
                          ],
                          _buildFunctionBar(tokens, dual),
                        ],
                      ),
                    );
                  },
                ),
        ),
      ),
    );
    if (!isMacOs) return scaffold;
    return PlatformMenuBar(
      menus: _buildMacMenus(),
      child: scaffold,
    );
  }

  List<PlatformMenuItem> _buildMacMenus() {
    final pane = _activePane;
    final selected = pane.selectedEntries;
    final singleAudio = selected.length == 1 && !selected.first.isDirectory && isMpcAudioFile(selected.first.name);
    final oneFile = selected.length == 1 && !selected.first.isDirectory;
    return [
      PlatformMenu(
        label: 'TUISkinDeck',
        menus: [
          if (PlatformProvidedMenuItem.hasMenu(PlatformProvidedMenuItemType.about))
            const PlatformProvidedMenuItem(type: PlatformProvidedMenuItemType.about),
          if (PlatformProvidedMenuItem.hasMenu(PlatformProvidedMenuItemType.quit))
            const PlatformProvidedMenuItem(type: PlatformProvidedMenuItemType.quit),
        ],
      ),
      PlatformMenu(
        label: 'Files',
        menus: [
          PlatformMenuItemGroup(
            members: [
              PlatformMenuItem(
                label: 'Play / Preview',
                shortcut: const SingleActivator(LogicalKeyboardKey.f3),
                onSelected: singleAudio && !_transferring
                    ? () => unawaited(_previewEntry(selected.first, fromMpc: pane.isMpc))
                    : null,
              ),
              PlatformMenuItem(
                label: 'Edit on Mac (auto-save to MPC)',
                shortcut: const SingleActivator(LogicalKeyboardKey.f4),
                onSelected: pane.isMpc && oneFile && !_transferring ? () => unawaited(_edit(selected.first)) : null,
              ),
            ],
          ),
          PlatformMenuItemGroup(
            members: [
              PlatformMenuItem(
                label: pane.isMpc ? 'Copy to…' : 'Upload to MPC',
                shortcut: const SingleActivator(LogicalKeyboardKey.f5),
                onSelected: selected.isNotEmpty && !_transferring
                    ? () => unawaited(
                        pane.isMpc ? _moveOrCopy(selected, move: false) : _uploadFromLocalPane(),
                      )
                    : null,
              ),
              PlatformMenuItem(
                label: 'Move to…',
                onSelected: pane.isMpc && selected.isNotEmpty && !_transferring
                    ? () => unawaited(_moveOrCopy(selected, move: true))
                    : null,
              ),
              PlatformMenuItem(
                label: 'Download selected',
                onSelected: pane.isMpc && selected.isNotEmpty && !_transferring
                    ? () => unawaited(_downloadSelected(only: selected))
                    : null,
              ),
              PlatformMenuItem(
                label: 'Rename',
                shortcut: const SingleActivator(LogicalKeyboardKey.f6),
                onSelected: selected.length == 1 && !_transferring
                    ? () => unawaited(_rename(pane, selected.first))
                    : null,
              ),
              PlatformMenuItem(
                label: 'Delete',
                shortcut: const SingleActivator(LogicalKeyboardKey.f8),
                onSelected: selected.isNotEmpty && !_transferring
                    ? () => unawaited(_delete(pane, selected))
                    : null,
              ),
            ],
          ),
          PlatformMenuItemGroup(
            members: [
              PlatformMenuItem(
                label: 'New folder',
                shortcut: const SingleActivator(LogicalKeyboardKey.f7),
                onSelected: pane.dir != null && !_transferring ? () => unawaited(_newFolder(pane)) : null,
              ),
              PlatformMenuItem(
                label: 'Upload files…',
                onSelected: _mpc.dir != null && !_transferring ? () => unawaited(_uploadWithPicker(folder: false)) : null,
              ),
              PlatformMenuItem(
                label: 'Upload folder…',
                onSelected: _mpc.dir != null && !_transferring ? () => unawaited(_uploadWithPicker(folder: true)) : null,
              ),
              PlatformMenuItem(
                label: 'Search in folder & subfolders…',
                shortcut: const SingleActivator(LogicalKeyboardKey.keyF, meta: true),
                onSelected: pane.dir != null && !_transferring ? () => unawaited(_showSearchPopup()) : null,
              ),
            ],
          ),
        ],
      ),
      PlatformMenu(
        label: 'Mark',
        menus: [
          PlatformMenuItem(
            label: 'Select All',
            shortcut: const SingleActivator(LogicalKeyboardKey.keyA, meta: true),
            onSelected: () => _selectAll(pane),
          ),
          PlatformMenuItem(
            label: 'Deselect All',
            onSelected: pane.selected.isNotEmpty ? () => setState(pane.selected.clear) : null,
          ),
          PlatformMenuItem(
            label: 'Invert Selection',
            onSelected: () => _invertSelection(pane),
          ),
        ],
      ),
      PlatformMenu(
        label: 'View',
        menus: [
          PlatformMenuItemGroup(
            members: [
              PlatformMenuItem(
                label: _viewMode == _ViewMode.commander ? '✓ Commander Table' : 'Commander Table',
                onSelected: () => setState(() => _viewMode = _ViewMode.commander),
              ),
              PlatformMenuItem(
                label: _viewMode == _ViewMode.list ? '✓ Compact List' : 'Compact List',
                onSelected: () => setState(() => _viewMode = _ViewMode.list),
              ),
            ],
          ),
          PlatformMenuItemGroup(
            members: [
              PlatformMenuItem(
                label: _sortBy == _SortColumn.name ? '✓ Sort by Name' : 'Sort by Name',
                onSelected: () => _toggleSort(_SortColumn.name),
              ),
              PlatformMenuItem(
                label: _sortBy == _SortColumn.ext ? '✓ Sort by Extension' : 'Sort by Extension',
                onSelected: () => _toggleSort(_SortColumn.ext),
              ),
              PlatformMenuItem(
                label: _sortBy == _SortColumn.size ? '✓ Sort by Size' : 'Sort by Size',
                onSelected: () => _toggleSort(_SortColumn.size),
              ),
              PlatformMenuItem(
                label: _sortBy == _SortColumn.modified ? '✓ Sort by Date' : 'Sort by Date',
                onSelected: () => _toggleSort(_SortColumn.modified),
              ),
            ],
          ),
          PlatformMenuItemGroup(
            members: [
              PlatformMenuItem(
                label: _showHidden ? '✓ Show Hidden Files (.* / ._*)' : 'Show Hidden Files (.* / ._*)',
                onSelected: () => setState(() => _showHidden = !_showHidden),
              ),
              PlatformMenuItem(
                label: _dragMoves ? '✓ Drag & Drop Moves (instead of Copy)' : 'Drag & Drop Moves (instead of Copy)',
                onSelected: () => setState(() => _dragMoves = !_dragMoves),
              ),
            ],
          ),
        ],
      ),
      PlatformMenu(
        label: 'Drives',
        menus: [
          PlatformMenuItemGroup(
            members: [
              PlatformMenuItem(
                label: 'User Projects Folder',
                onSelected: _drives.isNotEmpty && !_transferring ? () => unawaited(_openProjectRoot()) : null,
              ),
              PlatformMenuItem(
                label: 'Rescan MPC Drives',
                onSelected: !_transferring ? () => unawaited(_loadDrives()) : null,
              ),
            ],
          ),
          if (_drives.isNotEmpty)
            PlatformMenuItemGroup(
              members: [
                for (final d in _drives)
                  PlatformMenuItem(
                    label: _mpc.root == d.path ? '✓ ${_driveText(d)}' : _driveText(d),
                    onSelected: !_transferring ? () => unawaited(_openDir(_mpc, d.path, root: d.path)) : null,
                  ),
              ],
            ),
        ],
      ),
    ];
  }

  Widget _buildCentreButtons(StudioTokens tokens) {
    if (!isDesktop && !_leftIsLocal) {
      final modeLabel = _dragMoves ? 'Move' : 'Copy';
      return Padding(
        padding: EdgeInsets.symmetric(horizontal: tokens.spaceXs),
        child: Column(
          mainAxisAlignment: MainAxisAlignment.center,
          children: [
            IconButton.filledTonal(
              tooltip: '$modeLabel selected to right MPC pane',
              onPressed: _transferring || _mpc2.selectedEntries.isEmpty || _mpc.dir == null
                  ? null
                  : () => unawaited(
                      _executeMpcMoveOrCopy(
                        _mpc2,
                        _mpc2.selectedEntries,
                        _mpc.dir!,
                        move: _dragMoves,
                        refreshAlso: _mpc,
                      ),
                    ),
              icon: const Icon(Icons.arrow_forward, size: 18),
            ),
            SizedBox(height: tokens.spaceSm),
            IconButton.filledTonal(
              tooltip: '$modeLabel selected to left MPC pane',
              onPressed: _transferring || _mpc.selectedEntries.isEmpty || _mpc2.dir == null
                  ? null
                  : () => unawaited(
                      _executeMpcMoveOrCopy(
                        _mpc,
                        _mpc.selectedEntries,
                        _mpc2.dir!,
                        move: _dragMoves,
                        refreshAlso: _mpc2,
                      ),
                    ),
              icon: const Icon(Icons.arrow_back, size: 18),
            ),
          ],
        ),
      );
    }
    return Padding(
      padding: EdgeInsets.symmetric(horizontal: isDesktop ? tokens.spaceSm : tokens.spaceXs),
      child: Column(
        mainAxisAlignment: MainAxisAlignment.center,
        children: [
          IconButton.filledTonal(
            tooltip: 'Upload selected to the MPC (F5)',
            onPressed: _transferring ? null : () => unawaited(_uploadFromLocalPane()),
            icon: Icon(Icons.arrow_forward, size: isDesktop ? 22 : 18),
          ),
          SizedBox(height: tokens.spaceSm),
          IconButton.filledTonal(
            tooltip: 'Download selected to ${isDesktop ? 'this computer' : 'Phone'} (F5)',
            onPressed: _transferring ? null : () => unawaited(_downloadSelected()),
            icon: Icon(Icons.arrow_back, size: isDesktop ? 22 : 18),
          ),
        ],
      ),
    );
  }

  Widget _buildPane(_Pane pane, {required bool dual}) {
    final tokens = context.studio;
    final active = dual && pane == _activePane;
    return DragTarget<_DragPayload>(
      onWillAcceptWithDetails: (details) =>
          !_transferring && pane.dir != null && details.data.source != pane,
      onAcceptWithDetails: (details) {
        final dir = pane.dir;
        if (dir != null) unawaited(_handleDrop(details.data, pane, dir));
      },
      builder: (context, candidateData, rejectedData) {
        final hovering = candidateData.isNotEmpty;
        return Listener(
          onPointerDown: (_) {
            if (dual && _activePane != pane) setState(() => _mpcActive = (pane == _mpc));
          },
          child: Container(
            decoration: BoxDecoration(
              color: hovering ? tokens.accent.withValues(alpha: 0.06) : tokens.surface1,
              borderRadius: BorderRadius.circular(tokens.radiusMd),
              border: Border.all(
                color: hovering ? tokens.success : tokens.borderSubtle,
                width: hovering ? 1.6 : 1,
              ),
            ),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                _buildPaneHeader(pane, tokens, active: active),
                _buildNavRow(pane, tokens),
                if (pane.selected.isNotEmpty) _buildSelectionBar(pane, tokens, dual),
                Divider(height: 1, color: tokens.borderSubtle),
                Expanded(child: _buildEntries(pane, tokens)),
                _buildPaneStatusBar(pane, tokens),
              ],
            ),
          ),
        );
      },
    );
  }

  Widget _buildPaneStatusBar(_Pane pane, StudioTokens tokens) {
    if (pane.dir == null || pane.loading) return const SizedBox.shrink();
    final visible = _visible(pane);
    final dirs = visible.where((e) => e.isDirectory).length;
    final files = visible.length - dirs;
    final totalBytes = visible.fold<int>(0, (sum, e) => sum + (e.isDirectory ? 0 : e.sizeBytes));
    final sel = pane.selectedEntries;
    final selBytes = sel.fold<int>(0, (sum, e) => sum + (e.isDirectory ? 0 : e.sizeBytes));

    final summary = sel.isNotEmpty
        ? '${sel.length} selected (${formatBytes(selBytes)})'
        : '$dirs folder${dirs == 1 ? '' : 's'} · $files file${files == 1 ? '' : 's'}'
            '${files > 0 ? ' (${formatBytes(totalBytes)})' : ''}';

    return Container(
      padding: EdgeInsets.symmetric(horizontal: tokens.spaceMd, vertical: 5),
      decoration: BoxDecoration(
        color: tokens.surface2.withValues(alpha: 0.45),
        border: Border(top: BorderSide(color: tokens.borderSubtle)),
        borderRadius: BorderRadius.vertical(bottom: Radius.circular(tokens.radiusMd)),
      ),
      child: Row(
        children: [
          Expanded(
            child: Text(
              summary,
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
              style: tokens.caption.copyWith(
                fontFeatures: const [FontFeature.tabularFigures()],
                color: sel.isNotEmpty ? tokens.accent : tokens.textSecondary,
                fontWeight: sel.isNotEmpty ? FontWeight.w600 : FontWeight.w400,
              ),
            ),
          ),
          if (!_showHidden && pane.entries.length > visible.length && pane.query.isEmpty)
            Text(
              '${pane.entries.length - visible.length} hidden',
              style: tokens.caption.copyWith(color: tokens.textMuted),
            ),
        ],
      ),
    );
  }

  String _driveText(MpcDrive d) {
    final free = d.freeBytes;
    return free == null ? d.label : '${d.label} · ${formatBytes(free)} free';
  }

  Widget _buildPaneHeader(_Pane pane, StudioTokens tokens, {bool active = false}) {
    final isLeftOnMobile = !isDesktop && pane != _mpc;
    final mpcName = widget.deviceTitle ?? 'MPC';
    final paneLabel = pane.isMpc ? mpcName : (isDesktop ? 'This computer' : 'Phone');
    return Padding(
      padding: EdgeInsets.fromLTRB(tokens.spaceSm, 4, tokens.spaceSm, 0),
      child: SingleChildScrollView(
        scrollDirection: Axis.horizontal,
        child: Row(
          children: [
            if (active)
              Container(
                width: 6,
                height: 6,
                margin: const EdgeInsets.only(right: 5),
                decoration: BoxDecoration(color: tokens.accent, shape: BoxShape.circle),
              ),
            Icon(
              pane.isMpc ? Icons.storage_outlined : (isDesktop ? Icons.computer_outlined : Icons.smartphone_outlined),
              size: 16,
              color: active ? tokens.accent : tokens.textSecondary,
            ),
            const SizedBox(width: 5),
            Text(
              paneLabel,
              style: tokens.bodyStrong.copyWith(
                fontSize: 12.5,
                color: active ? tokens.accent : tokens.textPrimary,
              ),
            ),
            if (isLeftOnMobile) ...[
              const SizedBox(width: 6),
              ActionChip(
                visualDensity: const VisualDensity(horizontal: -2, vertical: -4),
                label: Text(_leftIsLocal ? 'Switch to MPC' : 'Switch to Phone', style: tokens.caption),
                onPressed: _transferring
                    ? null
                    : () => setState(() {
                        _leftIsLocal = !_leftIsLocal;
                        _mpcActive = false;
                      }),
              ),
            ],
            SizedBox(width: tokens.spaceXs),
            if (pane.isMpc) ...[
              if (_loadingDrives)
                const SizedBox(width: 14, height: 14, child: CircularProgressIndicator(strokeWidth: 2))
              else if (_drives.isEmpty)
                Text('No mounted drives found', style: tokens.caption)
              else
                for (final drive in _drives) ...[
                  ChoiceChip(
                    visualDensity: const VisualDensity(horizontal: -2, vertical: -3),
                    label: Text(_driveText(drive), style: tokens.caption),
                    selected: pane.root == drive.path,
                    onSelected: _transferring ? null : (_) => unawaited(_openDir(pane, drive.path, root: drive.path)),
                  ),
                  const SizedBox(width: 4),
                ],
              if (_mode != MpcTransportMode.unknown)
                Tooltip(
                  message: _mode == MpcTransportMode.sftp
                      ? 'Files move over SFTP.'
                      : 'This MPC has no SFTP service, so files move over the SSH shell instead. Everything still works.',
                  child: Container(
                    padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 1),
                    decoration: BoxDecoration(
                      color: (_mode == MpcTransportMode.sftp ? tokens.success : tokens.warning).withValues(alpha: 0.14),
                      borderRadius: BorderRadius.circular(tokens.radiusPill),
                    ),
                    child: Text(_mode == MpcTransportMode.sftp ? 'SFTP' : 'SSH', style: tokens.caption),
                  ),
                ),
            ] else ...[
              for (final folder in _quickFolders) ...[
                ActionChip(
                  visualDensity: const VisualDensity(horizontal: -2, vertical: -3),
                  label: Text(folder.label, style: tokens.caption),
                  onPressed: _transferring ? null : () => unawaited(_openDir(_local, folder.path, root: isDesktop ? '/' : folder.path)),
                ),
                const SizedBox(width: 4),
              ],
              if (!isDesktop)
                ActionChip(
                  visualDensity: const VisualDensity(horizontal: -2, vertical: -3),
                  avatar: const Icon(Icons.file_open_outlined, size: 14),
                  label: Text('Pick files…', style: tokens.caption),
                  onPressed: _transferring ? null : () => unawaited(_pickLocalFilesToPhonePane()),
                ),
              if (isDesktop)
                TextButton.icon(
                  onPressed: _transferring ? null : () => unawaited(_chooseLocalFolder()),
                  icon: const Icon(Icons.folder_open, size: 15),
                  label: const Text('Choose folder…'),
                ),
            ],
          ],
        ),
      ),
    );
  }

  Widget _buildNavRow(_Pane pane, StudioTokens tokens) {
    return Padding(
      padding: EdgeInsets.fromLTRB(tokens.spaceXs, 0, tokens.spaceXs, 2),
      child: SizedBox(
        height: 30,
        child: Row(
          children: [
            IconButton(
              tooltip: 'Up one folder (Backspace)',
              padding: EdgeInsets.zero,
              constraints: const BoxConstraints(minWidth: 28, minHeight: 28),
              onPressed: _canGoUp(pane) && !_transferring ? () => _goUp(pane) : null,
              icon: const Icon(Icons.arrow_upward, size: 16),
            ),
            Expanded(child: _buildBreadcrumbs(pane, tokens)),
            if (pane.activeSearchLabel != null)
              Padding(
                padding: const EdgeInsets.only(left: 4),
                child: ActionChip(
                  visualDensity: const VisualDensity(horizontal: -2, vertical: -4),
                  avatar: const Icon(Icons.close, size: 13),
                  label: Text('Search: ${pane.activeSearchLabel}', style: tokens.caption),
                  onPressed: pane.dir == null ? null : () => unawaited(_openDir(pane, pane.dir!)),
                ),
              ),
            if (_isDual)
              IconButton(
                tooltip: 'New folder (F7)',
                padding: EdgeInsets.zero,
                constraints: const BoxConstraints(minWidth: 28, minHeight: 28),
                onPressed: pane.dir == null || _transferring ? null : () => unawaited(_newFolder(pane)),
                icon: const Icon(Icons.create_new_folder_outlined, size: 16),
              ),
          ],
        ),
      ),
    );
  }

  Widget _buildBreadcrumbs(_Pane pane, StudioTokens tokens) {
    final dir = pane.dir;
    if (dir == null) return Text(pane.isMpc ? 'Select a drive' : 'Choose a folder', style: tokens.caption);
    final crumbs = <({String label, String path})>[];
    if (pane.isMpc) {
      final root = pane.root ?? dir;
      final rootLabel = _drives.where((d) => d.path == root).firstOrNull?.label ?? root;
      final rel = dir == root ? '' : (dir.startsWith('$root/') ? dir.substring(root.length + 1) : dir);
      final parts = rel.isEmpty ? const <String>[] : rel.split('/');
      crumbs.add((label: rootLabel, path: root));
      for (var i = 0; i < parts.length; i++) {
        crumbs.add((label: parts[i], path: p.posix.joinAll([root, ...parts.take(i + 1)])));
      }
    } else {
      final parts = p.split(dir);
      for (var i = 0; i < parts.length; i++) {
        crumbs.add((label: parts[i], path: p.joinAll(parts.take(i + 1))));
      }
    }
    return SingleChildScrollView(
      scrollDirection: Axis.horizontal,
      reverse: true,
      child: Row(
        children: [
          for (var i = 0; i < crumbs.length; i++) ...[
            if (i > 0) Icon(Icons.chevron_right, size: 16, color: tokens.textMuted),
            TextButton(
              style: TextButton.styleFrom(minimumSize: const Size(0, 28), padding: const EdgeInsets.symmetric(horizontal: 6)),
              onPressed: i == crumbs.length - 1 || _transferring ? null : () => unawaited(_openDir(pane, crumbs[i].path)),
              child: Text(crumbs[i].label, style: i == crumbs.length - 1 ? tokens.bodyStrong : tokens.body),
            ),
          ],
        ],
      ),
    );
  }

  Widget _buildSelectionBar(_Pane pane, StudioTokens tokens, bool dual) {
    final count = pane.selected.length;
    final selected = pane.selectedEntries;
    return Container(
      padding: EdgeInsets.symmetric(horizontal: tokens.spaceMd, vertical: tokens.spaceXs),
      color: tokens.accent.withValues(alpha: 0.08),
      child: Wrap(
        spacing: tokens.spaceSm,
        crossAxisAlignment: WrapCrossAlignment.center,
        children: [
          Text('$count selected', style: tokens.bodyStrong),
          if (pane.isMpc) ...[
            FilledButton.icon(
              onPressed: _transferring ? null : () => unawaited(_downloadSelected()),
              icon: const Icon(Icons.download_outlined, size: 16),
              label: Text(isDesktop ? 'Download' : 'Save to Files'),
            ),
            if (!isDesktop)
              OutlinedButton.icon(
                onPressed: _transferring ? null : () => unawaited(_downloadSelected(shareOnly: true)),
                icon: const Icon(Icons.ios_share, size: 16),
                label: const Text('Share'),
              ),
          ] else
            FilledButton.icon(
              onPressed: _transferring ? null : () => unawaited(_uploadFromLocalPane()),
              icon: const Icon(Icons.upload_outlined, size: 16),
              label: const Text('Upload'),
            ),
          PopupMenuButton<String>(
            tooltip: 'More actions',
            enabled: !_transferring,
            onSelected: (v) {
              switch (v) {
                case 'copy':
                  unawaited(_moveOrCopy(selected, move: false));
                case 'move':
                  unawaited(_moveOrCopy(selected, move: true));
                case 'rename':
                  unawaited(_rename(pane, selected.first));
                case 'delete':
                  unawaited(_delete(pane, selected));
              }
            },
            itemBuilder: (_) => [
              if (pane.isMpc) const PopupMenuItem(value: 'copy', child: Text('Copy to…')),
              if (pane.isMpc) const PopupMenuItem(value: 'move', child: Text('Move to…')),
              if (selected.length == 1) const PopupMenuItem(value: 'rename', child: Text('Rename (F6)')),
              PopupMenuItem(value: 'delete', child: Text('Delete (F8)', style: TextStyle(color: tokens.danger))),
            ],
            child: const Padding(
              padding: EdgeInsets.all(6),
              child: Row(mainAxisSize: MainAxisSize.min, children: [Text('More'), Icon(Icons.arrow_drop_down)]),
            ),
          ),
          TextButton(onPressed: () => setState(pane.selected.clear), child: const Text('Clear')),
        ],
      ),
    );
  }

  Widget _buildEntries(_Pane pane, StudioTokens tokens) {
    if (pane.loading) return const Center(child: CircularProgressIndicator());
    if (pane.error != null) {
      return Center(
        child: Padding(
          padding: EdgeInsets.all(tokens.spaceLg),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              SelectableText(pane.error!, textAlign: TextAlign.center, style: tokens.body.copyWith(color: tokens.danger)),
              SizedBox(height: tokens.spaceSm),
              OutlinedButton.icon(
                onPressed: () => unawaited(_refresh(pane)),
                icon: const Icon(Icons.refresh, size: 16),
                label: const Text('Retry'),
              ),
            ],
          ),
        ),
      );
    }
    if (pane.dir == null) {
      return Center(
        child: Text(pane.isMpc ? 'No drive selected.' : 'Choose a folder to see your files.', style: tokens.caption),
      );
    }
    final visible = _visible(pane);
    if (visible.isEmpty) {
      return Center(child: Text(pane.entries.isEmpty ? 'This folder is empty.' : 'No matching items.', style: tokens.caption));
    }
    if (_viewMode == _ViewMode.commander) {
      return _buildCommanderTable(pane, visible, tokens);
    }
    return ListView.separated(
      itemCount: visible.length,
      separatorBuilder: (_, _) => Divider(height: 1, color: tokens.borderSubtle),
      itemBuilder: (_, i) {
        final entry = visible[i];
        final checked = pane.selected.contains(entry.remotePath);
        final audio = !entry.isDirectory && isMpcAudioFile(entry.name);
        final previewing = _preview != null && _preview!.sourcePath == entry.remotePath && _preview!.fromMpc == pane.isMpc;
        return ListTile(
          dense: true,
          selected: checked,
          selectedTileColor: tokens.accent.withValues(alpha: 0.08),
          leading: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Checkbox(
                value: checked,
                visualDensity: VisualDensity.compact,
                onChanged: _transferring ? null : (v) => _toggle(pane, visible, i, v ?? false),
              ),
              _draggableIcon(pane, entry, tokens, size: 21),
            ],
          ),
          title: Text(
            entry.name,
            maxLines: 1,
            overflow: TextOverflow.ellipsis,
            style: entry.isDirectory ? tokens.bodyStrong : tokens.body,
          ),
          subtitle: entry.isDirectory ? null : Text(formatBytes(entry.sizeBytes), style: tokens.caption),
          trailing: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              if (audio)
                IconButton(
                  tooltip: previewing && _audio.playing ? 'Pause preview' : 'Play preview',
                  visualDensity: VisualDensity.compact,
                  onPressed: () => unawaited(_previewEntry(entry, fromMpc: pane.isMpc)),
                  icon: Icon(previewing && _audio.playing ? Icons.pause_circle_outline : Icons.play_circle_outline, size: 22),
                ),
              if (pane.isMpc && !entry.isDirectory && isDesktop)
                IconButton(
                  tooltip: 'Edit — saves go back to the MPC (F4)',
                  visualDensity: VisualDensity.compact,
                  onPressed: _transferring ? null : () => unawaited(_edit(entry)),
                  icon: const Icon(Icons.edit_outlined, size: 19),
                ),
              _rowMenu(pane, entry, tokens),
            ],
          ),
          onTap: entry.isDirectory && !_transferring
              ? () => unawaited(_openDir(pane, entry.remotePath))
              : (entry.isDirectory ? null : () => _toggle(pane, visible, i, !checked)),
          onLongPress: _transferring ? null : () => unawaited(_rename(pane, entry)),
        );
      },
    );
  }

  Widget _rowMenu(_Pane pane, MpcFileEntry entry, StudioTokens tokens) {
    return PopupMenuButton<String>(
      enabled: !_transferring,
      padding: EdgeInsets.zero,
      iconSize: 18,
      onSelected: (action) {
        switch (action) {
          case 'edit':
            unawaited(_edit(entry));
          case 'openwith':
            unawaited(_openWith(entry));
          case 'preview':
            unawaited(_previewEntry(entry, fromMpc: pane.isMpc));
          case 'download':
            unawaited(_downloadSelected(only: [entry]));
          case 'share':
            unawaited(_downloadSelected(only: [entry], shareOnly: true));
          case 'upload':
            unawaited(_uploadPaths([entry.remotePath]));
          case 'copy':
            unawaited(_moveOrCopy([entry], move: false));
          case 'move':
            unawaited(_moveOrCopy([entry], move: true));
          case 'rename':
            unawaited(_rename(pane, entry));
          case 'delete':
            unawaited(_delete(pane, [entry]));
        }
      },
      itemBuilder: (_) => [
        if (pane.isMpc && !entry.isDirectory && isDesktop) ...[
          const PopupMenuItem(value: 'edit', child: Text('Edit (auto-save to MPC)')),
          const PopupMenuItem(value: 'openwith', child: Text('Open With…')),
        ],
        if (!entry.isDirectory && isMpcAudioFile(entry.name)) const PopupMenuItem(value: 'preview', child: Text('Preview')),
        if (pane.isMpc) PopupMenuItem(value: 'download', child: Text(isDesktop ? 'Download' : 'Save to Files…')),
        if (pane.isMpc && !isDesktop) const PopupMenuItem(value: 'share', child: Text('Share…')),
        if (!pane.isMpc) const PopupMenuItem(value: 'upload', child: Text('Upload to MPC')),
        if (pane.isMpc) const PopupMenuItem(value: 'copy', child: Text('Copy to…')),
        if (pane.isMpc) const PopupMenuItem(value: 'move', child: Text('Move to…')),
        const PopupMenuItem(value: 'rename', child: Text('Rename')),
        PopupMenuItem(value: 'delete', child: Text('Delete', style: TextStyle(color: tokens.danger))),
      ],
    );
  }

  // -- Commander Menu, Table View & Function Bar ----------------------------------

  Widget _buildMobileAppBarMenu(StudioTokens tokens) {
    final pane = _activePane;
    final selected = pane.selectedEntries;
    PopupMenuItem<String> checkItem(String value, String label, bool checked) => PopupMenuItem<String>(
      value: value,
      child: Row(
        children: [
          SizedBox(width: 20, child: checked ? Icon(Icons.check, size: 16, color: tokens.accent) : null),
          Expanded(child: Text(label)),
        ],
      ),
    );
    return PopupMenuButton<String>(
      tooltip: 'Commander menu',
      enabled: !_transferring,
      icon: const Icon(Icons.menu, size: 20),
      onSelected: (v) {
        switch (v) {
          case 'all':
            _selectAll(pane);
          case 'none':
            setState(pane.selected.clear);
          case 'invert':
            _invertSelection(pane);
          case 'mode_commander':
            setState(() => _viewMode = _ViewMode.commander);
          case 'mode_list':
            setState(() => _viewMode = _ViewMode.list);
          case 'sort_name':
            _toggleSort(_SortColumn.name);
          case 'sort_ext':
            _toggleSort(_SortColumn.ext);
          case 'sort_size':
            _toggleSort(_SortColumn.size);
          case 'sort_modified':
            _toggleSort(_SortColumn.modified);
          case 'hidden':
            setState(() => _showHidden = !_showHidden);
          case 'drag_move':
            setState(() => _dragMoves = !_dragMoves);
          case 'projects':
            unawaited(_openProjectRoot());
          case 'refresh_drives':
            unawaited(_loadDrives());
          case 'new_folder':
            unawaited(_newFolder(pane));
          case 'save_files':
            if (selected.isNotEmpty) unawaited(_downloadSelected(only: selected));
          case 'share':
            if (selected.isNotEmpty) unawaited(_downloadSelected(only: selected, shareOnly: true));
          default:
            if (v.startsWith('drive:')) {
              final path = v.substring('drive:'.length);
              final target = pane.isMpc ? pane : _mpc;
              unawaited(_openDir(target, path, root: path));
            }
        }
      },
      itemBuilder: (_) => [
        if (pane.isMpc && selected.isNotEmpty) ...[
          const PopupMenuItem(value: 'save_files', child: Text('Save to Files…')),
          const PopupMenuItem(value: 'share', child: Text('Share…')),
          const PopupMenuDivider(),
        ],
        const PopupMenuItem(value: 'new_folder', child: Text('New folder')),
        const PopupMenuItem(value: 'all', child: Text('Select all')),
        const PopupMenuItem(value: 'none', child: Text('Deselect all')),
        const PopupMenuItem(value: 'invert', child: Text('Invert selection')),
        const PopupMenuDivider(),
        checkItem('mode_commander', 'Commander table', _viewMode == _ViewMode.commander),
        checkItem('mode_list', 'Compact list', _viewMode == _ViewMode.list),
        checkItem('sort_name', 'Sort by Name', _sortBy == _SortColumn.name),
        checkItem('sort_ext', 'Sort by Extension', _sortBy == _SortColumn.ext),
        checkItem('sort_size', 'Sort by Size', _sortBy == _SortColumn.size),
        checkItem('sort_modified', 'Sort by Date', _sortBy == _SortColumn.modified),
        checkItem('hidden', 'Show hidden files (.*)', _showHidden),
        checkItem('drag_move', 'Drag moves (instead of copy)', _dragMoves),
        const PopupMenuDivider(),
        const PopupMenuItem(value: 'projects', child: Text('User Projects folder')),
        const PopupMenuItem(value: 'refresh_drives', child: Text('Rescan MPC drives')),
        for (final d in _drives) checkItem('drive:${d.path}', _driveText(d), pane.root == d.path),
      ],
    );
  }

  Widget _buildCommanderMenuBar(StudioTokens tokens, bool dual) {
    final pane = _activePane;
    final selected = pane.selectedEntries;
    final singleAudio = selected.length == 1 && !selected.first.isDirectory && isMpcAudioFile(selected.first.name);

    Widget menuButton(String label, List<PopupMenuEntry<String>> items, void Function(String) onSelect) {
      return PopupMenuButton<String>(
        enabled: !_transferring,
        onSelected: onSelect,
        itemBuilder: (_) => items,
        child: Padding(
          padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Text(label, style: tokens.bodyStrong.copyWith(fontSize: 12.5)),
              const SizedBox(width: 2),
              Icon(Icons.arrow_drop_down, size: 16, color: tokens.textSecondary),
            ],
          ),
        ),
      );
    }

    PopupMenuItem<String> checkItem(String value, String label, bool checked) => PopupMenuItem<String>(
      value: value,
      child: Row(
        children: [
          SizedBox(width: 20, child: checked ? Icon(Icons.check, size: 16, color: tokens.accent) : null),
          Expanded(child: Text(label)),
        ],
      ),
    );

    return Container(
      decoration: BoxDecoration(
        color: tokens.surface1,
        borderRadius: BorderRadius.circular(tokens.radiusSm),
        border: Border.all(color: tokens.borderSubtle),
      ),
      child: SingleChildScrollView(
        scrollDirection: Axis.horizontal,
        child: Row(
          children: [
            if (!isMacOs) ...[
              menuButton(
              'Files',
              [
                if (singleAudio) const PopupMenuItem(value: 'play', child: Text('Play / Preview (F3)')),
                if (pane.isMpc && isDesktop && selected.length == 1 && !selected.first.isDirectory)
                  const PopupMenuItem(value: 'edit', child: Text('Edit (F4)')),
                if (selected.isNotEmpty) ...[
                  if (pane.isMpc) const PopupMenuItem(value: 'copy', child: Text('Copy to… (F5)')),
                  if (pane.isMpc) const PopupMenuItem(value: 'move', child: Text('Move to…')),
                  if (pane.isMpc)
                    PopupMenuItem(value: 'download', child: Text(isDesktop ? 'Download selected' : 'Save to Files…')),
                  if (pane.isMpc && !isDesktop)
                    const PopupMenuItem(value: 'share', child: Text('Share selected…')),
                  if (!pane.isMpc) const PopupMenuItem(value: 'upload', child: Text('Upload to MPC (F5)')),
                  if (selected.length == 1) const PopupMenuItem(value: 'rename', child: Text('Rename (F6)')),
                  PopupMenuItem(value: 'delete', child: Text('Delete (F8)', style: TextStyle(color: tokens.danger))),
                  const PopupMenuDivider(),
                ],
                const PopupMenuItem(value: 'new_folder', child: Text('New folder (F7)')),
                if (pane.isMpc) const PopupMenuItem(value: 'upload_files', child: Text('Upload files…')),
                if (pane.isMpc && isDesktop) const PopupMenuItem(value: 'upload_folder', child: Text('Upload folder…')),
              ],
              (v) {
                switch (v) {
                  case 'play':
                    if (singleAudio) unawaited(_previewEntry(selected.first, fromMpc: pane.isMpc));
                  case 'edit':
                    if (selected.length == 1) unawaited(_edit(selected.first));
                  case 'copy':
                    unawaited(_moveOrCopy(selected, move: false));
                  case 'move':
                    unawaited(_moveOrCopy(selected, move: true));
                  case 'download':
                    unawaited(_downloadSelected(only: selected));
                  case 'share':
                    unawaited(_downloadSelected(only: selected, shareOnly: true));
                  case 'upload':
                    unawaited(_uploadFromLocalPane());
                  case 'rename':
                    if (selected.length == 1) unawaited(_rename(pane, selected.first));
                  case 'delete':
                    unawaited(_delete(pane, selected));
                  case 'new_folder':
                    unawaited(_newFolder(pane));
                  case 'upload_files':
                    unawaited(_uploadWithPicker(folder: false));
                  case 'upload_folder':
                    unawaited(_uploadWithPicker(folder: true));
                }
              },
            ),
            menuButton(
              'Mark',
              const [
                PopupMenuItem(value: 'all', child: Text('Select all')),
                PopupMenuItem(value: 'none', child: Text('Deselect all')),
                PopupMenuItem(value: 'invert', child: Text('Invert selection')),
              ],
              (v) {
                switch (v) {
                  case 'all':
                    _selectAll(pane);
                  case 'none':
                    setState(pane.selected.clear);
                  case 'invert':
                    _invertSelection(pane);
                }
              },
            ),
            menuButton(
              'View',
              [
                checkItem('mode_commander', 'Commander table', _viewMode == _ViewMode.commander),
                checkItem('mode_list', 'Compact list', _viewMode == _ViewMode.list),
                const PopupMenuDivider(),
                checkItem('sort_name', 'Sort by Name', _sortBy == _SortColumn.name),
                checkItem('sort_ext', 'Sort by Extension', _sortBy == _SortColumn.ext),
                checkItem('sort_size', 'Sort by Size', _sortBy == _SortColumn.size),
                checkItem('sort_modified', 'Sort by Date', _sortBy == _SortColumn.modified),
                const PopupMenuDivider(),
                checkItem('hidden', 'Show hidden files (.* / ._*)', _showHidden),
                checkItem('drag_move', 'Drag & drop moves (instead of copy)', _dragMoves),
              ],
              (v) {
                switch (v) {
                  case 'mode_commander':
                    setState(() => _viewMode = _ViewMode.commander);
                  case 'mode_list':
                    setState(() => _viewMode = _ViewMode.list);
                  case 'sort_name':
                    _toggleSort(_SortColumn.name);
                  case 'sort_ext':
                    _toggleSort(_SortColumn.ext);
                  case 'sort_size':
                    _toggleSort(_SortColumn.size);
                  case 'sort_modified':
                    _toggleSort(_SortColumn.modified);
                  case 'hidden':
                    setState(() => _showHidden = !_showHidden);
                  case 'drag_move':
                    setState(() => _dragMoves = !_dragMoves);
                }
              },
            ),
            menuButton(
              'Drives',
              [
                const PopupMenuItem(value: 'projects', child: Text('User Projects folder')),
                const PopupMenuItem(value: 'refresh_drives', child: Text('Rescan MPC drives')),
                if (_drives.isNotEmpty) const PopupMenuDivider(),
                for (final d in _drives)
                  checkItem('drive:${d.path}', _driveText(d), _activePane.root == d.path),
              ],
              (v) {
                if (v == 'projects') {
                  unawaited(_openProjectRoot());
                } else if (v == 'refresh_drives') {
                  unawaited(_loadDrives());
                } else if (v.startsWith('drive:')) {
                  final path = v.substring('drive:'.length);
                  final target = _activePane.isMpc ? _activePane : _mpc;
                  unawaited(_openDir(target, path, root: path));
                }
              },
            ),
            const SizedBox(width: 6),
            ],
            InkWell(
              borderRadius: BorderRadius.circular(tokens.radiusSm),
              onTap: _transferring ? null : () => setState(() => _dragMoves = !_dragMoves),
              child: Container(
                padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 4),
                decoration: BoxDecoration(
                  color: (_dragMoves ? tokens.warning : tokens.accent).withValues(alpha: 0.14),
                  borderRadius: BorderRadius.circular(tokens.radiusSm),
                ),
                child: Row(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    Icon(
                      _dragMoves ? Icons.drive_file_move_outlined : Icons.content_copy_outlined,
                      size: 14,
                      color: _dragMoves ? tokens.warning : tokens.accent,
                    ),
                    const SizedBox(width: 4),
                    Text(
                      'Drag: ${_dragMoves ? 'Move' : 'Copy'}',
                      style: tokens.caption.copyWith(
                        fontWeight: FontWeight.w600,
                        color: _dragMoves ? tokens.warning : tokens.accent,
                      ),
                    ),
                  ],
                ),
              ),
            ),
            const SizedBox(width: 6),
            SizedBox(
              width: 140,
              height: 28,
              child: TextField(
                controller: _searchController,
                style: tokens.body.copyWith(fontSize: 12.5),
                textInputAction: TextInputAction.search,
                decoration: InputDecoration(
                  isDense: true,
                  hintText: 'Search…',
                  hintStyle: tokens.caption,
                  prefixIcon: const Icon(Icons.search, size: 15),
                  prefixIconConstraints: const BoxConstraints(minWidth: 26, minHeight: 26),
                  suffixIcon: _searchController.text.isNotEmpty
                      ? IconButton(
                          padding: EdgeInsets.zero,
                          constraints: const BoxConstraints(minWidth: 22, minHeight: 22),
                          icon: const Icon(Icons.close, size: 13),
                          onPressed: () {
                            _searchController.clear();
                            final dir = _activePane.dir;
                            if (dir != null) unawaited(_openDir(_activePane, dir));
                          },
                        )
                      : null,
                  border: const OutlineInputBorder(),
                  contentPadding: const EdgeInsets.symmetric(horizontal: 6, vertical: 4),
                ),
                onChanged: (_) => setState(() {}),
                onSubmitted: (q) => unawaited(_runRecursiveSearch(_activePane, q)),
              ),
            ),
            IconButton(
              tooltip: 'Advanced search (subfolders, extension, size)',
              padding: EdgeInsets.zero,
              constraints: const BoxConstraints(minWidth: 30, minHeight: 28),
              icon: const Icon(Icons.tune, size: 16),
              onPressed: _transferring ? null : () => unawaited(_showSearchPopup()),
            ),
          ],
        ),
      ),
    );
  }

  String _formatEpoch(int epochSec) {
    if (epochSec <= 0) return '';
    final dt = DateTime.fromMillisecondsSinceEpoch(epochSec * 1000);
    String two(int n) => n.toString().padLeft(2, '0');
    return '${dt.year}-${two(dt.month)}-${two(dt.day)} ${two(dt.hour)}:${two(dt.minute)}';
  }

  Widget _draggableIcon(_Pane pane, MpcFileEntry entry, StudioTokens tokens, {double size = 18}) {
    final icon = Icon(
      entry.isDirectory ? Icons.folder : commanderFileIcon(entry.name),
      color: entry.isDirectory ? tokens.accent : tokens.textSecondary,
      size: size,
    );
    if (_transferring) return icon;
    final items = pane.selected.contains(entry.remotePath) ? pane.selectedEntries : [entry];
    final label = items.length == 1 ? items.first.name : '${items.length} items';
    return Draggable<_DragPayload>(
      data: _DragPayload(source: pane, entries: items),
      feedback: Material(
        color: Colors.transparent,
        child: Container(
          padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
          decoration: BoxDecoration(
            color: tokens.surface3,
            borderRadius: BorderRadius.circular(tokens.radiusSm),
            border: Border.all(color: _dragMoves ? tokens.warning : tokens.accent),
            boxShadow: const [BoxShadow(blurRadius: 10, color: Colors.black38)],
          ),
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Icon(
                _dragMoves ? Icons.drive_file_move_outlined : Icons.content_copy_outlined,
                size: 16,
                color: _dragMoves ? tokens.warning : tokens.accent,
              ),
              const SizedBox(width: 6),
              Text(
                '${_dragMoves ? 'Move' : 'Copy'}: $label',
                style: tokens.bodyStrong.copyWith(fontSize: 12.5),
              ),
            ],
          ),
        ),
      ),
      child: icon,
    );
  }

  Widget _buildCommanderTable(_Pane pane, List<MpcFileEntry> visible, StudioTokens tokens) {
    final allSelected = visible.isNotEmpty && pane.selected.containsAll(visible.map((e) => e.remotePath));

    Widget sortHeader(String label, _SortColumn col, {TextAlign align = TextAlign.left}) {
      final active = _sortBy == col;
      final arrow = active ? (_sortAsc ? ' ▲' : ' ▼') : '';
      return InkWell(
        onTap: () => _toggleSort(col),
        child: Padding(
          padding: const EdgeInsets.symmetric(vertical: 6, horizontal: 4),
          child: Text(
            '$label$arrow',
            textAlign: align,
            maxLines: 1,
            overflow: TextOverflow.ellipsis,
            style: tokens.caption.copyWith(
              fontWeight: active ? FontWeight.w700 : FontWeight.w600,
              color: active ? tokens.accent : tokens.textSecondary,
            ),
          ),
        ),
      );
    }

    return LayoutBuilder(
      builder: (context, bounds) {
        final showExt = bounds.maxWidth >= 460;
        final showDate = bounds.maxWidth >= 620;
        return Column(
          children: [
            Container(
              color: tokens.surface2.withValues(alpha: 0.7),
              padding: const EdgeInsets.symmetric(horizontal: 6),
              child: Row(
                children: [
                  SizedBox(
                    width: 32,
                    child: Checkbox(
                      value: allSelected,
                      visualDensity: VisualDensity.compact,
                      onChanged: _transferring ? null : (_) => _selectAll(pane),
                    ),
                  ),
                  Expanded(flex: 5, child: sortHeader('Name', _SortColumn.name)),
                  if (showExt) SizedBox(width: 56, child: sortHeader('Ext', _SortColumn.ext)),
                  SizedBox(width: 78, child: sortHeader('Size', _SortColumn.size, align: TextAlign.right)),
                  if (showDate) SizedBox(width: 118, child: sortHeader('Modified', _SortColumn.modified, align: TextAlign.right)),
                  const SizedBox(width: 68),
                ],
              ),
            ),
            Divider(height: 1, color: tokens.borderSubtle),
            Expanded(
              child: ListView.builder(
                itemCount: visible.length,
                itemBuilder: (_, i) {
                  final entry = visible[i];
                  final checked = pane.selected.contains(entry.remotePath);
                  final audio = !entry.isDirectory && isMpcAudioFile(entry.name);
                  final previewing =
                      _preview != null && _preview!.sourcePath == entry.remotePath && _preview!.fromMpc == pane.isMpc;
                  final ext = entry.isDirectory ? '' : p.extension(entry.name).replaceFirst('.', '').toUpperCase();
                  final rowBg = checked
                      ? tokens.accent.withValues(alpha: 0.14)
                      : (i.isOdd ? tokens.surface2.withValues(alpha: 0.30) : Colors.transparent);

                  Widget buildRow(bool dropHover) => GestureDetector(
                    onSecondaryTapDown: _transferring
                        ? null
                        : (details) => unawaited(_showContextMenu(context, details.globalPosition, pane, entry, tokens)),
                    child: InkWell(
                      onTap: entry.isDirectory && !_transferring
                          ? () => unawaited(_openDir(pane, entry.remotePath))
                          : (entry.isDirectory ? null : () => _toggle(pane, visible, i, !checked)),
                      onLongPress: _transferring ? null : () => unawaited(_rename(pane, entry)),
                      child: Container(
                        color: dropHover ? tokens.success.withValues(alpha: 0.16) : rowBg,
                        padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 3),
                        child: Row(
                        children: [
                          SizedBox(
                            width: 32,
                            child: Checkbox(
                              value: checked,
                              visualDensity: VisualDensity.compact,
                              onChanged: _transferring ? null : (v) => _toggle(pane, visible, i, v ?? false),
                            ),
                          ),
                          _draggableIcon(pane, entry, tokens, size: 18),
                          const SizedBox(width: 6),
                          Expanded(
                            flex: 5,
                            child: Text(
                              entry.name,
                              maxLines: 1,
                              overflow: TextOverflow.ellipsis,
                              style: (entry.isDirectory ? tokens.bodyStrong : tokens.body).copyWith(fontSize: 13),
                            ),
                          ),
                          if (showExt)
                            SizedBox(
                              width: 56,
                              child: Text(
                                ext,
                                maxLines: 1,
                                overflow: TextOverflow.ellipsis,
                                style: tokens.caption,
                              ),
                            ),
                          SizedBox(
                            width: 78,
                            child: Text(
                              entry.isDirectory ? '<DIR>' : formatBytes(entry.sizeBytes),
                              textAlign: TextAlign.right,
                              maxLines: 1,
                              style: tokens.caption.copyWith(
                                fontFeatures: const [FontFeature.tabularFigures()],
                                color: entry.isDirectory ? tokens.accent : tokens.textSecondary,
                                fontWeight: entry.isDirectory ? FontWeight.w600 : FontWeight.w400,
                              ),
                            ),
                          ),
                          if (showDate)
                            SizedBox(
                              width: 118,
                              child: Text(
                                _formatEpoch(entry.modifiedEpochSec),
                                textAlign: TextAlign.right,
                                maxLines: 1,
                                style: tokens.caption.copyWith(fontFeatures: const [FontFeature.tabularFigures()]),
                              ),
                            ),
                          SizedBox(
                            width: 68,
                            child: Row(
                              mainAxisAlignment: MainAxisAlignment.end,
                              children: [
                                if (audio)
                                  InkWell(
                                    borderRadius: BorderRadius.circular(14),
                                    onTap: () => unawaited(_previewEntry(entry, fromMpc: pane.isMpc)),
                                    child: Padding(
                                      padding: const EdgeInsets.all(4),
                                      child: Icon(
                                        previewing && _audio.playing
                                            ? Icons.pause_circle_outline
                                            : Icons.play_circle_outline,
                                        size: 19,
                                        color: previewing ? tokens.accent : tokens.textSecondary,
                                      ),
                                    ),
                                  ),
                                SizedBox(
                                  width: 32,
                                  height: 32,
                                  child: _rowMenu(pane, entry, tokens),
                                ),
                              ],
                            ),
                          ),
                        ],
                      ),
                    ),
                  ),
                  );
                  if (!entry.isDirectory) return buildRow(false);
                  return DragTarget<_DragPayload>(
                    onWillAcceptWithDetails: (details) =>
                        !_transferring &&
                        !details.data.entries.any((e) => e.remotePath == entry.remotePath),
                    onAcceptWithDetails: (details) =>
                        unawaited(_handleDrop(details.data, pane, entry.remotePath)),
                    builder: (_, candidateData, _) => buildRow(candidateData.isNotEmpty),
                  );
                },
              ),
            ),
          ],
        );
      },
    );
  }

  Future<void> _showContextMenu(
    BuildContext context,
    Offset globalPosition,
    _Pane pane,
    MpcFileEntry entry,
    StudioTokens tokens,
  ) async {
    final overlay = Overlay.of(context).context.findRenderObject() as RenderBox?;
    if (overlay == null) return;
    final action = await showMenu<String>(
      context: context,
      position: RelativeRect.fromRect(
        Rect.fromLTWH(globalPosition.dx, globalPosition.dy, 0, 0),
        Offset.zero & overlay.size,
      ),
      items: [
        if (pane.isMpc && !entry.isDirectory && isDesktop) ...[
          const PopupMenuItem(value: 'edit', child: Text('Edit (auto-save to MPC)')),
          const PopupMenuItem(value: 'openwith', child: Text('Open With…')),
        ],
        if (!entry.isDirectory && isMpcAudioFile(entry.name)) const PopupMenuItem(value: 'preview', child: Text('Preview')),
        if (pane.isMpc) PopupMenuItem(value: 'download', child: Text(isDesktop ? 'Download' : 'Save to Files…')),
        if (pane.isMpc && !isDesktop) const PopupMenuItem(value: 'share', child: Text('Share…')),
        if (!pane.isMpc) const PopupMenuItem(value: 'upload', child: Text('Upload to MPC')),
        if (pane.isMpc) const PopupMenuItem(value: 'copy', child: Text('Copy to…')),
        if (pane.isMpc) const PopupMenuItem(value: 'move', child: Text('Move to…')),
        const PopupMenuItem(value: 'rename', child: Text('Rename')),
        PopupMenuItem(value: 'delete', child: Text('Delete', style: TextStyle(color: tokens.danger))),
      ],
    );
    if (!mounted || action == null) return;
    switch (action) {
      case 'edit':
        unawaited(_edit(entry));
      case 'openwith':
        unawaited(_openWith(entry));
      case 'preview':
        unawaited(_previewEntry(entry, fromMpc: pane.isMpc));
      case 'download':
        unawaited(_downloadSelected(only: [entry]));
      case 'share':
        unawaited(_downloadSelected(only: [entry], shareOnly: true));
      case 'upload':
        unawaited(_uploadPaths([entry.remotePath]));
      case 'copy':
        unawaited(_moveOrCopy([entry], move: false));
      case 'move':
        unawaited(_moveOrCopy([entry], move: true));
      case 'rename':
        unawaited(_rename(pane, entry));
      case 'delete':
        unawaited(_delete(pane, [entry]));
    }
  }

  Widget _buildFunctionBar(StudioTokens tokens, bool dual) {
    final pane = _activePane;
    final selected = pane.selectedEntries;
    final hasSel = selected.isNotEmpty;
    final oneFile = selected.length == 1 && !selected.first.isDirectory;
    final oneAudio = oneFile && isMpcAudioFile(selected.first.name);

    Widget fnBtn(String fKey, IconData icon, String label, VoidCallback? onTap, {bool danger = false}) {
      final enabled = onTap != null && !_transferring;
      return OutlinedButton(
        style: OutlinedButton.styleFrom(
          padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
          minimumSize: const Size(0, 32),
          visualDensity: VisualDensity.compact,
          side: BorderSide(color: enabled && danger ? tokens.danger.withValues(alpha: 0.6) : tokens.borderSubtle),
        ),
        onPressed: enabled ? onTap : null,
        child: Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            if (isDesktop) ...[
              Text(
                fKey,
                style: tokens.caption.copyWith(
                  fontWeight: FontWeight.w700,
                  color: enabled ? (danger ? tokens.danger : tokens.accent) : tokens.textMuted,
                ),
              ),
              const SizedBox(width: 4),
            ] else ...[
              Icon(icon, size: 15, color: enabled ? (danger ? tokens.danger : tokens.accent) : tokens.textMuted),
              const SizedBox(width: 4),
            ],
            Text(
              label,
              style: tokens.caption.copyWith(
                color: enabled ? (danger ? tokens.danger : tokens.textPrimary) : tokens.textMuted,
              ),
            ),
          ],
        ),
      );
    }

    return SingleChildScrollView(
      scrollDirection: Axis.horizontal,
      child: Row(
        children: [
          fnBtn(
            'F3',
            Icons.play_arrow_outlined,
            'Play',
            oneAudio ? () => unawaited(_previewEntry(selected.first, fromMpc: pane.isMpc)) : null,
          ),
          if (isDesktop) ...[
            const SizedBox(width: 6),
            fnBtn(
              'F4',
              Icons.edit_outlined,
              'Edit',
              pane.isMpc && oneFile ? () => unawaited(_edit(selected.first)) : null,
            ),
          ],
          const SizedBox(width: 6),
          if (!isDesktop && pane.isMpc) ...[
            fnBtn(
              'F5',
              Icons.download_outlined,
              'Save',
              hasSel ? () => unawaited(_downloadSelected(only: selected)) : null,
            ),
            const SizedBox(width: 6),
            fnBtn(
              'F5',
              Icons.drive_file_move_outlined,
              'Copy',
              hasSel ? () => unawaited(_moveOrCopy(selected, move: false)) : null,
            ),
          ] else
            fnBtn(
              'F5',
              Icons.sync_alt,
              dual ? (pane.isMpc ? 'Download' : 'Upload') : 'Download',
              hasSel
                  ? () {
                      if (dual) {
                        if (pane.isMpc) {
                          unawaited(_downloadSelected(only: selected));
                        } else {
                          unawaited(_uploadFromLocalPane());
                        }
                      } else if (pane.isMpc) {
                        unawaited(_downloadSelected(only: selected));
                      }
                    }
                  : null,
            ),
          const SizedBox(width: 6),
          fnBtn(
            'F6',
            Icons.drive_file_rename_outline,
            selected.length > 1 && pane.isMpc ? 'Move' : 'Ren',
            selected.length == 1
                ? () => unawaited(_rename(pane, selected.first))
                : (selected.length > 1 && pane.isMpc ? () => unawaited(_moveOrCopy(selected, move: true)) : null),
          ),
          const SizedBox(width: 6),
          fnBtn(
            'F7',
            Icons.create_new_folder_outlined,
            isDesktop ? 'Mkdir' : 'New',
            pane.dir != null ? () => unawaited(_newFolder(pane)) : null,
          ),
          const SizedBox(width: 6),
          fnBtn(
            'F8',
            Icons.delete_outline,
            'Del',
            hasSel ? () => unawaited(_delete(pane, selected)) : null,
            danger: true,
          ),
        ],
      ),
    );
  }
}
