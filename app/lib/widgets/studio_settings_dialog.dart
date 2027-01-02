// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';
import 'dart:convert';
import 'dart:typed_data';

import 'package:file_picker/file_picker.dart';
import 'package:flutter/foundation.dart' show kIsWeb;
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../ai_assistant.dart';
import '../ai_connection.dart';
import '../app_name.dart';
import '../diagnostic_log_dialog.dart';
import '../document.dart';
import '../features/shell/shell_sidebar.dart' show ShellTab;
import '../github_accounts.dart';
import '../github_picker_dialog.dart';
import '../issue_report.dart';
import '../mpc/lan_stub.dart' if (dart.library.io) '../mpc/lan_dialog.dart' as lan;
import '../mpc/mpc_picker_stub.dart'
    if (dart.library.io) '../mpc/mpc_picker_dialog.dart'
    as mpc_picker;
import '../platform/platform_info.dart';
import '../platform/skin_store_default.dart';
import '../app_version.dart';
import '../state/start_preferences.dart';
import '../studio_theme.dart';
import '../studio_vault.dart';
import 'midi_cc_dialog.dart';
import 'onboarding_dialog.dart';
import 'studio_chrome.dart';

const String _appVersionLabel = '$appName v$appVersion (build $appBuildNumber)';

enum SettingsTab { general, mpc, assistant, github }

bool _settingsOpen = false;

/// The one settings window; a second request while it is open does nothing.
Future<void> showStudioSettings(
  BuildContext context, {
  SettingsTab initialTab = SettingsTab.general,
  VoidCallback? onOpenOnboarding,
}) async {
  if (_settingsOpen) return;
  _settingsOpen = true;
  try {
    await showDialog<void>(
      context: context,
      builder: (_) =>
          _StudioSettingsDialog(initialTab: initialTab, onOpenOnboarding: onOpenOnboarding),
    );
  } finally {
    _settingsOpen = false;
  }
}

class _StudioSettingsDialog extends StatefulWidget {
  const _StudioSettingsDialog({required this.initialTab, this.onOpenOnboarding});
  final SettingsTab initialTab;
  final VoidCallback? onOpenOnboarding;

  @override
  State<_StudioSettingsDialog> createState() => _StudioSettingsDialogState();
}

class _StudioSettingsDialogState extends State<_StudioSettingsDialog> {
  late final List<SettingsTab> _sections = [
    SettingsTab.general,
    if (lan.lanAvailable) SettingsTab.mpc,
    SettingsTab.assistant,
    if (!kIsWeb) SettingsTab.github,
  ];
  late SettingsTab _section = _sections.contains(widget.initialTab)
      ? widget.initialTab
      : SettingsTab.general;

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

  String _sectionLabel(SettingsTab section) => switch (section) {
    SettingsTab.general => 'General',
    SettingsTab.assistant => 'Assistant',
    SettingsTab.mpc => 'MPC',
    SettingsTab.github => 'GitHub',
  };

  Future<void> _exportBackup() async {
    setState(() => _busy = true);
    try {
      final json = await StudioVault.exportBackupJson();
      final bytes = Uint8List.fromList(utf8.encode(json));
      final path = await FilePicker.platform.saveFile(
        dialogTitle: 'Export settings & keys backup',
        fileName: 'tuiskindeck-backup.json',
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
        ? 'Settings in ~/.synthyboy-skin-studio; passwords and keys in the system credential '
              'store where this build can use it'
        : 'Stored in device Keychain (survives reinstalls on iOS)';
    return ListView(
      padding: EdgeInsets.zero,
      children: [
        if (appearance != null) ...[
          _SettingsGroup(
            title: 'APPEARANCE',
            children: [
              Padding(
                padding: const EdgeInsets.all(12),
                child: SegmentedButton<StudioThemeMode>(
                  showSelectedIcon: false,
                  segments: const [
                    ButtonSegment(value: StudioThemeMode.system, label: Text('System')),
                    ButtonSegment(value: StudioThemeMode.dark, label: Text('Dark')),
                    ButtonSegment(value: StudioThemeMode.light, label: Text('Light')),
                  ],
                  selected: {appearance.mode},
                  onSelectionChanged: (next) => appearance.onMode(next.first),
                ),
              ),
            ],
          ),
          const SizedBox(height: 14),
        ],
        ValueListenableBuilder(
          valueListenable: startPreferences,
          builder: (context, start, _) => _SettingsGroup(
            title: 'ON START',
            children: [
              _SettingsRow(
                icon: Icons.home_outlined,
                title: 'Open on start',
                trailing: DropdownButton<ShellTab>(
                  value: start.openOn,
                  isDense: true,
                  underline: const SizedBox.shrink(),
                  items: [
                    for (final tab in ShellTab.values)
                      DropdownMenuItem(value: tab, child: Text(tab.title)),
                  ],
                  onChanged: (tab) {
                    if (tab == null) return;
                    unawaited(
                      saveStartPreferences(
                        StartPreferences(openOn: tab, connectLastMpc: start.connectLastMpc),
                      ),
                    );
                  },
                ),
              ),
              if (lan.lanAvailable)
                _SettingsRow(
                  icon: Icons.link_rounded,
                  title: 'Connect to last MPC',
                  subtitle: 'At start and when you come back to the app',
                  trailing: Switch.adaptive(
                    value: start.connectLastMpc,
                    onChanged: (on) => unawaited(
                      saveStartPreferences(
                        StartPreferences(openOn: start.openOn, connectLastMpc: on),
                      ),
                    ),
                  ),
                ),
            ],
          ),
        ),
        const SizedBox(height: 14),
        _SettingsGroup(
          title: 'SUPPORT & DIAGNOSTICS',
          children: [
            _SettingsRow(
              icon: Icons.explore_outlined,
              title: 'Setup guide',
              subtitle: 'Reopen the welcome & connection tutorial',
              trailing: const Icon(Icons.chevron_right, size: 18),
              onTap: () {
                Navigator.pop(context);
                if (widget.onOpenOnboarding != null) {
                  widget.onOpenOnboarding!();
                } else {
                  unawaited(showOnboarding(context));
                }
              },
            ),
            _SettingsRow(
              icon: Icons.receipt_long_outlined,
              title: 'Diagnostic log',
              subtitle: 'Inspect recent import, projection, and LAN timings',
              trailing: const Icon(Icons.chevron_right, size: 18),
              onTap: () => showDiagnosticLog(context),
            ),
            _SettingsRow(
              icon: Icons.bug_report_outlined,
              title: 'Report a problem',
              subtitle: 'Prepare a bug report or GitHub issue',
              trailing: const Icon(Icons.chevron_right, size: 18),
              onTap: () => showIssueReporter(context),
            ),
          ],
        ),
        const SizedBox(height: 14),
        _SettingsGroup(
          title: 'SETTINGS & KEYS BACKUP',
          footer:
              'Backup files contain your API keys, GitHub tokens, and MPC credentials. Keep them private.',
          children: [
            _SettingsRow(
              icon: Icons.verified_user_outlined,
              title: 'Local vault',
              subtitle: vaultNote,
            ),
            Padding(
              padding: const EdgeInsets.fromLTRB(12, 8, 12, 12),
              child: Row(
                children: [
                  Expanded(
                    child: OutlinedButton.icon(
                      onPressed: _busy ? null : _exportBackup,
                      icon: const Icon(Icons.upload_file_outlined, size: 16),
                      label: const Text('Export…'),
                    ),
                  ),
                  const SizedBox(width: 8),
                  Expanded(
                    child: OutlinedButton.icon(
                      onPressed: _busy ? null : _importBackup,
                      icon: const Icon(Icons.download_outlined, size: 16),
                      label: const Text('Restore…'),
                    ),
                  ),
                ],
              ),
            ),
          ],
        ),
      ],
    );
  }

  Widget _aiTab() => ListenableBuilder(
    listenable: aiAgentConnections,
    builder: (context, _) {
      final cloud = aiConnection.value;
      final useApple = appleAgentSelected.value;
      final connected = useApple || cloud != null;
      final statusText = useApple
          ? 'Connected · Apple Intelligence (on device)'
                '${deckAgentCloudDestination == null ? '' : '. Deck Agent sends requests to $deckAgentCloudDestination.'}'
          : cloud != null
          ? 'Connected · ${cloud.label}'
          : 'Not connected yet';
      return ListView(
        padding: EdgeInsets.zero,
        children: [
          _SettingsGroup(
            title: 'AI PROVIDER',
            footer: StudioVault.usesDesktopFileVault
                ? 'API keys are saved in the system credential store where this build can use it, and '
                      'otherwise in a file that only your user account can read. They are never '
                      'included in exported skins.'
                : 'API keys are stored securely on this device and never included in exported skins.',
            children: [
              _SettingsRow(
                icon: connected ? Icons.auto_awesome : Icons.auto_awesome_outlined,
                iconColor: connected ? Theme.of(context).colorScheme.primary : null,
                title: 'Provider status',
                subtitle: statusText,
              ),
              Padding(
                padding: const EdgeInsets.fromLTRB(12, 8, 12, 12),
                child: SizedBox(
                  width: double.infinity,
                  child: FilledButton.icon(
                    onPressed: () => showAiSettings(context),
                    icon: const Icon(Icons.tune, size: 16),
                    label: const Text('Configure AI providers & keys…'),
                  ),
                ),
              ),
              if (isDesktop && _documentOrNull() != null)
                _SettingsRow(
                  icon: Icons.settings_suggest_outlined,
                  title: 'Advanced AI settings',
                  subtitle: 'Local endpoints, image providers and request budget',
                  trailing: const Icon(Icons.chevron_right, size: 18),
                  onTap: () => showDialog<void>(
                    context: context,
                    builder: (_) =>
                        AiAssistant(document: _documentOrNull()!, advancedSettings: true),
                  ),
                ),
            ],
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
    final tokens = context.studio;
    final body = switch (_section) {
      SettingsTab.general => _generalTab(),
      SettingsTab.assistant => _aiTab(),
      SettingsTab.mpc => _mpcTab(),
      SettingsTab.github => _githubTab(),
    };

    // A side list on wide windows, a row above the page on phones.
    final wide = MediaQuery.sizeOf(context).width >= 600;
    Widget tab(SettingsTab section) => Material(
      color: _section == section ? tokens.accentSoft : Colors.transparent,
      borderRadius: BorderRadius.circular(tokens.radiusSm),
      child: InkWell(
        borderRadius: BorderRadius.circular(tokens.radiusSm),
        onTap: () => setState(() => _section = section),
        child: Padding(
          padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 9),
          child: Text(
            _sectionLabel(section),
            maxLines: 1,
            softWrap: false,
            overflow: TextOverflow.ellipsis,
            textAlign: wide ? TextAlign.start : TextAlign.center,
            style: TextStyle(
              fontSize: 13,
              fontWeight: _section == section ? FontWeight.w600 : FontWeight.w500,
              color: _section == section ? tokens.textPrimary : tokens.textSecondary,
            ),
          ),
        ),
      ),
    );
    final version = Text(
      _appVersionLabel,
      textAlign: TextAlign.center,
      style: tokens.caption.copyWith(color: tokens.textMuted),
    );

    return StudioModal(
      title: 'Settings',
      titleIcon: Icons.settings_outlined,
      width: 680,
      height: 520,
      canClose: !_busy,
      child: wide
          ? Row(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                SizedBox(
                  width: 150,
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.stretch,
                    children: [
                      for (final section in _sections) tab(section),
                      const Spacer(),
                      version,
                    ],
                  ),
                ),
                VerticalDivider(width: tokens.spaceXl, color: tokens.borderSubtle),
                Expanded(child: body),
              ],
            )
          : Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                Row(children: [for (final section in _sections) Expanded(child: tab(section))]),
                SizedBox(height: tokens.spaceMd),
                Expanded(child: body),
                SizedBox(height: tokens.spaceSm),
                version,
              ],
            ),
    );
  }
}

class _SettingsGroup extends StatelessWidget {
  const _SettingsGroup({
    required this.title,
    required this.children,
    this.footer,
  });

  final String title;
  final List<Widget> children;
  final String? footer;

  @override
  Widget build(BuildContext context) {
    final colours = Theme.of(context).colorScheme;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Padding(
          padding: const EdgeInsets.only(left: 4, bottom: 6),
          child: Text(
            title,
            style: TextStyle(
              fontSize: 10.5,
              fontWeight: FontWeight.w700,
              letterSpacing: 0.8,
              color: colours.onSurfaceVariant,
            ),
          ),
        ),
        Container(
          decoration: BoxDecoration(
            color: colours.surfaceContainer,
            borderRadius: BorderRadius.circular(10),
            border: Border.all(color: colours.outlineVariant),
          ),
          clipBehavior: Clip.antiAlias,
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              for (var i = 0; i < children.length; i++) ...[
                if (i > 0) Divider(height: 1, color: colours.outlineVariant),
                children[i],
              ],
            ],
          ),
        ),
        if (footer != null)
          Padding(
            padding: const EdgeInsets.only(left: 4, top: 6),
            child: Text(
              footer!,
              style: TextStyle(fontSize: 11, color: colours.onSurfaceVariant),
            ),
          ),
      ],
    );
  }
}

class _SettingsRow extends StatelessWidget {
  const _SettingsRow({
    required this.icon,
    required this.title,
    this.subtitle,
    this.iconColor,
    this.trailing,
    this.onTap,
  });

  final IconData icon;
  final String title;
  final String? subtitle;
  final Color? iconColor;
  final Widget? trailing;
  final VoidCallback? onTap;

  @override
  Widget build(BuildContext context) {
    final colours = Theme.of(context).colorScheme;
    return InkWell(
      onTap: onTap,
      child: Padding(
        padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 10),
        child: Row(
          children: [
            Icon(icon, size: 19, color: iconColor ?? colours.onSurfaceVariant),
            const SizedBox(width: 12),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(
                    title,
                    style: TextStyle(
                      fontSize: 13.5,
                      fontWeight: FontWeight.w500,
                      color: colours.onSurface,
                    ),
                  ),
                  if (subtitle != null && subtitle!.isNotEmpty) ...[
                    const SizedBox(height: 2),
                    Text(
                      subtitle!,
                      style: TextStyle(fontSize: 11.5, color: colours.onSurfaceVariant),
                    ),
                  ],
                ],
              ),
            ),
            if (trailing != null) ...[
              const SizedBox(width: 8),
              trailing!,
            ],
          ],
        ),
      ),
    );
  }
}
