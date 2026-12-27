// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';
import 'dart:convert';

import 'package:file_picker/file_picker.dart';
import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../core/bridge_types.dart';
import '../state/lan_session_cubit.dart';
import '../state/ui_effect_cubit.dart';
import '../core/lossless_json.dart';
import '../core/plugin_export.dart';
import '../document.dart';
import '../core/plugin_export_layout.dart';
import '../core/skin_projects.dart';
import '../core/skin_store.dart';
import '../diagnostic_log_dialog.dart';
import '../platform/skin_store_default.dart';
import 'lan_backup.dart';
import 'lan_device.dart';
import 'lan_sessions.dart';
import 'project_link.dart';
import 'xl_remote_view.dart';
import 'xl_screen.dart';

export 'lan_sessions.dart' show lanStatus, reconnectLastMpc;

bool get lanAvailable => true;
bool get lanLinked => lanStatus.value != null;
bool get xlCutoffAvailable => _device?.xlCutoffReady == true && _target?.previewSupported == true;
MpcLanDevice? get _device => activeSession?.device;
MpcLanTarget? get _target => activeSession?.target;
set _target(MpcLanTarget? target) => activeSession?.target = target;

({String? touchBinary, String? midiPort}) activeMpcCapabilities() =>
    (touchBinary: _device?.remoteTouchBinary, midiPort: _device?.midiOutputLabel);

Future<String?> detectActiveMpcMidiPort() async => await _device?.detectMidiOutput();

void setActiveMpcCustomMidiPort(String? port) {
  final device = _device;
  if (device == null) return;
  final trimmed = port?.trim();
  device.customMidiPort = trimmed == null || trimmed.isEmpty ? null : trimmed;
}

Future<Json?> newFromMpcLan(
  BuildContext context, {
  bool startAdding = false,
  MpcAddress? prefill,
}) => showDialog<Json>(
  context: context,
  barrierDismissible: false,
  builder: (_) => _LanDialog(startAdding: startAdding, prefill: prefill),
);

Future<void> showMpcLan(
  BuildContext context,
  Future<PluginExportPlan> Function() prepare,
  void Function() check,
  StudioDocument document,
) => showDialog<void>(
  context: context,
  barrierDismissible: false,
  builder: (_) => _LanDialog(prepare: prepare, check: check, document: document),
);

Future<Widget?> armXlFilterTouch(
  BuildContext context,
  Future<PluginExportPlan> Function() prepare,
  void Function() check,
  (int, int) anchor,
) async {
  final session = _device, target = _target;
  if (session == null ||
      target == null ||
      !xlCutoffAvailable ||
      !await session.hasXlHelpers(liveView: true) ||
      (await session.catalogue(target))?.pages.values
              .any((p) => p['touchControls']?['cutoff'] is List) !=
          true) {
    throw const CoreError(
      'Connect to the matching installed instrument over the MPC network session first.',
    );
  }
  if (!context.mounted || !identical(session, _device) || !identical(target, _target)) {
    return null;
  }
  final accepted = await showDialog<bool>(
    context: context,
    builder: (dialog) => AlertDialog(
      title: const Text('Control Filter 1 on XL'),
      content: Text(
        'Confirm that the awake Filter 1 screen on ${session.peer} shows the Cutoff knob and that your MPC project is saved. '
        'Studio shows the live XL screen and sends a touch drag when you move Cutoff.',
      ),
      actions: [
        TextButton(onPressed: () => Navigator.pop(dialog, false), child: const Text('Cancel')),
        FilledButton(
          onPressed: () => Navigator.pop(dialog, true),
          child: const Text('Enable XL Cutoff'),
        ),
      ],
    ),
  );
  if (accepted != true || !context.mounted) return null;
  final source = await (await prepare()).runtimeSnapshot();
  check();
  final (layout, caption) = await session.verifyXlFilterTouch(target, source, anchor.$1, anchor.$2);
  check();
  Future<void> drag(int x, int y, int delta) async {
    check();
    if (!identical(_device, session) || !identical(_target, target)) {
      throw const CoreError('The MPC connection changed. Enable live Cutoff again.');
    }
    if ((x, y) != anchor) {
      throw const CoreError('The Cutoff position changed. Enable live control again.');
    }
    await session.dragXlFilterCutoff(target, layout, caption, x, y, delta);
  }

  return XlRemoteView(
    endpoint: session.peer,
    frames: session.watchXlScreen,
    drag: drag,
    anchor: anchor,
  );
}

Future<bool?> _chooseEditorSource(BuildContext context) => showDialog<bool>(
  context: context,
  builder: (context) => AlertDialog(
    title: const Text('Which skin should Studio edit?'),
    content: const Text('The MPC skin changed since this project was linked.'),
    actions: [
      TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
      OutlinedButton(
        onPressed: () => Navigator.pop(context, false),
        child: const Text('Keep editing Studio skin'),
      ),
      FilledButton(
        onPressed: () => Navigator.pop(context, true),
        child: const Text('Update project from MPC'),
      ),
    ],
  ),
);

Future<void> reconcileMpcProject(BuildContext context, StudioDocument doc) async {
  final effects = context.read<UiEffectCubit>();
  final session = activeSession, project = doc.activeProject;
  final skin = project?['path'];
  final revision = doc.inspection?['revision'];
  if (session == null || doc.busy || skin is! String || revision is! String) return;
  try {
    final link = (await readMpcLinks(skin))
        .where((row) => row.device == session.projectIdentity)
        .firstOrNull;
    if (link == null) return;
    final target = (await session.device.targets())
        .where((row) => row.path == link.path)
        .firstOrNull;
    if (target == null) return;
    final files = await session.device.readSkin(target);
    final remote = mpcSkinRevision(files);
    bool current() =>
        context.mounted &&
        ModalRoute.of(context)?.isCurrent == true &&
        identical(activeSession, session) &&
        identical(doc.activeProject, project) &&
        doc.inspection?['revision'] == revision &&
        !doc.busy;
    if (!current()) return;
    session.target = target;
    if (!context.mounted || remote == link.revision) return;
    final update = await _chooseEditorSource(context);
    if (update == null || !current()) return;
    if (update) {
      final catalogue = await session.device.catalogue(target);
      if (!current()) return;
      await doc.takeMpcSkin(files, expectedRevision: revision, catalogue: catalogue);
    }
    await saveMpcLink(skin, MpcProjectLink(session.projectIdentity, target.path, remote));
  } catch (error) {
    if (context.mounted &&
        identical(doc.activeProject, project) &&
        ModalRoute.of(context)?.isCurrent == true) {
      effects.showSnackBar(
        error is CoreError ? error.message : 'Could not compare the linked MPC skin.',
      );
    }
  }
}

class _LanDialog extends StatefulWidget {
  const _LanDialog({
    this.prepare,
    this.check,
    this.document,
    this.startAdding = false,
    this.prefill,
  });
  final StudioDocument? document;
  final Future<PluginExportPlan> Function()? prepare;
  final void Function()? check;
  final bool startAdding;
  final MpcAddress? prefill;

  @override
  State<_LanDialog> createState() => _LanDialogState();
}

class _LanDialogState extends State<_LanDialog> {
  late final _host = TextEditingController(
    text: widget.prefill?.host ?? lastMpcAddress?.host ?? '',
  );
  late final _port = TextEditingController(
    text: (widget.prefill?.port ?? lastMpcAddress?.port)?.toString() ?? '22',
  );
  late final _username = TextEditingController(
    text: widget.prefill?.user ?? lastMpcAddress?.user ?? 'root',
  );
  final _password = TextEditingController();
  late final LanSessionCubit _cubit = LanSessionCubit(
    effects: context.read<UiEffectCubit>(),
    onSessionRefresh: _listTargets,
  );

  List<MpcLanTarget> get _targets => _cubit.state.targets;
  String? get _privateKey => _cubit.state.privateKey;
  String? get _keyName => _cubit.state.keyName;
  String? get _error => _cubit.state.error;
  String? get _status => _cubit.state.status;
  bool get _busy => _cubit.state.busy;
  bool get _adding => _cubit.state.adding;
  bool get _rememberCredentials => _cubit.state.rememberCredentials;
  Set<(String, String, String)> get _reviewed => _cubit.state.reviewed;

  @override
  void initState() {
    super.initState();
    if (widget.startAdding) {
      _cubit.setAdding(true);
    } else if (_device != null) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (mounted && _device != null) _run(_listTargets);
      });
    }
  }

  @override
  void dispose() {
    unawaited(_cubit.close());
    _host.dispose();
    _port.dispose();
    _username.dispose();
    _password.dispose();
    super.dispose();
  }

  Future<void> _run(Future<void> Function() action) => _cubit.runAction(action);

  Future<void> _listTargets() async {
    final connection = activeSession;
    if (connection == null) return;
    final session = connection.device;
    final targets = await session.targets();
    if (!mounted || !identical(connection, activeSession)) return;
    final projectPath = widget.document?.activeProject?['path'];
    final links = projectPath is String
        ? await readMpcLinks(projectPath)
        : const <MpcProjectLink>[];
    if (!mounted || !identical(connection, activeSession)) return;
    final associated = links.where((link) => link.device == connection.projectIdentity).firstOrNull;
    final doc = widget.document;
    final matched = _matchMpcTarget(
      targets: targets,
      links: links,
      deviceIdentity: connection.projectIdentity,
      isSynthyBoy: doc != null && !doc.generic,
      nameHints: [
        if (doc?.activeProject?['name'] case final String n when n.trim().isNotEmpty) n,
        if (doc != null && doc.binding.name.trim().isNotEmpty) doc.binding.name,
        if (doc?.source case final String src when src.trim().isNotEmpty) p.basename(src),
      ],
      currentTargetPath: _target?.path,
    );
    _target = matched;
    _cubit.setTargetsResult(
      targets,
      connection,
      status: targets.isEmpty
          ? 'No installed native plugin skins were found on the MPC storage.'
          : 'Connected to ${session.peer}.',
    );
    if (matched != null && associated?.path == matched.path) {
      await _compareProject(connection, matched);
    }
  }

  Future<void> _rememberSelectedTarget(MpcLanTarget target) async {
    final projectPath = widget.document?.activeProject?['path'];
    final connection = activeSession;
    if (projectPath is! String || connection == null) return;
    final links = await readMpcLinks(projectPath);
    final existing = links.where((l) => l.device == connection.projectIdentity).firstOrNull;
    final revision = existing?.path == target.path ? existing!.revision : '';
    await saveMpcLink(projectPath, MpcProjectLink(connection.projectIdentity, target.path, revision));
  }

  MpcLanTarget? _matchMpcTarget({
    required List<MpcLanTarget> targets,
    required List<MpcProjectLink> links,
    required String deviceIdentity,
    required bool isSynthyBoy,
    required List<String> nameHints,
    String? currentTargetPath,
  }) {
    if (targets.isEmpty) return null;

    // 1. Saved link for this exact MPC device.
    final deviceLink = links.where((l) => l.device == deviceIdentity).firstOrNull;
    if (deviceLink != null) {
      final exact = targets.where((t) => t.path == deviceLink.path).firstOrNull;
      if (exact != null) return exact;
    }

    // 2. Saved link from another MPC with the same plugin folder label.
    for (final link in links) {
      final linkLabel = p.posix.basename(p.posix.dirname(link.path)).toLowerCase();
      if (linkLabel.isEmpty) continue;
      final byLabel = targets.where((t) => t.label.toLowerCase() == linkLabel).firstOrNull;
      if (byLabel != null) return byLabel;
    }

    String pluginSegment(MpcLanTarget t) {
      final parts = t.label.split(' - ');
      return parts.last.trim();
    }

    // 3. Built-in SynthyBoy catalogue project.
    if (isSynthyBoy) {
      final exact = targets
          .where((t) => pluginSegment(t).toLowerCase() == 'synthyboy')
          .firstOrNull;
      if (exact != null) return exact;
    }

    // 4. Match project / binding / source name hints against plugin label.
    String norm(String s) => s.toLowerCase().replaceAll(RegExp(r'[^a-z0-9]'), '');
    for (final hint in nameHints) {
      final h = norm(hint);
      if (h.isEmpty) continue;
      final segExact = targets.where((t) => norm(pluginSegment(t)) == h).firstOrNull;
      if (segExact != null) return segExact;

      final uniqueContains = targets.where((t) {
        final seg = norm(pluginSegment(t));
        final full = norm(t.label);
        return (seg.length >= 4 && h.contains(seg)) ||
            (h.length >= 4 && full.contains(h));
      }).toList();
      if (uniqueContains.length == 1) return uniqueContains.single;
    }

    // 5. Keep current selection if still valid.
    if (currentTargetPath != null) {
      final current = targets.where((t) => t.path == currentTargetPath).firstOrNull;
      if (current != null) return current;
    }

    // 6. Single-target fallback.
    return targets.length == 1 ? targets.first : null;
  }

  Future<void> _connect() async {
    final host = _host.text.trim();
    final port = int.tryParse(_port.text.trim()) ?? 0;
    final address = MpcAddress(host, port, _username.text.trim());
    final pinned = await mpcSecureStorage.read(key: address.pinKey);
    final password = _password.text;
    final privateKey = _privateKey;
    String? acceptedKey;
    final candidate = await MpcLanDevice.connect(
      host: host,
      port: port,
      user: address.user,
      password: password,
      privateKey: privateKey,
      trust: (key) async {
        if (pinned == key) return true;
        if (!mounted) return false;
        final isMismatch = pinned != null;
        final isLegacy = isMismatch && !pinned.contains('SHA256:');
        final accept = await showDialog<bool>(
          context: context,
          builder: (context) => AlertDialog(
            title: Text(
              isLegacy
                  ? 'Update MPC fingerprint'
                  : isMismatch
                  ? 'MPC fingerprint changed'
                  : 'Verify the MPC fingerprint',
            ),
            content: Column(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text(
                  isLegacy
                      ? 'The saved SSH fingerprint for $host:$port uses an older format. Verify and trust the new SHA-256 fingerprint below to continue.'
                      : isMismatch
                      ? 'WARNING: The SSH fingerprint for $host:$port has changed since your last connection. Only continue if you changed the device or reset its SSH key.'
                      : 'Compare this SSH fingerprint with your MPC at $host:$port before continuing.',
                ),
                if (isMismatch && !isLegacy) ...[
                  const SizedBox(height: 8),
                  Text('Previous: $pinned', style: const TextStyle(fontSize: 12)),
                ],
                const SizedBox(height: 12),
                SelectableText(key),
              ],
            ),
            actions: [
              TextButton(
                onPressed: () => Navigator.pop(context, false),
                child: const Text('Cancel'),
              ),
              FilledButton(
                onPressed: () => Navigator.pop(context, true),
                child: Text(isMismatch ? 'Trust new fingerprint' : 'Trust this fingerprint'),
              ),
            ],
          ),
        );
        if (accept == true) {
          acceptedKey = key;
          return true;
        }
        if (isMismatch && mounted) {
          _cubit.setStatus('The saved fingerprint differs. The connection was refused.');
        }
        return false;
      },
    );
    try {
      final verified = acceptedKey ?? pinned;
      if (verified == null) throw const CoreError('Verify the MPC fingerprint first.');
      if (acceptedKey != null) {
        await mpcSecureStorage.write(key: address.pinKey, value: verified);
      }
      if (_rememberCredentials && (password.isNotEmpty || privateKey != null)) {
        await mpcSecureStorage.write(
          key: address.credentialKey,
          value: jsonEncode({'password': password, if (privateKey != null) 'key': privateKey}),
        );
      } else {
        await mpcSecureStorage.delete(key: address.credentialKey);
      }
      await rememberMpc(address);
      if (!mounted) {
        candidate.close();
        return;
      }
      _cubit.setAdding(false);
      registerMpc(LanSession(candidate, verified, address), activate: true);
      _password.clear();
      _cubit.setPrivateKey(null, null);
    } catch (_) {
      candidate.close();
      rethrow;
    }
    await _listTargets();
  }

  Future<void> _selectKey() async {
    final result = await FilePicker.platform.pickFiles(type: FileType.any, withData: true);
    final file = result?.files.single;
    if (file == null || !mounted) return;
    final bytes = file.bytes;
    if (bytes == null || bytes.length > 32 * 1024) {
      throw const CoreError('Choose an SSH private key up to 32 KB.');
    }
    final key = utf8.decode(bytes);
    if (!key.startsWith('-----BEGIN ') || !key.contains('PRIVATE KEY-----')) {
      throw const CoreError('Expected an OpenSSH or PEM private key.');
    }
    _cubit.setPrivateKey(key, file.name);
  }

  bool _isCurrentTarget(LanSession connection, MpcLanTarget target) =>
      mounted && identical(activeSession, connection) && _target?.path == target.path;

  Future<Json> _save(
    MpcLanTarget target,
    PluginFiles files, {
    bool backup = false,
  }) => importSkinFiles(
    appStore,
    storeJoin(storeRoot(), 'projects'),
    files,
    skins: const [''],
    source: '',
    kind: 'folder',
    fallback:
        '${target.label} · ${backup ? 'MPC backup' : 'MPC download'} · ${DateTime.now().toIso8601String().substring(0, 19)}',
    studio: true,
  );

  Future<void> _compareProject(LanSession connection, MpcLanTarget target) async {
    final doc = widget.document;
    final project = doc?.activeProject;
    final skin = project?['path'];
    final revision = doc?.inspection?['revision'];
    if (doc == null || doc.busy || skin is! String || revision is! String) return;
    final links = await readMpcLinks(skin);
    final link = links
        .where((row) => row.device == connection.projectIdentity && row.path == target.path)
        .firstOrNull;
    if (link == null) return;
    final files = await connection.device.readSkin(target);
    final remote = mpcSkinRevision(files);
    if (!mounted ||
        !identical(activeSession, connection) ||
        !identical(doc.activeProject, project) ||
        doc.inspection?['revision'] != revision ||
        remote == link.revision ||
        _reviewed.contains((connection.projectIdentity, target.path, remote))) {
      return;
    }
    final update = await _chooseEditorSource(context);
    if (!mounted ||
        !identical(activeSession, connection) ||
        !identical(doc.activeProject, project) ||
        update == null) {
      return;
    }
    if (update) {
      await _receive(files, connection, target, revision);
    } else {
      await saveMpcLink(skin, MpcProjectLink(connection.projectIdentity, target.path, remote));
    }
    _cubit.markReviewed((connection.projectIdentity, target.path, remote));
  }

  Future<void> _receive(
    PluginFiles files,
    LanSession connection,
    MpcLanTarget target,
    String revision,
  ) async {
    final doc = widget.document!;
    final skin = doc.activeProject?['path'] as String?;
    if (skin == null || !identical(activeSession, connection) || _target?.path != target.path) {
      throw const CoreError('The project or MPC selection changed.');
    }
    final catalogue = await connection.device.catalogue(target);
    if (!_isCurrentTarget(connection, target)) return;
    await doc.takeMpcSkin(files, expectedRevision: revision, catalogue: catalogue);
    await saveMpcLink(
      skin,
      MpcProjectLink(connection.projectIdentity, target.path, mpcSkinRevision(files)),
    );
    if (mounted) Navigator.pop(context);
  }

  Future<void> _pull() async {
    final doc = widget.document!;
    final project = doc.activeProject;
    final revision = doc.inspection?['revision'];
    final connection = activeSession!;
    final target = _target!;
    if (project == null || revision is! String) return;
    final files = await connection.device.readSkin(target);
    if (!mounted ||
        !_isCurrentTarget(connection, target) ||
        !identical(doc.activeProject, project) ||
        doc.inspection?['revision'] != revision) {
      return;
    }
    final update = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: const Text('Update project from MPC?'),
        content: Text(
          'Replace the editable skin in ${project['name']} with the skin installed on ${connection.label}.',
        ),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
          FilledButton(
            onPressed: () => Navigator.pop(context, true),
            child: const Text('Update project'),
          ),
        ],
      ),
    );
    if (update != true ||
        !_isCurrentTarget(connection, target) ||
        !identical(doc.activeProject, project) ||
        doc.inspection?['revision'] != revision) {
      return;
    }
    await _receive(files, connection, target, revision);
  }

  Future<void> _download({bool newProject = false}) async {
    final connection = activeSession!;
    final target = _target!;
    final files = await connection.device.readSkin(target);
    if (!_isCurrentTarget(connection, target)) return;
    if (widget.prepare != null) {
      await _save(target, files, backup: true);
      if (_isCurrentTarget(connection, target)) {
        _cubit.setStatus('MPC backup saved as a separate project.');
      }
      return;
    }
    final root = storeJoin(storeRoot(), 'projects');
    final revision = mpcSkinRevision(files);
    final projects = newProject ? const <Json>[] : await listProjects(appStore, root);
    for (final existing in projects) {
      final skin = existing['path'] as String;
      final links = await readMpcLinks(skin);
      final match = links
          .where((link) => link.device == connection.projectIdentity && link.path == target.path)
          .firstOrNull;
      if (match == null) continue;
      if (!mounted || !_isCurrentTarget(connection, target)) return;
      var update = false;
      if (match.revision != revision) {
        final choice = await _chooseEditorSource(context);
        if (choice == null || !_isCurrentTarget(connection, target)) return;
        update = choice;
        if (!update) {
          await saveMpcLink(
            skin,
            MpcProjectLink(connection.projectIdentity, target.path, revision),
          );
        }
      }
      if (mounted && _isCurrentTarget(connection, target)) {
        Navigator.pop(
          context,
          update
              ? {
                  ...existing,
                  'mpcIncoming': files,
                  'mpcLink': MpcProjectLink(connection.projectIdentity, target.path, revision),
                }
              : existing,
        );
      }
      return;
    }
    if (!_isCurrentTarget(connection, target)) return;
    final catalogue = await connection.device.catalogue(target);
    if (!_isCurrentTarget(connection, target)) return;
    final project = await _save(target, files);
    if (catalogue != null) {
      await catalogue.save(appStore, project);
      project['parameterCatalogue'] = catalogue.record;
    }
    await saveMpcLink(
      project['path'] as String,
      MpcProjectLink(connection.projectIdentity, target.path, revision),
    );
    if (mounted && _isCurrentTarget(connection, target)) Navigator.pop(context, project);
  }

  Future<void> _push() async {
    final doc = widget.document!, connection = activeSession!, target = _target!;
    final skin = doc.activeProject?['path'];
    if (skin is! String) return;
    widget.check?.call();
    final device = connection.device;
    final installed = await device.readSkin(target);
    final source = await (await widget.prepare!()).runtimeSnapshot();
    if (!_isCurrentTarget(connection, target)) return;
    if (MpcLanDevice.matchesStudioSkin(installed, source)) {
      await saveMpcLink(
        skin,
        MpcProjectLink(connection.projectIdentity, target.path, mpcSkinRevision(installed)),
      );
      if (mounted) _cubit.setStatus('The MPC already has these skin files.');
      return;
    }
    final useStudio = await _choosePreviewSkin();
    if (useStudio == null || !_isCurrentTarget(connection, target)) return;
    if (!useStudio) {
      _cubit.setStatus('No files were written. The MPC kept its installed skin.');
      return;
    }
    XlScreen? view;
    if (connection.model?.toLowerCase() == 'mpc xl' &&
        target.label.toLowerCase().contains('synthyboy') &&
        !target.label.toLowerCase().contains('eq') &&
        await device.hasXlHelpers(liveView: false)) {
      try {
        view = await device.readXlPrimary();
      } on CoreError {
        // Other devices, and XLs without capture helpers, can use the next insert.
      }
    }
    if (!_isCurrentTarget(connection, target)) return;
    if (view?.trackLoaded == true) {
      final editor = view!;
      final image = await editor.png();
      if (!mounted || !_isCurrentTarget(connection, target)) return;
      final open = await showDialog<bool>(
        context: context,
        builder: (context) => AlertDialog(
          scrollable: true,
          title: const Text('Open the XL plugin chooser?'),
          content: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              Image.memory(image),
              const SizedBox(height: 12),
              const Text('Continue if this is Track Edit with SynthyBoy loaded.'),
            ],
          ),
          actions: [
            TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
            OutlinedButton(
              onPressed: () => Navigator.pop(context, false),
              child: const Text('Send files only'),
            ),
            FilledButton(
              onPressed: () => Navigator.pop(context, true),
              child: const Text('Open chooser'),
            ),
          ],
        ),
      );
      if (open == null || !_isCurrentTarget(connection, target)) return;
      if (open) {
        view = await device.tapXl(
          467,
          67,
          (s) =>
              s.trackLoaded &&
              s.sameArea(editor, 4, 10, 676, 82) &&
              s.sameArea(editor, 10, 745, 1250, 50),
        );
      }
    }
    final canReload = view?.menu(true) == true;
    final screenshot = canReload ? await view!.png() : null;
    if (!mounted || !_isCurrentTarget(connection, target)) return;
    final choice = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        scrollable: true,
        title: const Text('Send Studio skin to MPC?'),
        content: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            Text(
              'Write the skin from the open Studio project to ${target.label} on ${connection.label}.',
            ),
            const SizedBox(height: 12),
            if (screenshot != null) ...[
              Image.memory(screenshot),
              const SizedBox(height: 12),
              const Text(
                'To reload now, confirm this is Track Edit in Manufacturer view with only the SynthyBoy group expanded, [NONE] first and SynthyBoy selected. Save the music project and preset first. Reinserting may reset the current instance settings.',
              ),
            ] else
              const Text(
                'The new skin will load on the next plugin insert. To reload automatically on XL, first open Track Edit’s plugin chooser with only the SynthyBoy group expanded.',
              ),
          ],
        ),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
          if (canReload)
            OutlinedButton(
              onPressed: () => Navigator.pop(context, false),
              child: const Text('Send files only'),
            )
          else
            FilledButton(
              onPressed: () => Navigator.pop(context, false),
              child: const Text('Send files'),
            ),
          if (canReload)
            FilledButton(
              onPressed: () => Navigator.pop(context, true),
              child: const Text('Project saved · send and reload'),
            ),
        ],
      ),
    );
    if (!mounted ||
        choice == null ||
        !identical(activeSession, connection) ||
        _target?.path != target.path) {
      return;
    }
    widget.check?.call();
    await backupInstalledSkin(target.label, installed);
    if (!mounted || !identical(activeSession, connection) || _target?.path != target.path) return;
    widget.check?.call();
    Object? reloadError;
    if (choice) {
      await device.withXlReload(() async {
        final menu = view!;
        final empty = await device.tapXl(
          270,
          115,
          (screen) => screen.menu(true) && screen.sameMenu(menu),
        );
        if (!empty.blankTrack) {
          throw const CoreError('Could not confirm an empty plugin slot on the XL.');
        }
        try {
          await device.switchSkin(target, installed, preview: source);
        } finally {
          try {
            await device.reinsertXlSynthyBoy(empty, menu);
          } catch (error) {
            reloadError = error;
          }
        }
      });
    } else {
      await device.switchSkin(target, installed, preview: source);
    }
    final actual = await device.readSkin(target);
    if (!_isCurrentTarget(connection, target)) return;
    if (!MpcLanDevice.matchesStudioSkin(actual, source)) {
      throw const CoreError('The installed skin could not be verified.');
    }
    await saveMpcLink(
      skin,
      MpcProjectLink(connection.projectIdentity, target.path, mpcSkinRevision(actual)),
    );
    if (reloadError != null) {
      throw CoreError(
        'Skin files were written and verified on the MPC. Could not confirm SynthyBoy reopened. $reloadError',
      );
    }
    if (mounted) {
      _cubit.setStatus(
        choice
            ? 'Skin files verified on the MPC. SynthyBoy reloaded.'
            : 'Skin files verified on the MPC. Reinsert the plugin to load them.',
      );
    }
  }

  Future<bool?> _choosePreviewSkin() => showDialog<bool>(
    context: context,
    builder: (dialog) => AlertDialog(
      title: const Text('Which skin should the MPC use?'),
      content: const Text('The skin open in Studio differs from the one installed on the MPC.'),
      actions: [
        TextButton(onPressed: () => Navigator.pop(dialog), child: const Text('Cancel')),
        OutlinedButton(
          onPressed: () => Navigator.pop(dialog, false),
          child: const Text('Keep installed skin'),
        ),
        FilledButton(
          onPressed: () => Navigator.pop(dialog, true),
          child: const Text('Use the Studio skin'),
        ),
      ],
    ),
  );

  Future<void> _restore() async {
    final connection = activeSession!, target = _target!;
    final device = connection.device;
    final installed = await device.readSkin(target);
    if (!mounted || !identical(activeSession, connection)) return;
    final accepted = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: const Text('Restore original skin?'),
        content: Text(
          '${target.label} on ${device.peer}. Studio saves a local copy of the current skin. '
          'The original is applied on the next plugin insert.',
        ),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context, false), child: const Text('Cancel')),
          FilledButton(
            onPressed: () => Navigator.pop(context, true),
            child: const Text('Restore original'),
          ),
        ],
      ),
    );
    if (accepted != true ||
        !mounted ||
        !identical(activeSession, connection) ||
        _target?.path != target.path) {
      return;
    }
    await backupInstalledSkin(target.label, installed);
    if (!_isCurrentTarget(connection, target)) return;
    await device.switchSkin(target, installed);
    if (mounted) _cubit.setStatus('Original restored. The next plugin insert loads it.');
  }

  @override
  Widget build(BuildContext context) => BlocBuilder<LanSessionCubit, LanSessionState>(
    bloc: _cubit,
    builder: (context, _) => PopScope(
      canPop: !_busy,
      child: AlertDialog(
        scrollable: true,
        title: const Text('Connect to MPC'),
        content: SizedBox(
          width: 440,
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              if (sessions.isNotEmpty)
                DropdownButton<LanSession>(
                  isExpanded: true,
                  value: _adding ? null : activeSession,
                  hint: const Text('Connected MPCs'),
                  items: [
                    for (final session in sessions)
                      DropdownMenuItem(
                        value: session,
                        child: Text(session.label, overflow: TextOverflow.ellipsis),
                      ),
                  ],
                  onChanged: _busy
                      ? null
                      : (session) {
                          if (session == null) return;
                          _cubit.setAdding(false);
                          unawaited(
                            _run(() async {
                              selectMpc(session);
                              await rememberMpc(session.address);
                              await _listTargets();
                            }),
                          );
                        },
                ),
              if (_device != null && !_adding)
                TextButton(
                  onPressed: _busy ? null : () => _cubit.setAdding(true),
                  child: const Text('Connect another MPC'),
                ),
              if (_device == null || _adding) ...[
                const Text(
                  'Turn on Developer Mode on the MPC. Use its SSH address on the same local network.',
                ),
                TextField(
                  controller: _host,
                  enabled: !_busy,
                  autocorrect: false,
                  decoration: const InputDecoration(labelText: 'MPC address'),
                ),
                Row(
                  children: [
                    Expanded(
                      child: TextField(
                        controller: _username,
                        enabled: !_busy,
                        autocorrect: false,
                        decoration: const InputDecoration(labelText: 'SSH username'),
                      ),
                    ),
                    const SizedBox(width: 12),
                    SizedBox(
                      width: 70,
                      child: TextField(
                        controller: _port,
                        enabled: !_busy,
                        keyboardType: TextInputType.number,
                        decoration: const InputDecoration(labelText: 'Port'),
                      ),
                    ),
                  ],
                ),
                TextField(
                  controller: _password,
                  enabled: !_busy,
                  obscureText: true,
                  decoration: InputDecoration(
                    labelText: _privateKey == null
                        ? 'MPC SSH password'
                        : 'SSH key passphrase (if encrypted)',
                  ),
                ),
                CheckboxListTile(
                  value: _rememberCredentials,
                  onChanged: _busy ? null : (value) => _cubit.setRememberCredentials(value == true),
                  title: const Text('Remember SSH credentials on this device'),
                  contentPadding: EdgeInsets.zero,
                ),
                if (_privateKey == null)
                  TextButton(
                    onPressed: _busy ? null : () => _run(_selectKey),
                    child: const Text('Use an SSH key file'),
                  )
                else
                  TextButton(
                    onPressed: _busy
                        ? null
                        : () => setState(() {
                            _cubit.setPrivateKey(null, null);
                          }),
                    child: Text('Remove selected key · $_keyName'),
                  ),
              ] else ...[
                Text(_device!.peer),
                if (widget.document?.projection != null)
                  Padding(
                    padding: const EdgeInsets.only(top: 8, bottom: 2),
                    child: FilledButton.icon(
                      onPressed: _busy
                          ? null
                          : () {
                              final doc = widget.document!;
                              Navigator.pop(context);
                              doc.setLiveControlEnabled(true);
                              doc.setLivePreview(true);
                            },
                      icon: const Icon(Icons.bolt, size: 18),
                      label: const Text('Live Play · fast skin UI'),
                    ),
                  )
                else
                  Padding(
                    padding: const EdgeInsets.only(top: 6),
                    child: Text(
                      'Open a downloaded skin project and tap Play for 120 fps live MPC control.',
                      style: Theme.of(context).textTheme.bodySmall,
                    ),
                  ),
                if (_targets.isNotEmpty)
                  DropdownButton<MpcLanTarget>(
                    isExpanded: true,
                    value: _target,
                    hint: const Text('Choose installed plugin'),
                    onChanged: _busy
                        ? null
                        : (target) {
                            setState(() => _target = target);
                            if (target != null) {
                              unawaited(_rememberSelectedTarget(target));
                            }
                          },
                    items: [
                      for (final target in _targets)
                        DropdownMenuItem(
                          value: target,
                          child: Text(target.label, overflow: TextOverflow.ellipsis),
                        ),
                    ],
                  ),
                if (_target case final target?) ...[
                  Text(target.path, style: Theme.of(context).textTheme.bodySmall),
                  const SizedBox(height: 12),
                  OutlinedButton(
                    onPressed: _busy ? null : () => _run(() => _download()),
                    child: Text(
                      widget.prepare == null
                          ? 'Open or link a project'
                          : 'Save separate MPC backup',
                    ),
                  ),
                  if (widget.prepare == null)
                    FilledButton(
                      onPressed: _busy ? null : () => _run(() => _download(newProject: true)),
                      child: const Text('Download skin as new project'),
                    ),
                  if (widget.document?.activeProject != null)
                    OutlinedButton(
                      onPressed: _busy ? null : () => _run(_pull),
                      child: const Text('Update project from MPC'),
                    ),
                  if (widget.document?.activeProject != null)
                    FilledButton(
                      onPressed: _busy || !target.previewSupported ? null : () => _run(_push),
                      child: const Text('Send skin to MPC'),
                    ),
                  OutlinedButton(
                    onPressed: _busy || !target.previewSupported ? null : () => _run(_restore),
                    child: const Text('Restore original'),
                  ),
                  if (!target.previewSupported)
                    const Text(
                      'Download and backup are available. Sending and restoring a skin requires a supported MPC application service.',
                    ),
                ],
                TextButton(
                  onPressed: _busy
                      ? null
                      : () => _run(() async {
                          if (activeSession case final session?) await disconnectMpc(session);
                          _cubit.clearTargets();
                          if (activeSession != null) await _listTargets();
                        }),
                  child: const Text('Disconnect'),
                ),
              ],
              if (_busy) const LinearProgressIndicator(),
              if (_status != null) Text(_status!),
              if (_error != null)
                Text(_error!, style: TextStyle(color: Theme.of(context).colorScheme.error)),
            ],
          ),
        ),
        actions: [
          TextButton.icon(
            onPressed: () => showDiagnosticLog(context),
            icon: const Icon(Icons.receipt_long_outlined, size: 16),
            label: const Text('Log'),
          ),
          TextButton(
            onPressed: _busy ? null : () => Navigator.pop(context),
            child: const Text('Close'),
          ),
          if (_device == null || _adding)
            FilledButton(
              onPressed: _busy ? null : () => _run(_connect),
              child: const Text('Connect'),
            ),
        ],
      ),
    ),
  );
}
