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
  final Set<String> selected = <String>{};
  int? anchor;
  final TextEditingController filter = TextEditingController();

  List<MpcFileEntry> get visible {
    final q = query.trim().toLowerCase();
    if (q.isEmpty) return entries;
    return [
      for (final e in entries)
        if (e.name.toLowerCase().contains(q)) e,
    ];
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

class _MpcFileBrowserScreenState extends State<MpcFileBrowserScreen> {
  final _Pane _mpc = _Pane(isMpc: true);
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

  final FocusNode _focus = FocusNode(debugLabel: 'commander');

  bool get _transferring => _cancel != null;
  _Pane get _activePane => _mpcActive ? _mpc : _local;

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
    _mpc.filter.dispose();
    _local.filter.dispose();
    super.dispose();
  }

  void _say(String message, {bool isError = false}) {
    if (!mounted) return;
    showStudioSnackBar(context, message, isError: isError);
  }

  // -- Loading -----------------------------------------------------------------

  Future<void> _initLocal() async {
    if (!local_fs.localFsSupported || !isDesktop) return;
    final folders = await local_fs.localQuickFolders();
    if (!mounted) return;
    setState(() => _quickFolders = folders);
    if (folders.isNotEmpty) {
      final start = folders.firstWhere((f) => f.label == 'Downloads', orElse: () => folders.first);
      await _openDir(_local, start.path, root: '/');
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
        final target = keep ?? drives.first;
        await _openDir(_mpc, _mpc.dir != null && keep != null ? _mpc.dir! : target.path, root: target.path);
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
      final all = pane.visible.map((e) => e.remotePath).toSet();
      if (pane.selected.containsAll(all) && all.isNotEmpty) {
        pane.selected.clear();
      } else {
        pane.selected.addAll(all);
      }
    });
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

  Future<void> _downloadSelected({List<MpcFileEntry>? only}) async {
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
    final ok = await _runTransfer(
      'Downloading',
      (token, onProgress) async {
        if (destination != null) {
          await remote_mpc.downloadMpcEntriesToLocal(
            endpoint: widget.endpoint,
            entries: entries,
            destinationDir: destination,
            onProgress: onProgress,
            cancelToken: token,
          );
        } else {
          await remote_mpc.downloadMpcEntriesForSharing(
            endpoint: widget.endpoint,
            entries: entries,
            onProgress: onProgress,
            cancelToken: token,
          );
        }
      },
    );
    if (ok) _say(destination != null ? 'Download finished.' : 'Prepared for sharing.');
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

  Future<void> _moveOrCopy(List<MpcFileEntry> entries, {required bool move}) async {
    if (entries.isEmpty || _transferring || _drives.isEmpty) return;
    final dest = await showMpcFolderPicker(
      context,
      endpoint: widget.endpoint,
      drives: _drives,
      startDir: _mpc.dir ?? _drives.first.path,
      title: move ? 'Move to…' : 'Copy to…',
    );
    if (dest == null || !mounted) return;
    var includeData = false;
    if (move) {
      final linked = _linkedProjectData(entries, _mpc);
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
      await _refresh(_mpc);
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

  bool get _isDual => MediaQuery.sizeOf(context).width >= 900 && local_fs.localFsSupported && isDesktop;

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
    if (key == LogicalKeyboardKey.space && !typing) {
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

    return Scaffold(
      backgroundColor: colours.surfaceContainerLow,
      appBar: AppBar(
        centerTitle: false,
        title: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            const Text('File Commander', style: TextStyle(fontSize: 16, fontWeight: FontWeight.w700)),
            Text(widget.deviceTitle ?? widget.endpoint, style: tokens.caption),
          ],
        ),
        actions: [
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
                    if (dual) unawaited(_refresh(_local));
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
                    final hPad = bounds.maxWidth < 600 ? 12.0 : 24.0;
                    return Padding(
                      padding: EdgeInsets.fromLTRB(hPad, 12, hPad, 16),
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.stretch,
                        children: [
                          Expanded(
                            child: dual
                                ? Row(
                                    crossAxisAlignment: CrossAxisAlignment.stretch,
                                    children: [
                                      Expanded(child: _buildPane(_local, dual: true)),
                                      _buildCentreButtons(tokens),
                                      Expanded(child: _buildPane(_mpc, dual: true)),
                                    ],
                                  )
                                : _buildPane(_mpc, dual: false),
                          ),
                          SizedBox(height: tokens.spaceSm),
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
                            SizedBox(height: tokens.spaceSm),
                          ],
                          if (_transferring)
                            TransferBar(
                              label: _transferLabel ?? 'Working',
                              progress: _progress,
                              onCancel: () => _cancel?.cancel(),
                            ),
                        ],
                      ),
                    );
                  },
                ),
        ),
      ),
    );
  }

  Widget _buildCentreButtons(StudioTokens tokens) {
    return Padding(
      padding: EdgeInsets.symmetric(horizontal: tokens.spaceSm),
      child: Column(
        mainAxisAlignment: MainAxisAlignment.center,
        children: [
          IconButton.filledTonal(
            tooltip: 'Upload selected to the MPC (F5)',
            onPressed: _transferring ? null : () => unawaited(_uploadFromLocalPane()),
            icon: const Icon(Icons.arrow_forward),
          ),
          SizedBox(height: tokens.spaceSm),
          IconButton.filledTonal(
            tooltip: 'Download selected to this computer (F5)',
            onPressed: _transferring ? null : () => unawaited(_downloadSelected()),
            icon: const Icon(Icons.arrow_back),
          ),
        ],
      ),
    );
  }

  Widget _buildPane(_Pane pane, {required bool dual}) {
    final tokens = context.studio;
    final active = dual && pane.isMpc == _mpcActive;
    return Listener(
      onPointerDown: (_) {
        if (dual && _mpcActive != pane.isMpc) setState(() => _mpcActive = pane.isMpc);
      },
      child: Container(
        decoration: BoxDecoration(
          color: tokens.surface1,
          borderRadius: BorderRadius.circular(tokens.radiusMd),
          border: Border.all(
            color: active ? tokens.accent : tokens.borderSubtle,
            width: active ? 1.6 : 1,
          ),
        ),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            _buildPaneHeader(pane, tokens),
            _buildNavRow(pane, tokens),
            if (pane.selected.isNotEmpty) _buildSelectionBar(pane, tokens, dual),
            Divider(height: 1, color: tokens.borderSubtle),
            Expanded(child: _buildEntries(pane, tokens)),
          ],
        ),
      ),
    );
  }

  String _driveText(MpcDrive d) {
    final free = d.freeBytes;
    return free == null ? d.label : '${d.label} · ${formatBytes(free)} free';
  }

  Widget _buildPaneHeader(_Pane pane, StudioTokens tokens) {
    return Padding(
      padding: EdgeInsets.fromLTRB(tokens.spaceMd, tokens.spaceSm, tokens.spaceMd, 0),
      child: Wrap(
        spacing: tokens.spaceSm,
        runSpacing: tokens.spaceXs,
        crossAxisAlignment: WrapCrossAlignment.center,
        children: [
          Icon(pane.isMpc ? Icons.storage_outlined : Icons.computer_outlined, size: 17, color: tokens.accent),
          Text(pane.isMpc ? 'MPC' : 'This computer', style: tokens.bodyStrong),
          if (pane.isMpc) ...[
            if (_loadingDrives)
              const SizedBox(width: 16, height: 16, child: CircularProgressIndicator(strokeWidth: 2))
            else if (_drives.isEmpty)
              Text('No mounted drives found', style: tokens.caption)
            else
              for (final drive in _drives)
                ChoiceChip(
                  visualDensity: VisualDensity.compact,
                  label: Text(_driveText(drive)),
                  selected: pane.root == drive.path,
                  onSelected: _transferring ? null : (_) => unawaited(_openDir(_mpc, drive.path, root: drive.path)),
                ),
            if (_mode != MpcTransportMode.unknown)
              Tooltip(
                message: _mode == MpcTransportMode.sftp
                    ? 'Files move over SFTP.'
                    : 'This MPC has no SFTP service, so files move over the SSH shell instead. Everything still works.',
                child: Container(
                  padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 2),
                  decoration: BoxDecoration(
                    color: (_mode == MpcTransportMode.sftp ? tokens.success : tokens.warning).withValues(alpha: 0.14),
                    borderRadius: BorderRadius.circular(tokens.radiusPill),
                  ),
                  child: Text(_mode == MpcTransportMode.sftp ? 'SFTP' : 'SSH fallback', style: tokens.caption),
                ),
              ),
          ] else ...[
            for (final folder in _quickFolders)
              ActionChip(
                visualDensity: VisualDensity.compact,
                label: Text(folder.label),
                onPressed: _transferring ? null : () => unawaited(_openDir(_local, folder.path, root: '/')),
              ),
            TextButton.icon(
              onPressed: _transferring ? null : () => unawaited(_chooseLocalFolder()),
              icon: const Icon(Icons.folder_open, size: 16),
              label: const Text('Choose folder…'),
            ),
          ],
        ],
      ),
    );
  }

  Widget _buildNavRow(_Pane pane, StudioTokens tokens) {
    return Padding(
      padding: EdgeInsets.fromLTRB(tokens.spaceSm, tokens.spaceXs, tokens.spaceSm, tokens.spaceXs),
      child: Row(
        children: [
          IconButton(
            tooltip: 'Up one folder',
            visualDensity: VisualDensity.compact,
            onPressed: _canGoUp(pane) && !_transferring ? () => _goUp(pane) : null,
            icon: const Icon(Icons.arrow_upward, size: 18),
          ),
          Expanded(flex: 3, child: _buildBreadcrumbs(pane, tokens)),
          SizedBox(width: tokens.spaceSm),
          SizedBox(
            width: 150,
            child: TextField(
              controller: pane.filter,
              decoration: const InputDecoration(
                isDense: true,
                prefixIcon: Icon(Icons.search, size: 16),
                hintText: 'Filter…',
                border: OutlineInputBorder(),
                contentPadding: EdgeInsets.symmetric(horizontal: 8, vertical: 8),
              ),
              onChanged: (v) => setState(() => pane.query = v),
            ),
          ),
          if (_isDual) ...[
            IconButton(
              tooltip: 'New folder (F7)',
              visualDensity: VisualDensity.compact,
              onPressed: pane.dir == null || _transferring ? null : () => unawaited(_newFolder(pane)),
              icon: const Icon(Icons.create_new_folder_outlined, size: 18),
            ),
          ],
        ],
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
          if (pane.isMpc)
            FilledButton.icon(
              onPressed: _transferring ? null : () => unawaited(_downloadSelected()),
              icon: const Icon(Icons.download_outlined, size: 16),
              label: Text(isDesktop ? 'Download' : 'Share'),
            )
          else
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
    final visible = pane.visible;
    if (visible.isEmpty) {
      return Center(child: Text(pane.entries.isEmpty ? 'This folder is empty.' : 'No matching items.', style: tokens.caption));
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
              Icon(
                entry.isDirectory ? Icons.folder : commanderFileIcon(entry.name),
                color: entry.isDirectory ? tokens.accent : tokens.textSecondary,
                size: 21,
              ),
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
        );
      },
    );
  }

  Widget _rowMenu(_Pane pane, MpcFileEntry entry, StudioTokens tokens) {
    return PopupMenuButton<String>(
      enabled: !_transferring,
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
        if (pane.isMpc) PopupMenuItem(value: 'download', child: Text(isDesktop ? 'Download' : 'Share')),
        if (!pane.isMpc) const PopupMenuItem(value: 'upload', child: Text('Upload to MPC')),
        if (pane.isMpc) const PopupMenuItem(value: 'copy', child: Text('Copy to…')),
        if (pane.isMpc) const PopupMenuItem(value: 'move', child: Text('Move to…')),
        const PopupMenuItem(value: 'rename', child: Text('Rename')),
        PopupMenuItem(value: 'delete', child: Text('Delete', style: TextStyle(color: tokens.danger))),
      ],
    );
  }
}
