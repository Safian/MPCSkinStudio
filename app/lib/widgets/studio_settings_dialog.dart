// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';
import 'dart:convert';
import 'dart:typed_data';

import 'package:file_picker/file_picker.dart';
import 'package:flutter/foundation.dart' show kIsWeb;
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../ai_connection.dart';
import '../diagnostic_log_dialog.dart';
import '../document.dart';
import '../github_accounts.dart';
import '../github_picker_dialog.dart';
import '../issue_report.dart';
import '../mpc/lan_stub.dart' if (dart.library.io) '../mpc/lan_dialog.dart' as lan;
import '../mpc/mpc_picker_stub.dart'
    if (dart.library.io) '../mpc/mpc_picker_dialog.dart'
    as mpc_picker;
import '../platform/skin_store_default.dart';
import '../studio_theme.dart';
import '../studio_vault.dart';
import 'midi_cc_dialog.dart';
import 'onboarding_dialog.dart';

enum _SettingsSection { general, ai, mpc, github }

Future<void> showStudioSettings(
  BuildContext context, {
  int initialTab = 0,
  VoidCallback? onOpenOnboarding,
}) => showDialog<void>(
  context: context,
  builder: (_) => _StudioSettingsDialog(initialTab: initialTab, onOpenOnboarding: onOpenOnboarding),
);

class _StudioSettingsDialog extends StatefulWidget {
  const _StudioSettingsDialog({this.initialTab = 0, this.onOpenOnboarding});
  final int initialTab;
  final VoidCallback? onOpenOnboarding;

  @override
  State<_StudioSettingsDialog> createState() => _StudioSettingsDialogState();
}

class _StudioSettingsDialogState extends State<_StudioSettingsDialog> {
  late final List<_SettingsSection> _sections = [
    _SettingsSection.general,
    _SettingsSection.ai,
    if (lan.lanAvailable) _SettingsSection.mpc,
    if (!kIsWeb) _SettingsSection.github,
  ];
  late _SettingsSection _section = widget.initialTab >= 0 && widget.initialTab < _sections.length
      ? _sections[widget.initialTab]
      : _SettingsSection.general;

  bool _loadingMpc = true;
  bool _loadingGitHub = true;
  bool _busy = false;
  List<mpc_picker.MpcDeviceEntry> _mpcs = const [];
  List<SavedGitHubRepo> _repos = const [];
  bool _hasDefaultToken = false;

  @override
  void initState() {
    super.initState();
    unawaited(_reloadAll());
  }

  Future<void> _reloadAll() async {
    await Future.wait([if (lan.lanAvailable) _reloadMpcs(), if (!kIsWeb) _reloadGitHub()]);
  }

  Future<void> _reloadMpcs() async {
    final entries = await mpc_picker.listMpcEntries();
    if (!mounted) return;
    setState(() {
      _mpcs = entries;
      _loadingMpc = false;
    });
  }

  Future<void> _reloadGitHub() async {
    final repos = await listSavedGitHubRepos();
    final token = await readGitHubToken();
    if (!mounted) return;
    setState(() {
      _repos = repos;
      _hasDefaultToken = token != null && token.trim().isNotEmpty;
      _loadingGitHub = false;
    });
  }

  Future<bool> _confirmDelete(String title, String message) async =>
      await showDialog<bool>(
        context: context,
        builder: (c) => AlertDialog(
          title: Text(title),
          content: Text(message),
          actions: [
            TextButton(
              autofocus: true,
              onPressed: () => Navigator.pop(c, false),
              child: const Text('Cancel'),
            ),
            FilledButton(onPressed: () => Navigator.pop(c, true), child: const Text('Delete')),
          ],
        ),
      ) ??
      false;

  Future<void> _setDefaultToken() async {
    final controller = TextEditingController();
    try {
      final token = await showDialog<String>(
        context: context,
        builder: (c) => AlertDialog(
          title: const Text('Default GitHub token'),
          content: TextField(
            controller: controller,
            obscureText: true,
            autocorrect: false,
            enableSuggestions: false,
            autofocus: true,
            decoration: const InputDecoration(labelText: 'Personal Access Token'),
          ),
          actions: [
            TextButton(onPressed: () => Navigator.pop(c), child: const Text('Cancel')),
            FilledButton(
              onPressed: () => Navigator.pop(c, controller.text.trim()),
              child: const Text('Save'),
            ),
          ],
        ),
      );
      if (token == null || token.isEmpty || !mounted) return;
      await saveDefaultGitHubToken(token);
      await _reloadGitHub();
    } finally {
      controller.dispose();
    }
  }

  String _sectionLabel(_SettingsSection section) => switch (section) {
    _SettingsSection.general => 'General',
    _SettingsSection.ai => 'AI Agent',
    _SettingsSection.mpc => 'MPC',
    _SettingsSection.github => 'GitHub',
  };

  Future<void> _exportBackup() async {
    setState(() => _busy = true);
    try {
      final json = await StudioVault.exportBackupJson();
      final bytes = Uint8List.fromList(utf8.encode(json));
      final path = await FilePicker.platform.saveFile(
        dialogTitle: 'Export settings & keys backup',
        fileName: 'mpc-skin-studio-backup.json',
        bytes: bytes,
      );
      if (!mounted) return;
      if (path != null && !kIsWeb) {
        await appStore.write(path, bytes);
        if (!mounted) return;
      }
      if (path != null || kIsWeb) {
        ScaffoldMessenger.of(context).showSnackBar(
          const SnackBar(content: Text('Settings & keys backup exported.')),
        );
      }
    } catch (error) {
      if (!mounted) return;
      ScaffoldMessenger.of(context).showSnackBar(
        SnackBar(content: Text('Backup export failed: $error')),
      );
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _importBackup() async {
    setState(() => _busy = true);
    try {
      final result = await FilePicker.platform.pickFiles(
        type: FileType.custom,
        allowedExtensions: ['json'],
        withData: true,
      );
      final file = result?.files.singleOrNull;
      if (file == null) return;
      final bytes = file.bytes ?? (file.path != null ? await appStore.read(file.path!) : null);
      if (bytes == null) return;
      final count = await StudioVault.importBackupJson(utf8.decode(bytes, allowMalformed: true));
      await _reloadAll();
      unawaited(checkAiConnection());
      final doc = _documentOrNull();
      if (doc != null) {
        unawaited(doc.loadLiveControlConfigOnce(force: true));
      }
      if (!mounted) return;
      ScaffoldMessenger.of(context).showSnackBar(
        SnackBar(content: Text('Restored $count saved settings & key entries.')),
      );
    } catch (error) {
      if (!mounted) return;
      ScaffoldMessenger.of(context).showSnackBar(
        SnackBar(content: Text('Backup import failed: $error')),
      );
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Widget _generalTab() {
    final appearance = StudioAppearance.of(context);
    final vaultNote = StudioVault.usesDesktopFileVault
        ? 'Saved in ~/.synthyboy-skin-studio (survives app reinstalls)'
        : 'Stored in device Keychain (survives reinstalls on iOS)';
    return ListView(
      children: [
        if (appearance != null)
          SwitchListTile(
            contentPadding: EdgeInsets.zero,
            secondary: Icon(appearance.dark ? Icons.dark_mode_outlined : Icons.light_mode_outlined),
            title: const Text('Dark appearance'),
            subtitle: const Text('Switch between light and dark editor themes'),
            value: appearance.dark,
            onChanged: (_) => appearance.onToggle(),
          ),
        ListTile(
          contentPadding: EdgeInsets.zero,
          leading: const Icon(Icons.explore_outlined),
          title: const Text('Setup guide'),
          subtitle: const Text('Reopen the welcome & connection tutorial'),
          trailing: const Icon(Icons.chevron_right),
          onTap: () {
            Navigator.pop(context);
            if (widget.onOpenOnboarding != null) {
              widget.onOpenOnboarding!();
            } else {
              unawaited(showOnboarding(context));
            }
          },
        ),
        ListTile(
          contentPadding: EdgeInsets.zero,
          leading: const Icon(Icons.receipt_long_outlined),
          title: const Text('Diagnostic log'),
          subtitle: const Text('Inspect recent import, projection, and LAN timings'),
          trailing: const Icon(Icons.chevron_right),
          onTap: () => showDiagnosticLog(context),
        ),
        ListTile(
          contentPadding: EdgeInsets.zero,
          leading: const Icon(Icons.bug_report_outlined),
          title: const Text('Report a problem'),
          subtitle: const Text('Prepare a bug report or GitHub issue'),
          trailing: const Icon(Icons.chevron_right),
          onTap: () => showIssueReporter(context),
        ),
        const Divider(height: 20),
        ListTile(
          contentPadding: EdgeInsets.zero,
          leading: const Icon(Icons.verified_user_outlined),
          title: const Text('Settings & keys backup'),
          subtitle: Text(vaultNote),
        ),
        Wrap(
          spacing: 8,
          runSpacing: 8,
          children: [
            OutlinedButton.icon(
              onPressed: _busy ? null : _exportBackup,
              icon: const Icon(Icons.upload_file_outlined, size: 18),
              label: const Text('Export backup…'),
            ),
            OutlinedButton.icon(
              onPressed: _busy ? null : _importBackup,
              icon: const Icon(Icons.download_outlined, size: 18),
              label: const Text('Restore backup…'),
            ),
          ],
        ),
        const SizedBox(height: 6),
        Text(
          'Backup files contain your API keys, GitHub tokens, and MPC credentials. Keep them private.',
          style: Theme.of(context).textTheme.bodySmall?.copyWith(
            color: Theme.of(context).colorScheme.onSurfaceVariant,
          ),
        ),
      ],
    );
  }

  Widget _aiTab() => ListenableBuilder(
    listenable: aiAgentConnections,
    builder: (context, _) {
      final cloud = aiConnection.value;
      final useApple = appleAgentSelected.value;
      final statusText = useApple
          ? 'Connected · Apple Intelligence (on device)'
          : cloud != null
          ? 'Connected · ${cloud.label}'
          : 'Not connected yet';
      return ListView(
        children: [
          ListTile(
            contentPadding: EdgeInsets.zero,
            leading: Icon(
              useApple || cloud != null ? Icons.auto_awesome : Icons.auto_awesome_outlined,
              color: useApple || cloud != null ? Theme.of(context).colorScheme.primary : null,
            ),
            title: const Text('AI provider status'),
            subtitle: Text(statusText),
          ),
          const SizedBox(height: 12),
          FilledButton.icon(
            onPressed: () => showAiSettings(context),
            icon: const Icon(Icons.tune),
            label: const Text('Configure AI providers & keys…'),
          ),
          const SizedBox(height: 12),
          Text(
            'API keys are stored securely on this device and never included in exported skins.',
            style: Theme.of(context).textTheme.bodySmall,
          ),
        ],
      );
    },
  );

  StudioDocument? _documentOrNull() {
    try {
      return ProviderScope.containerOf(context, listen: false).read(documentProvider);
    } catch (_) {
      return null;
    }
  }

  Widget _mpcTab() {
    if (_loadingMpc) {
      return const Center(child: CircularProgressIndicator());
    }
    final doc = _documentOrNull();
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Expanded(
          child: _mpcs.isEmpty
              ? Center(
                  child: Text(
                    'No saved MPC devices yet.',
                    style: TextStyle(color: Theme.of(context).colorScheme.onSurfaceVariant),
                  ),
                )
              : ListView.separated(
                  itemCount: _mpcs.length,
                  separatorBuilder: (_, _) => const Divider(height: 1),
                  itemBuilder: (_, i) {
                    final device = _mpcs[i];
                    return ListTile(
                      contentPadding: const EdgeInsets.symmetric(horizontal: 4),
                      leading: Icon(
                        device.connected ? Icons.dns : Icons.dns_outlined,
                        color: device.connected ? Colors.green : null,
                      ),
                      title: Text(device.displayTitle, overflow: TextOverflow.ellipsis),
                      subtitle: Text(
                        '${device.user}@${device.host}:${device.port}'
                        '${device.connected ? ' · Connected' : ''}',
                        overflow: TextOverflow.ellipsis,
                      ),
                      trailing: Row(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          if (!device.connected)
                            IconButton(
                              tooltip: 'Connect',
                              icon: const Icon(Icons.link, size: 19),
                              onPressed: _busy
                                  ? null
                                  : () async {
                                      setState(() => _busy = true);
                                      try {
                                        await mpc_picker.connectMpcEntry(context, device);
                                      } finally {
                                        if (mounted) setState(() => _busy = false);
                                      }
                                      await _reloadMpcs();
                                    },
                            ),
                          IconButton(
                            tooltip: 'Edit MPC device',
                            icon: const Icon(Icons.edit_outlined, size: 19),
                            onPressed: _busy
                                ? null
                                : () async {
                                    final edited = await mpc_picker.showEditMpcDialog(
                                      context,
                                      device,
                                    );
                                    if (edited && mounted) await _reloadMpcs();
                                  },
                          ),
                          IconButton(
                            tooltip: 'Delete MPC device',
                            icon: const Icon(Icons.delete_outline, size: 19),
                            onPressed: _busy
                                ? null
                                : () async {
                                    final ok = await _confirmDelete(
                                      'Remove saved MPC?',
                                      'Remove ${device.displayTitle} (${device.endpoint}) from saved devices?',
                                    );
                                    if (!ok || !mounted) return;
                                    await mpc_picker.deleteSavedMpcEntry(device.endpoint);
                                    await _reloadMpcs();
                                  },
                          ),
                        ],
                      ),
                    );
                  },
                ),
        ),
        if (doc != null) ...[
          const Divider(height: 16),
          ListenableBuilder(
            listenable: doc,
            builder: (context, _) => ListTile(
              contentPadding: EdgeInsets.zero,
              leading: const Icon(Icons.tune),
              title: const Text('Live Play & MIDI CC'),
              subtitle: Text(
                '${doc.liveTransport.label} · '
                '${doc.syncTabsToMpc ? 'Tab sync on' : 'Tab sync off'} · '
                '${doc.midiCcMap.length} CC mapped',
              ),
              trailing: TextButton(
                onPressed: _busy ? null : () => showLivePlayOptionsDialog(context, doc),
                child: const Text('Configure'),
              ),
            ),
          ),
        ],
        const SizedBox(height: 10),
        FilledButton.icon(
          onPressed: _busy
              ? null
              : () async {
                  await mpc_picker.showAddMpcFlow(context);
                  if (mounted) await _reloadMpcs();
                },
          icon: const Icon(Icons.add),
          label: const Text('Add MPC device'),
        ),
      ],
    );
  }

  Widget _githubTab() {
    if (_loadingGitHub) {
      return const Center(child: CircularProgressIndicator());
    }
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Expanded(
          child: _repos.isEmpty
              ? Center(
                  child: Text(
                    'No saved GitHub repositories yet.',
                    style: TextStyle(color: Theme.of(context).colorScheme.onSurfaceVariant),
                  ),
                )
              : ListView.separated(
                  itemCount: _repos.length,
                  separatorBuilder: (_, _) => const Divider(height: 1),
                  itemBuilder: (_, i) {
                    final repo = _repos[i];
                    final branchText = repo.branch.isEmpty ? 'default branch' : repo.branch;
                    final authText = switch (repo.authMode) {
                      'pat' => 'PAT',
                      'web' => 'Web',
                      _ => 'Public',
                    };
                    return ListTile(
                      contentPadding: const EdgeInsets.symmetric(horizontal: 4),
                      leading: const Icon(Icons.cloud_outlined),
                      title: Text(repo.fullName, overflow: TextOverflow.ellipsis),
                      subtitle: Text('$branchText · $authText'),
                      trailing: Row(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          IconButton(
                            tooltip: 'Edit repository',
                            icon: const Icon(Icons.edit_outlined, size: 19),
                            onPressed: _busy
                                ? null
                                : () async {
                                    final edited = await showEditGitHubRepoDialog(context, repo);
                                    if (edited && mounted) await _reloadGitHub();
                                  },
                          ),
                          IconButton(
                            tooltip: 'Delete repository',
                            icon: const Icon(Icons.delete_outline, size: 19),
                            onPressed: _busy
                                ? null
                                : () async {
                                    final ok = await _confirmDelete(
                                      'Remove saved repository?',
                                      'Remove ${repo.fullName} from saved GitHub connections?',
                                    );
                                    if (!ok || !mounted) return;
                                    await removeSavedGitHubRepo(repo.id);
                                    await _reloadGitHub();
                                  },
                          ),
                        ],
                      ),
                    );
                  },
                ),
        ),
        const Divider(height: 16),
        Row(
          children: [
            Expanded(
              child: Text(
                'Default GitHub token: ${_hasDefaultToken ? 'Saved' : 'Not set'}',
                style: Theme.of(context).textTheme.bodyMedium,
              ),
            ),
            TextButton(
              onPressed: _busy ? null : _setDefaultToken,
              child: Text(_hasDefaultToken ? 'Update' : 'Set token'),
            ),
            if (_hasDefaultToken)
              TextButton(
                onPressed: _busy
                    ? null
                    : () async {
                        await clearDefaultGitHubToken();
                        await _reloadGitHub();
                      },
                child: const Text('Clear'),
              ),
          ],
        ),
        const SizedBox(height: 8),
        FilledButton.icon(
          onPressed: _busy
              ? null
              : () async {
                  await showAddGitHubRepoFlow(context);
                  if (mounted) await _reloadGitHub();
                },
          icon: const Icon(Icons.add),
          label: const Text('Add GitHub repository'),
        ),
      ],
    );
  }

  @override
  Widget build(BuildContext context) {
    final body = switch (_section) {
      _SettingsSection.general => _generalTab(),
      _SettingsSection.ai => _aiTab(),
      _SettingsSection.mpc => _mpcTab(),
      _SettingsSection.github => _githubTab(),
    };
    return AlertDialog(
      title: const Text('Settings'),
      content: SizedBox(
        width: 540,
        height: 440,
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            SegmentedButton<_SettingsSection>(
              showSelectedIcon: false,
              segments: [
                for (final section in _sections)
                  ButtonSegment(value: section, label: Text(_sectionLabel(section))),
              ],
              selected: {_section},
              onSelectionChanged: (v) => setState(() => _section = v.single),
            ),
            const SizedBox(height: 14),
            Expanded(child: body),
          ],
        ),
      ),
      actions: [
        TextButton(
          onPressed: _busy ? null : () => Navigator.pop(context),
          child: const Text('Close'),
        ),
      ],
    );
  }
}
