// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:file_picker/file_picker.dart';
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../../mpc/mpc_remote_models.dart';
import '../../mpc/mpc_remote_stub.dart'
    if (dart.library.io) '../../mpc/mpc_remote_projects.dart'
    as remote_mpc;
import '../../platform/platform_info.dart';
import '../commander_host_bridge.dart';
import '../commander_widgets.dart';
import '../local_fs.dart' as local_fs;
import '../mpc_edit_sessions.dart';

enum SortColumn { name, ext, size, modified }

enum CommanderViewMode { commander, list }

bool isWavEntry(MpcFileEntry e) => !e.isDirectory && e.name.toLowerCase().endsWith('.wav');

/// One side of the commander: either the MPC or this device.
class CommanderPane {
  CommanderPane({required this.isMpc});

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
    required SortColumn sortBy,
    required bool sortAsc,
    required bool showHidden,
  }) {
    final q = query.trim().toLowerCase();
    final filtered = <MpcFileEntry>[
      for (final e in entries)
        if ((showHidden || !e.name.startsWith('.')) &&
            (q.isEmpty || e.name.toLowerCase().contains(q)))
          e,
    ];
    filtered.sort((a, b) {
      if (a.isDirectory != b.isDirectory) return a.isDirectory ? -1 : 1;
      int cmp;
      switch (sortBy) {
        case SortColumn.name:
          cmp = a.name.toLowerCase().compareTo(b.name.toLowerCase());
        case SortColumn.ext:
          final extA = a.isDirectory ? '' : p.extension(a.name).toLowerCase();
          final extB = b.isDirectory ? '' : p.extension(b.name).toLowerCase();
          cmp = extA.compareTo(extB);
          if (cmp == 0) cmp = a.name.toLowerCase().compareTo(b.name.toLowerCase());
        case SortColumn.size:
          cmp = a.sizeBytes.compareTo(b.sizeBytes);
          if (cmp == 0) cmp = a.name.toLowerCase().compareTo(b.name.toLowerCase());
        case SortColumn.modified:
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

  void dispose() {
    filter.dispose();
  }
}

class PreviewTarget {
  PreviewTarget({required this.name, required this.fromMpc, required this.sourcePath});

  final String name;
  final bool fromMpc;
  final String sourcePath;
  bool loading = true;
}

class DragPayload {
  const DragPayload({required this.source, required this.entries});

  final CommanderPane source;
  final List<MpcFileEntry> entries;
}

/// UI prompt delegate so [CommanderController] stays free of [BuildContext].
abstract class CommanderPrompts {
  void showMessage(String message, {bool isError = false});

  Future<String?> askName({
    required String title,
    String initialValue = '',
    required String hint,
    required String confirmLabel,
  });

  Future<({bool checked})?> askConfirm({
    required String title,
    required String message,
    required String confirmLabel,
    bool destructive = false,
    String? checkboxLabel,
    bool checkboxDefault = true,
    IconData? icon,
  });

  Future<String?> pickMpcFolder({
    required List<MpcDrive> drives,
    required String startDir,
    required String title,
  });

  Future<({MpcEditorApp app, bool remember})?> pickOpenWith(String fileName);

  Future<bool> openWavProcessDialog(
    String endpoint,
    String folderLabel,
    List<MpcFileEntry> wavEntries,
  );

  Future<bool> openStemSeparationDialog(
    String? endpoint,
    MpcFileEntry entry, {
    required bool isLocal,
  });
}

class CommanderController extends ChangeNotifier {
  CommanderController({
    required this.endpoint,
    required this.prompts,
    this.deviceTitle,
  }) : _viewMode = isDesktop ? CommanderViewMode.commander : CommanderViewMode.list {
    unawaited(mpcEditSessions.loadPreferences());
    unawaited(loadDrives());
    unawaited(initLocal());
  }

  final String endpoint;
  final String? deviceTitle;
  final CommanderPrompts prompts;

  final CommanderPane mpc = CommanderPane(isMpc: true);
  final CommanderPane mpc2 = CommanderPane(isMpc: true);
  final CommanderPane local = CommanderPane(isMpc: false);

  final TextEditingController searchController = TextEditingController();

  bool _disposed = false;
  bool _mpcActive = true;
  bool _leftIsLocal = true;

  List<MpcDrive> _drives = const [];
  bool _loadingDrives = true;
  MpcTransportMode _mode = MpcTransportMode.unknown;
  List<({String label, String path})> _quickFolders = const [];

  String? _transferLabel;
  MpcTransferProgress? _progress;
  BatchCancelToken? _cancel;

  PreviewTarget? _preview;
  CommanderAudioState _audio = const CommanderAudioState();
  Timer? _audioTimer;

  SortColumn _sortBy = SortColumn.name;
  bool _sortAsc = true;
  bool _showHidden = false;
  bool _dragMoves = false;
  CommanderViewMode _viewMode;

  bool get isDisposed => _disposed;
  bool get mpcActive => _mpcActive;
  bool get leftIsLocal => _leftIsLocal;
  List<MpcDrive> get drives => _drives;
  bool get loadingDrives => _loadingDrives;
  MpcTransportMode get mode => _mode;
  List<({String label, String path})> get quickFolders => _quickFolders;
  String? get transferLabel => _transferLabel;
  MpcTransferProgress? get progress => _progress;
  bool get transferring => _cancel != null;
  PreviewTarget? get preview => _preview;
  CommanderAudioState get audio => _audio;
  SortColumn get sortBy => _sortBy;
  bool get sortAsc => _sortAsc;
  bool get showHidden => _showHidden;
  bool get dragMoves => _dragMoves;
  CommanderViewMode get viewMode => _viewMode;

  CommanderPane get leftPane => (isDesktop || _leftIsLocal) ? local : mpc2;
  CommanderPane get activePane => _mpcActive ? mpc : leftPane;

  void _notify() {
    if (!_disposed) notifyListeners();
  }

  void say(String message, {bool isError = false}) {
    if (!_disposed) prompts.showMessage(message, isError: isError);
  }

  @override
  void dispose() {
    _disposed = true;
    _cancel?.cancel();
    _audioTimer?.cancel();
    unawaited(commanderBridge.audioStop());
    searchController.dispose();
    mpc.dispose();
    mpc2.dispose();
    local.dispose();
    super.dispose();
  }

  // -- View & Sort preferences -----------------------------------------------

  List<MpcFileEntry> visible(CommanderPane pane) =>
      pane.visibleEntries(sortBy: _sortBy, sortAsc: _sortAsc, showHidden: _showHidden);

  void toggleSort(SortColumn column) {
    if (_sortBy == column) {
      _sortAsc = !_sortAsc;
    } else {
      _sortBy = column;
      _sortAsc = column == SortColumn.name || column == SortColumn.ext;
    }
    _notify();
  }

  void setViewMode(CommanderViewMode mode) {
    if (_viewMode == mode) return;
    _viewMode = mode;
    _notify();
  }

  void toggleShowHidden() {
    _showHidden = !_showHidden;
    _notify();
    if (local.dir != null) {
      unawaited(refresh(local));
    }
  }

  void toggleDragMoves() {
    _dragMoves = !_dragMoves;
    _notify();
  }

  void setMpcActive(bool value) {
    if (_mpcActive == value) return;
    _mpcActive = value;
    _notify();
  }

  void toggleLeftPaneSource() {
    _leftIsLocal = !_leftIsLocal;
    _mpcActive = false;
    _notify();
  }

  void cancelTransfer() {
    _cancel?.cancel();
  }

  String driveText(MpcDrive d) {
    final free = d.freeBytes;
    return free == null ? d.label : '${d.label} · ${formatBytes(free)} free';
  }

  String formatEpoch(int epochSec) {
    if (epochSec <= 0) return '';
    final dt = DateTime.fromMillisecondsSinceEpoch(epochSec * 1000);
    String two(int n) => n.toString().padLeft(2, '0');
    return '${dt.year}-${two(dt.month)}-${two(dt.day)} ${two(dt.hour)}:${two(dt.minute)}';
  }

  String formatShortDate(int epochSec) {
    if (epochSec <= 0) return '';
    final dt = DateTime.fromMillisecondsSinceEpoch(epochSec * 1000);
    String two(int n) => n.toString().padLeft(2, '0');
    return '${two(dt.month)}/${two(dt.day)}';
  }

  // -- Loading ---------------------------------------------------------------

  Future<void> initLocal() async {
    if (!local_fs.localFsSupported) return;
    final folders = await local_fs.localQuickFolders();
    if (_disposed) return;
    _quickFolders = folders;
    _notify();
    if (folders.isNotEmpty) {
      final start = folders.firstWhere(
        (f) => f.label == (isDesktop ? 'Downloads' : 'App Files'),
        orElse: () => folders.first,
      );
      await openDir(local, start.path, root: isDesktop ? '/' : start.path);
    }
  }

  Future<void> loadDrives() async {
    if (!remote_mpc.remoteMpcSupported) {
      _loadingDrives = false;
      _notify();
      return;
    }
    _loadingDrives = true;
    mpc.error = null;
    _notify();
    try {
      final drives = await remote_mpc.listMpcDrives(endpoint);
      final mode = await remote_mpc.probeMpcTransport(endpoint);
      if (_disposed) return;
      _drives = drives;
      _mode = mode;
      _loadingDrives = false;
      _notify();
      if (drives.isNotEmpty) {
        final current = mpc.root;
        final keep = current != null ? drives.where((d) => d.path == current).firstOrNull : null;
        if (mpc.dir != null && keep != null) {
          await openDir(mpc, mpc.dir!, root: keep.path);
        } else {
          final start = await remote_mpc.resolveMpcStartDir(endpoint, drives);
          if (_disposed) return;
          final targetRoot = start?.root ?? drives.first.path;
          final targetDir = start?.dir ?? targetRoot;
          await openDir(mpc, targetDir, root: targetRoot);
        }
        if (!isDesktop && mpc2.dir == null) {
          final alt = drives.length > 1 ? drives[1] : drives.first;
          await openDir(mpc2, alt.path, root: alt.path);
        }
      }
    } catch (error) {
      if (_disposed) return;
      _loadingDrives = false;
      mpc.error = error.toString();
      _notify();
    }
  }

  final Map<String, List<MpcFileEntry>> _dirCache = <String, List<MpcFileEntry>>{};

  String _cacheKey(CommanderPane pane, String path) => '${pane.isMpc ? 'mpc' : 'local'}:$path';

  String? parentDirOf(CommanderPane pane) {
    if (!canGoUp(pane)) return null;
    final dir = pane.dir;
    if (dir == null) return null;
    return pane.isMpc ? p.posix.dirname(dir) : p.dirname(dir);
  }

  /// Returns cached, sorted/filtered entries for the parent folder of [pane]
  /// so interactive swipe-back can render the real parent folder underneath immediately.
  List<MpcFileEntry>? cachedParentEntries(CommanderPane pane) {
    final parent = parentDirOf(pane);
    if (parent == null) return null;
    final cached = _dirCache[_cacheKey(pane, parent)];
    if (cached == null) return null;
    final temp = CommanderPane(isMpc: pane.isMpc)
      ..dir = parent
      ..root = pane.root
      ..entries = cached;
    return temp.visibleEntries(sortBy: _sortBy, sortAsc: _sortAsc, showHidden: _showHidden);
  }

  Future<void> openDir(CommanderPane pane, String path, {String? root}) async {
    pane.dir = path;
    if (root != null) pane.root = root;
    final cached = _dirCache[_cacheKey(pane, path)];
    pane.loading = cached == null;
    if (cached != null) {
      pane.entries = cached;
    }
    pane.error = null;
    pane.selected.clear();
    pane.anchor = null;
    pane.query = '';
    pane.activeSearchLabel = null;
    pane.filter.clear();
    _notify();
    try {
      final entries = pane.isMpc
          ? await remote_mpc.listMpcDirectory(endpoint, path)
          : await local_fs.listLocalDirectory(path, includeHidden: _showHidden);
      if (_disposed || pane.dir != path) return;
      final mode = pane.isMpc ? remote_mpc.getMpcTransportMode(endpoint) : _mode;
      _dirCache[_cacheKey(pane, path)] = entries;
      pane.entries = entries;
      pane.loading = false;
      _mode = mode;
      _notify();
    } catch (error) {
      if (_disposed || pane.dir != path) return;
      pane.loading = false;
      if (cached == null) pane.entries = const [];
      pane.error = error.toString();
      _notify();
    }
  }

  Future<void> runRecursiveSearch(
    CommanderPane pane,
    String query, {
    String? extension,
    int? minBytes,
    bool? includeHidden,
  }) async {
    final dir = pane.dir;
    if (dir == null || transferring) return;
    final q = query.trim();
    final ext = (extension ?? '').trim();
    if (q.isEmpty && ext.isEmpty && (minBytes ?? 0) <= 0) {
      await openDir(pane, dir);
      return;
    }
    pane.loading = true;
    pane.error = null;
    pane.selected.clear();
    pane.anchor = null;
    pane.query = '';
    pane.activeSearchLabel = q.isNotEmpty ? q : '.$ext';
    _notify();
    try {
      final showDot = includeHidden ?? _showHidden;
      final results = pane.isMpc
          ? await remote_mpc.searchMpcDirectory(
              endpoint,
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
      if (_disposed || pane.dir != dir) return;
      pane.entries = results;
      pane.loading = false;
      _notify();
    } catch (error) {
      if (_disposed || pane.dir != dir) return;
      pane.loading = false;
      pane.error = error.toString();
      _notify();
    }
  }

  Future<void> pickLocalFilesToPhonePane() async {
    if (transferring) return;
    final result = await FilePicker.platform.pickFiles(allowMultiple: true);
    if (result == null || _disposed) return;
    final paths = [
      for (final f in result.files)
        if (f.path != null) f.path!,
    ];
    if (paths.isEmpty) return;
    final firstDir = p.dirname(paths.first);
    await openDir(local, firstDir, root: firstDir);
    if (_disposed) return;
    local.selected
      ..clear()
      ..addAll(paths);
    _notify();
  }

  Future<void> refresh(CommanderPane pane) async {
    final dir = pane.dir;
    if (dir == null) {
      if (pane.isMpc) await loadDrives();
      return;
    }
    await openDir(pane, dir);
  }

  bool canGoUp(CommanderPane pane) {
    final dir = pane.dir;
    final root = pane.root;
    if (dir == null || root == null) return false;
    if (pane.isMpc) return dir != root && dir.length > root.length;
    return p.dirname(dir) != dir;
  }

  void goUp(CommanderPane pane) {
    if (!canGoUp(pane) || pane.dir == null) return;
    final parent = pane.isMpc ? p.posix.dirname(pane.dir!) : p.dirname(pane.dir!);
    unawaited(openDir(pane, parent));
  }

  Future<void> chooseLocalFolder() async {
    final dir = await FilePicker.platform.getDirectoryPath(
      dialogTitle: 'Choose a folder on this computer',
    );
    if (dir == null || _disposed) return;
    _mpcActive = false;
    _notify();
    await openDir(local, dir, root: '/');
  }

  Future<void> openProjectRoot() async {
    if (_drives.isEmpty || transferring) return;
    final start = await remote_mpc.resolveMpcStartDir(endpoint, _drives);
    if (_disposed || start == null) return;
    await openDir(mpc, start.dir, root: start.root);
  }

  // -- Selection -------------------------------------------------------------

  void toggleSelection(CommanderPane pane, List<MpcFileEntry> visibleEntries, int index, bool value) {
    final shift = HardwareKeyboard.instance.isShiftPressed;
    _mpcActive = pane == mpc;
    if (shift && pane.anchor != null && pane.anchor! < visibleEntries.length) {
      final a = pane.anchor! < index ? pane.anchor! : index;
      final b = pane.anchor! > index ? pane.anchor! : index;
      for (var i = a; i <= b; i++) {
        if (value) {
          pane.selected.add(visibleEntries[i].remotePath);
        } else {
          pane.selected.remove(visibleEntries[i].remotePath);
        }
      }
    } else if (value) {
      pane.selected.add(visibleEntries[index].remotePath);
    } else {
      pane.selected.remove(visibleEntries[index].remotePath);
    }
    pane.anchor = index;
    _notify();
  }

  void selectAll(CommanderPane pane) {
    final all = visible(pane).map((e) => e.remotePath).toSet();
    if (pane.selected.containsAll(all) && all.isNotEmpty) {
      pane.selected.clear();
    } else {
      pane.selected.addAll(all);
    }
    _notify();
  }

  void invertSelection(CommanderPane pane) {
    final visiblePaths = visible(pane).map((e) => e.remotePath).toSet();
    final next = <String>{};
    for (final path in visiblePaths) {
      if (!pane.selected.contains(path)) next.add(path);
    }
    pane.selected
      ..clear()
      ..addAll(next);
    _notify();
  }

  void clearSelection(CommanderPane pane) {
    if (pane.selected.isEmpty) return;
    pane.selected.clear();
    pane.anchor = null;
    _notify();
  }

  // -- Task runner -----------------------------------------------------------

  Future<bool> _runTransfer(
    String label,
    Future<void> Function(
      BatchCancelToken token,
      void Function(MpcTransferProgress) onProgress,
    ) body,
  ) async {
    final token = BatchCancelToken();
    _cancel = token;
    _transferLabel = label;
    _progress = null;
    _notify();
    var ok = false;
    try {
      await body(token, (progress) {
        if (!_disposed) {
          _progress = progress;
          _notify();
        }
      });
      ok = true;
    } on MpcTransferCancelled {
      say('Transfer cancelled.');
    } catch (error) {
      say(error.toString(), isError: true);
    } finally {
      if (!_disposed) {
        _cancel = null;
        _transferLabel = null;
        _progress = null;
        _notify();
      }
    }
    return ok;
  }

  Future<T?> _attempt<T>(Future<T> Function() body) async {
    try {
      return await body();
    } catch (error) {
      say(error.toString(), isError: true);
      return null;
    }
  }

  // -- Transfers -------------------------------------------------------------

  /// The names already in the folder that a transfer goes to. A folder other than the one shown
  /// is listed first, so dropping onto it asks before replacing too.
  Future<Iterable<String>?> _namesIn(CommanderPane pane, String dir) async {
    if (dir == pane.dir) return [for (final e in pane.entries) e.name];
    final entries = await _attempt(
      () => identical(pane, mpc)
          ? remote_mpc.listMpcDirectory(endpoint, dir)
          : local_fs.listLocalDirectory(dir, includeHidden: true),
    );
    return entries == null ? null : [for (final e in entries) e.name];
  }

  Future<bool> _confirmOverwrite(
    List<String> names,
    CommanderPane pane,
    String dir,
    String where,
  ) async {
    final inDir = await _namesIn(pane, dir);
    if (inDir == null || _disposed) return false;
    final existing = inDir.map((name) => name.toLowerCase()).toSet();
    final clashes = [
      for (final n in names)
        if (existing.contains(n.toLowerCase())) n,
    ];
    if (clashes.isEmpty) return true;
    final shown = clashes.take(5).join(', ');
    final more = clashes.length > 5 ? ' and ${clashes.length - 5} more' : '';
    final answer = await prompts.askConfirm(
      title: 'Replace existing items?',
      message:
          '$shown$more already exist${clashes.length == 1 ? 's' : ''} $where. '
          'Replace ${clashes.length == 1 ? 'it' : 'them'}?',
      confirmLabel: 'Replace',
      destructive: true,
      icon: Icons.warning_amber_rounded,
    );
    return answer != null;
  }

  Future<void> uploadPaths(List<String> paths, {String? targetDir}) async {
    final dir = targetDir ?? mpc.dir;
    if (dir == null || paths.isEmpty || transferring) return;
    final names = [for (final path in paths) p.basename(path)];
    if (!await _confirmOverwrite(names, mpc, dir, 'in the MPC folder')) return;
    if (_disposed) return;
    final ok = await _runTransfer(
      'Uploading',
      (token, onProgress) async {
        await remote_mpc.uploadLocalPathsToMpc(
          endpoint: endpoint,
          targetDir: dir,
          localPaths: paths,
          onProgress: onProgress,
          cancelToken: token,
        );
      },
    );
    if (ok) say('Upload finished.');
    if (!_disposed) await refresh(mpc);
  }

  Future<void> uploadFromLocalPane({String? targetDir}) async {
    final selected = local.selectedEntries;
    if (selected.isEmpty) {
      say('Select files or folders on ${isDesktop ? 'your computer' : 'your phone'} first.');
      return;
    }
    await uploadPaths([for (final e in selected) e.remotePath], targetDir: targetDir);
  }

  Future<void> uploadWithPicker({bool folder = false, String? targetDir}) async {
    if (folder) {
      final dir = await FilePicker.platform.getDirectoryPath(
        dialogTitle: 'Choose a folder to upload',
      );
      if (dir == null || _disposed) return;
      await uploadPaths([dir], targetDir: targetDir);
      return;
    }
    final picked = await FilePicker.platform.pickFiles(allowMultiple: true);
    if (picked == null || _disposed) return;
    await uploadPaths(
      [
        for (final f in picked.files)
          if (f.path != null) f.path!,
      ],
      targetDir: targetDir,
    );
  }

  Future<void> downloadSelected({
    List<MpcFileEntry>? only,
    bool shareOnly = false,
    String? destinationDir,
    bool isDual = false,
  }) async {
    final entries = only ?? mpc.selectedEntries;
    if (entries.isEmpty) {
      say('Select files or folders on the MPC first.');
      return;
    }
    if (transferring) return;

    String? destination = destinationDir;
    var refreshLocal = false;

    if (destination != null) {
      refreshLocal = local.dir != null &&
          (destination == local.dir || p.dirname(destination) == local.dir);
      if (!await _confirmOverwrite(
        [for (final e in entries) e.name],
        local,
        destination,
        'in the local folder',
      )) {
        return;
      }
    } else if (!shareOnly && isDual && local.dir != null) {
      destination = local.dir;
      refreshLocal = true;
      if (!await _confirmOverwrite(
        [for (final e in entries) e.name],
        local,
        destination!,
        'in the local folder',
      )) {
        return;
      }
    } else if (!shareOnly && isDesktop) {
      destination = await FilePicker.platform.getDirectoryPath(
        dialogTitle: 'Choose download folder',
      );
      if (destination == null || _disposed) return;
      if (!await _confirmOverwrite(
        [for (final e in entries) e.name],
        local,
        destination,
        'in the chosen folder',
      )) {
        return;
      }
    }

    if (_disposed) return;
    var savedToFiles = false;
    final ok = await _runTransfer(
      destination != null || !shareOnly ? 'Downloading' : 'Preparing share',
      (token, onProgress) async {
        if (destination != null) {
          await remote_mpc.downloadMpcEntriesToLocal(
            endpoint: endpoint,
            entries: entries,
            destinationDir: destination,
            onProgress: onProgress,
            cancelToken: token,
          );
        } else if (shareOnly) {
          await remote_mpc.downloadMpcEntriesForSharing(
            endpoint: endpoint,
            entries: entries,
            onProgress: onProgress,
            cancelToken: token,
          );
        } else {
          savedToFiles = await remote_mpc.saveMpcEntriesToFiles(
            endpoint: endpoint,
            entries: entries,
            onProgress: onProgress,
            cancelToken: token,
          );
        }
      },
    );
    if (ok) {
      if (destination != null) {
        say('Download finished.');
      } else if (shareOnly) {
        say('Prepared for sharing.');
      } else if (savedToFiles) {
        say('Saved to Files.');
      }
    }
    if (refreshLocal && !_disposed) await refresh(local);
  }

  void transferAcross({required bool isDual}) {
    if (_mpcActive) {
      unawaited(downloadSelected(isDual: isDual));
    } else {
      unawaited(uploadFromLocalPane());
    }
  }

  // -- File operations -------------------------------------------------------

  List<MpcFileEntry> _linkedProjectData(List<MpcFileEntry> selected, CommanderPane pane) {
    final names = {for (final e in pane.entries) e.name: e};
    final chosen = selected.map((e) => e.remotePath).toSet();
    final linked = <MpcFileEntry>[];
    for (final e in selected) {
      if (e.isDirectory || !e.name.toLowerCase().endsWith('.xpj')) continue;
      final sibling = names['${p.posix.basenameWithoutExtension(e.name)}_[ProjectData]'];
      if (sibling != null && sibling.isDirectory && !chosen.contains(sibling.remotePath)) {
        linked.add(sibling);
      }
    }
    return linked;
  }

  Future<bool> _confirmIfOpenOnMpc(List<MpcFileEntry> entries, String action) async {
    // A folder counts too: moving or deleting it takes the files open below it along.
    if (entries.isEmpty) return true;
    final held = await remote_mpc.checkMpcOpenFiles(endpoint, [for (final e in entries) e.remotePath]);
    final open = [
      for (final e in entries)
        if (held.contains(e.remotePath)) e.isDirectory ? 'a file in ${e.name}' : e.name,
    ];
    if (open.isEmpty || _disposed) return true;
    final answer = await prompts.askConfirm(
      title: 'The MPC is using this file',
      message:
          '${open.take(3).join(', ')}${open.length > 3 ? ' and ${open.length - 3} more' : ''} '
          '${open.length == 1 ? 'is' : 'are'} open in the MPC app right now. $action may break '
          'the open project or be overwritten when the MPC saves.',
      confirmLabel: 'Continue anyway',
      destructive: true,
      icon: Icons.warning_amber_rounded,
    );
    return answer != null;
  }

  Future<void> newFolder(CommanderPane pane) async {
    final dir = pane.dir;
    if (dir == null || transferring) return;
    final name = await prompts.askName(
      title: 'New folder',
      hint: 'Folder name',
      confirmLabel: 'Create',
    );
    if (name == null || _disposed) return;
    final ok = await _attempt(() async {
      if (pane.isMpc) {
        await remote_mpc.createMpcDirectory(endpoint, dir, name);
      } else {
        await local_fs.createLocalDirectory(dir, name);
      }
      return true;
    });
    if (ok == true && !_disposed) {
      say('Created folder "$name".');
      await refresh(pane);
    }
  }

  Future<void> renameEntry(CommanderPane pane, MpcFileEntry entry) async {
    if (transferring) return;
    final newName = await prompts.askName(
      title: 'Rename ${entry.isDirectory ? 'folder' : 'file'}',
      initialValue: entry.name,
      hint: 'New name',
      confirmLabel: 'Rename',
    );
    if (newName == null || newName == entry.name || _disposed) return;
    var includeData = false;
    if (pane.isMpc) {
      final linked = _linkedProjectData([entry], pane);
      if (linked.isNotEmpty) {
        final answer = await prompts.askConfirm(
          title: 'Rename linked project data?',
          message:
              'This project has a data folder "${linked.first.name}". '
              'Rename it as well so the project keeps working.',
          confirmLabel: 'Rename',
          checkboxLabel: 'Also rename "${linked.first.name}"',
        );
        if (answer == null || _disposed) return;
        includeData = answer.checked;
      }
      if (!await _confirmIfOpenOnMpc([entry], 'Renaming')) return;
    }
    if (_disposed) return;
    final ok = await _attempt(() async {
      if (pane.isMpc) {
        await remote_mpc.renameMpcEntry(
          endpoint,
          entry.remotePath,
          newName,
          includeProjectData: includeData,
        );
      } else {
        await local_fs.renameLocalEntry(entry.remotePath, newName);
      }
      return true;
    });
    if (ok == true && !_disposed) {
      await _stopPreviewIfAffected(pane, [entry]);
      say('Renamed to "$newName".');
      await refresh(pane);
    }
  }

  Future<void> _stopPreviewIfAffected(CommanderPane pane, List<MpcFileEntry> entries) async {
    final current = _preview;
    if (current == null || current.fromMpc != pane.isMpc) return;
    final affected = entries.any(
      (e) => current.sourcePath == e.remotePath || current.sourcePath.startsWith('${e.remotePath}/'),
    );
    if (affected) {
      await stopPreview();
    }
  }

  Future<void> deleteEntries(CommanderPane pane, List<MpcFileEntry> entries) async {
    if (entries.isEmpty || transferring) return;
    final linked = pane.isMpc ? _linkedProjectData(entries, pane) : const <MpcFileEntry>[];
    final label = entries.length == 1 ? '"${entries.first.name}"' : '${entries.length} items';
    final answer = await prompts.askConfirm(
      title: 'Delete $label?',
      message: pane.isMpc
          ? 'This permanently deletes ${entries.length == 1 ? 'it' : 'them'} from the MPC drive. '
                'Folders are deleted with everything inside.'
          : 'This permanently deletes ${entries.length == 1 ? 'it' : 'them'} from '
                '${isDesktop ? 'your computer' : 'your device'}. '
                'Folders are deleted with everything inside.',
      confirmLabel: 'Delete',
      destructive: true,
      icon: Icons.delete_outline,
      checkboxLabel: linked.isEmpty
          ? null
          : 'Also delete linked folder ${linked.map((e) => e.name).join(', ')}',
    );
    if (answer == null || _disposed) return;
    if (pane.isMpc && !await _confirmIfOpenOnMpc(entries, 'Deleting')) return;
    if (_disposed) return;
    final ok = await _attempt(() async {
      if (pane.isMpc) {
        await remote_mpc.deleteMpcEntries(
          endpoint,
          entries,
          includeProjectData: linked.isNotEmpty && answer.checked,
        );
      } else {
        await local_fs.deleteLocalEntries(entries);
      }
      return true;
    });
    if (ok == true && !_disposed) {
      await _stopPreviewIfAffected(pane, entries);
      say('Deleted $label.');
      await refresh(pane);
    }
  }

  Future<void> executeMpcMoveOrCopy(
    CommanderPane sourcePane,
    List<MpcFileEntry> entries,
    String dest, {
    required bool move,
    CommanderPane? refreshAlso,
  }) async {
    if (entries.isEmpty || transferring) return;
    if (sourcePane.dir == dest) return;
    var includeData = false;
    if (move) {
      final linked = _linkedProjectData(entries, sourcePane);
      if (linked.isNotEmpty) {
        final answer = await prompts.askConfirm(
          title: 'Move linked project data?',
          message:
              'This project has a data folder "${linked.first.name}". '
              'Move it too so the project keeps working.',
          confirmLabel: 'Move',
          checkboxLabel: 'Also move "${linked.first.name}"',
        );
        if (answer == null || _disposed) return;
        includeData = answer.checked;
      }
      if (!await _confirmIfOpenOnMpc(entries, 'Moving')) return;
    }
    if (_disposed) return;
    final ok = await _attempt(() async {
      if (move) {
        await remote_mpc.moveMpcEntries(
          endpoint,
          entries,
          dest,
          includeProjectData: includeData,
        );
      } else {
        await remote_mpc.copyMpcEntries(endpoint, entries, dest);
      }
      return true;
    });
    if (ok == true && !_disposed) {
      if (move) await _stopPreviewIfAffected(sourcePane, entries);
      say('${move ? 'Moved' : 'Copied'} ${entries.length} item${entries.length == 1 ? '' : 's'}.');
      await refresh(sourcePane);
      if (refreshAlso != null && refreshAlso != sourcePane && !_disposed) {
        await refresh(refreshAlso);
      }
    }
  }

  Future<void> moveOrCopyWithPicker(
    CommanderPane pane,
    List<MpcFileEntry> entries, {
    required bool move,
  }) async {
    if (entries.isEmpty || transferring || _drives.isEmpty) return;
    final dest = await prompts.pickMpcFolder(
      drives: _drives,
      startDir: pane.dir ?? _drives.first.path,
      title: move ? 'Move to…' : 'Copy to…',
    );
    if (dest == null || _disposed) return;
    await executeMpcMoveOrCopy(pane, entries, dest, move: move);
  }

  Future<void> handleDrop(
    DragPayload payload,
    CommanderPane targetPane,
    String targetDir,
  ) async {
    if (transferring) return;
    if (payload.source.isMpc && targetPane.isMpc) {
      await executeMpcMoveOrCopy(
        payload.source,
        payload.entries,
        targetDir,
        move: _dragMoves,
        refreshAlso: targetPane,
      );
      return;
    }
    if (!payload.source.isMpc && targetPane.isMpc) {
      await uploadPaths(
        [for (final e in payload.entries) e.remotePath],
        targetDir: targetDir,
      );
      return;
    }
    if (payload.source.isMpc && !targetPane.isMpc) {
      await downloadSelected(
        only: payload.entries,
        destinationDir: targetDir,
      );
    }
  }

  // -- Edit with live sync ---------------------------------------------------

  Future<void> editEntry(MpcFileEntry entry, {String? appPath}) async {
    if (entry.isDirectory || !isDesktop) return;
    if (!await _confirmIfOpenOnMpc([entry], 'Editing')) return;
    if (_disposed) return;
    try {
      await mpcEditSessions.openForEdit(endpoint: endpoint, entry: entry, appPath: appPath);
      say('Opened "${entry.name}". Save it in the editor and it goes back to the MPC.');
    } catch (error) {
      say(error.toString(), isError: true);
    }
  }

  Future<void> openWith(MpcFileEntry entry) async {
    if (entry.isDirectory) return;
    final choice = await prompts.pickOpenWith(entry.name);
    if (choice == null || _disposed) return;
    if (choice.remember) await mpcEditSessions.setPreferredEditor(choice.app.path);
    await editEntry(entry, appPath: choice.app.path);
  }

  Future<void> processWavEntries(CommanderPane pane, List<MpcFileEntry> entries) async {
    if (transferring) return;
    if (!pane.isMpc) {
      say('WAV processing is available for files on the MPC.');
      return;
    }
    final wavs = [
      for (final e in entries)
        if (isWavEntry(e)) e,
    ];
    if (wavs.isEmpty) {
      say('Select one or more .wav files first.');
      return;
    }
    if (!await _confirmIfOpenOnMpc(wavs, 'Processing')) return;
    if (_disposed) return;
    final dir = pane.dir;
    final base = dir != null && dir.isNotEmpty ? p.posix.basename(dir) : '';
    final folderLabel = base.isNotEmpty && base != '/' ? base : (deviceTitle ?? 'MPC');
    final modified = await prompts.openWavProcessDialog(endpoint, folderLabel, wavs);
    if (modified && !_disposed) {
      await refresh(pane);
    }
  }

  Future<void> separateStemsEntry(CommanderPane pane, MpcFileEntry entry) async {
    if (transferring) return;
    if (entry.isDirectory || !isMpcAudioFile(entry.name)) {
      say('Select an audio file to separate stems.');
      return;
    }
    final created = await prompts.openStemSeparationDialog(
      pane.isMpc ? endpoint : null,
      entry,
      isLocal: !pane.isMpc,
    );
    if (created && !_disposed) {
      await refresh(pane);
    }
  }

  // -- Audio preview ---------------------------------------------------------

  Future<void> previewEntry(MpcFileEntry entry, {required bool fromMpc}) async {
    final current = _preview;
    if (current != null &&
        current.sourcePath == entry.remotePath &&
        current.fromMpc == fromMpc &&
        !current.loading) {
      await togglePreview();
      return;
    }
    await commanderBridge.audioStop();
    if (_disposed) return;
    final target = PreviewTarget(name: entry.name, fromMpc: fromMpc, sourcePath: entry.remotePath);
    _preview = target;
    _audio = const CommanderAudioState();
    _notify();
    try {
      final path = fromMpc
          ? await remote_mpc.prepareMpcPreviewFile(endpoint: endpoint, entry: entry)
          : entry.remotePath;
      if (_disposed || _preview != target) return;
      final duration = await commanderBridge.audioPlay(path);
      if (_disposed || _preview != target) return;
      target.loading = false;
      _audioTimer?.cancel();
      _audioTimer = Timer.periodic(
        const Duration(milliseconds: 250),
        (_) => unawaited(_pollAudio()),
      );
      _audio = CommanderAudioState(playing: true, durationMs: duration, filePath: path);
      _notify();
    } catch (error) {
      if (_disposed || _preview != target) return;
      _preview = null;
      _notify();
      say(error.toString(), isError: true);
    }
  }

  Future<void> _pollAudio() async {
    final target = _preview;
    if (_disposed || target == null || target.loading) return;
    try {
      final state = await commanderBridge.audioState();
      if (_disposed || _preview != target) return;
      _audio = state;
      _notify();
    } catch (_) {}
  }

  Future<void> togglePreview() async {
    final target = _preview;
    if (_disposed || target == null || target.loading) return;
    final state = await commanderBridge.audioState();
    if (_disposed) return;
    if (state.playing) {
      await commanderBridge.audioPause();
    } else if (state.durationMs > 0 &&
        state.positionMs >= state.durationMs - 200 &&
        state.filePath != null) {
      await commanderBridge.audioPlay(state.filePath!);
    } else if (state.filePath == null) {
      return;
    } else {
      await commanderBridge.audioResume();
    }
    await _pollAudio();
  }

  Future<void> seekPreview(int ms) async {
    await commanderBridge.audioSeek(ms);
    await _pollAudio();
  }

  Future<void> stopPreview() async {
    _audioTimer?.cancel();
    await commanderBridge.audioStop();
    if (!_disposed) {
      _preview = null;
      _audio = const CommanderAudioState();
      _notify();
    }
  }
}
