// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:flutter/foundation.dart'
    as platform
    show kIsWeb, defaultTargetPlatform, TargetPlatform;
import 'package:flutter/services.dart' show LogicalKeyboardKey;
import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../../agent_dictation.dart';
import '../../dashboard_screen.dart';
import '../../github_accounts.dart' show savedGitHubRepoCount;
import '../../github_picker_dialog.dart' show showAddGitHubRepoFlow;
import '../../issue_report.dart';
import '../../mpc/lan_stub.dart' if (dart.library.io) '../../mpc/lan_dialog.dart' as lan;
import '../../mpc/mpc_picker_stub.dart'
    if (dart.library.io) '../../mpc/mpc_picker_dialog.dart'
    as mpc_picker;
import '../../mpc/mpc_remote_stub.dart'
    if (dart.library.io) '../../mpc/mpc_remote_projects.dart'
    as remote_mpc;
import '../../platform/platform_info.dart';
import '../../platform/project_share.dart';
import '../../projects.dart';
import '../../remote/mpc_file_browser_screen.dart';
import '../../remote/remote_tools_screen.dart';
import '../../state/project_library_cubit.dart';
import '../../state/ui_effect_cubit.dart';
import '../../studio_theme.dart';
import '../../widgets/app_menu.dart';
import '../../widgets/onboarding_dialog.dart';
import '../../widgets/studio_settings_dialog.dart';
import '../../widgets/workspace_dialogs.dart' show StudioMark;
import '../deck_agent/deck_agent_models.dart';
import '../deck_agent/deck_agent_sheet.dart';
import 'active_device_pill.dart';

bool get _iosFolderPicker =>
    !platform.kIsWeb && platform.defaultTargetPlatform == platform.TargetPlatform.iOS;

/// Top-level workspaces in the unified MPC Companion Shell.
enum ShellTab { devices, files, remote, skins }

enum _RemoteSubTab { liveScreen, samples }

/// Unified 4-workspace root shell for TUISkinDeck:
/// Devices · Files · Remote · Skins.
class AppShell extends ConsumerStatefulWidget {
  const AppShell({super.key, this.initialTab = ShellTab.devices});

  final ShellTab initialTab;

  @override
  ConsumerState<AppShell> createState() => _AppShellState();
}

class _AppShellState extends ConsumerState<AppShell> {
  late ShellTab _tab;
  _RemoteSubTab _remoteSubTab = _RemoteSubTab.liveScreen;
  final Set<ShellTab> _activatedTabs = <ShellTab>{};

  List<mpc_picker.MpcDeviceEntry> _devices = const [];
  String? _activeEndpoint;
  String? _activeTitle;
  bool _connecting = false;
  VoidCallback? _stopSharedProjects;

  @override
  void initState() {
    super.initState();
    _tab = widget.initialTab;
    _activatedTabs.add(_tab);
    _registerDeckAgent();
    lan.lanStatus.addListener(_onLanChanged);
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (!mounted) return;
      context.read<ProjectLibraryCubit>().refresh();
      unawaited(_openOnboarding(auto: true));
      unawaited(_syncDevices());
    });
    _stopSharedProjects = listenForSharedProjects(
      (name, bytes) async {
        if (!mounted) return;
        await context.read<ProjectLibraryCubit>().importSharedArchive(name, bytes);
      },
      onError: (failure) {
        if (!mounted) return;
        context.read<UiEffectCubit>().showError(
          failure,
          prefix: 'Could not import the shared skin:',
        );
      },
    );
  }

  @override
  void dispose() {
    _unregisterDeckAgent();
    lan.lanStatus.removeListener(_onLanChanged);
    _stopSharedProjects?.call();
    super.dispose();
  }

  void _registerDeckAgent() {
    deckAgentRegistry.getActiveWorkspace = () {
      if (_tab == ShellTab.remote && _remoteSubTab == _RemoteSubTab.samples) {
        return 'samples';
      }
      return _tab.name;
    };
    deckAgentRegistry.getActiveEndpoint = () => _activeEndpoint;
    deckAgentRegistry.getActiveDeviceTitle = () => _activeTitle;
    deckAgentRegistry.getDevices = () => [
      for (final d in _devices)
        DeckDeviceInfo(
          endpoint: d.endpoint,
          title: d.displayTitle,
          connected: d.connected,
        ),
    ];
    deckAgentRegistry.onSwitchWorkspace = (workspace) {
      if (!mounted) return;
      switch (workspace.trim().toLowerCase()) {
        case 'devices':
          _switchToTab(ShellTab.devices);
        case 'files':
          _switchToTab(ShellTab.files);
        case 'remote':
          _switchToTab(ShellTab.remote);
        case 'samples':
          _switchToTab(ShellTab.remote, openSamples: true);
        case 'skins':
          _switchToTab(ShellTab.skins);
      }
    };
    deckAgentRegistry.onSwitchDevice = (endpoint) async {
      if (!mounted) return false;
      final normalized = endpoint.trim().toLowerCase();
      var match = _devices
          .where((d) => d.endpoint.toLowerCase() == normalized)
          .firstOrNull;
      if (match == null) {
        await _syncDevices();
        if (!mounted) return false;
        match = _devices
            .where((d) => d.endpoint.toLowerCase() == normalized)
            .firstOrNull;
      }
      if (match == null) return false;
      if (match.connected) {
        _setActiveDevice(match.endpoint, match.displayTitle);
        return true;
      }
      await _onSelectDeviceFromPill(match);
      return mounted && _activeEndpoint?.toLowerCase() == normalized;
    };
  }

  void _unregisterDeckAgent() {
    deckAgentRegistry.getActiveWorkspace = null;
    deckAgentRegistry.getActiveEndpoint = null;
    deckAgentRegistry.getActiveDeviceTitle = null;
    deckAgentRegistry.getDevices = null;
    deckAgentRegistry.onSwitchWorkspace = null;
    deckAgentRegistry.onSwitchDevice = null;
  }

  void _onLanChanged() {
    if (!mounted) return;
    unawaited(_syncDevices());
  }

  Future<void> _syncDevices() async {
    if (!lan.lanAvailable) return;
    final entries = await mpc_picker.listMpcEntries();
    if (!mounted) return;

    final status = lan.lanStatus.value;
    String? nextEndpoint = _activeEndpoint;
    String? nextTitle = _activeTitle;

    bool isConnectedInEntries(String? ep) =>
        ep != null && entries.any((e) => e.endpoint == ep && e.connected);

    if (!isConnectedInEntries(nextEndpoint)) {
      if (status != null && isConnectedInEntries(status.endpoint)) {
        nextEndpoint = status.endpoint;
      } else {
        final firstConnected = entries.where((e) => e.connected).firstOrNull;
        if (firstConnected != null) {
          nextEndpoint = firstConnected.endpoint;
        } else if (status != null) {
          nextEndpoint = status.endpoint;
        } else {
          nextEndpoint = null;
        }
      }
    }

    if (nextEndpoint != null) {
      final match = entries.where((e) => e.endpoint == nextEndpoint).firstOrNull;
      if (match != null) {
        nextTitle = match.displayTitle;
      } else if (status != null && status.endpoint == nextEndpoint) {
        nextTitle = (status.model != null && status.model!.trim().isNotEmpty)
            ? status.model!.trim()
            : nextEndpoint;
      } else {
        nextTitle = nextEndpoint;
      }
    } else {
      nextTitle = null;
    }

    setState(() {
      _devices = entries;
      _activeEndpoint = nextEndpoint;
      _activeTitle = nextTitle;
    });
  }

  void _switchToTab(
    ShellTab tab, {
    String? endpoint,
    String? title,
    bool openSamples = false,
  }) {
    setState(() {
      _tab = tab;
      _activatedTabs.add(tab);
      if (endpoint != null) {
        _activeEndpoint = endpoint;
        if (title != null) {
          _activeTitle = title;
        }
      }
      if (tab == ShellTab.remote) {
        _remoteSubTab = openSamples ? _RemoteSubTab.samples : _RemoteSubTab.liveScreen;
      }
    });
  }

  void _setActiveDevice(String endpoint, String title) {
    setState(() {
      _activeEndpoint = endpoint;
      _activeTitle = title;
    });
  }

  Future<void> _onSelectDeviceFromPill(mpc_picker.MpcDeviceEntry entry) async {
    if (_connecting) return;
    if (entry.connected) {
      _setActiveDevice(entry.endpoint, entry.displayTitle);
      return;
    }
    setState(() => _connecting = true);
    try {
      final connected = await mpc_picker.connectMpcEntry(context, entry);
      if (!mounted) return;
      await _syncDevices();
      if (connected && mounted) {
        _setActiveDevice(entry.endpoint, entry.displayTitle);
      }
    } finally {
      if (mounted) setState(() => _connecting = false);
    }
  }

  Future<void> _onDisconnectDevice(String endpoint) async {
    await remote_mpc.disconnectMpcEndpoint(endpoint);
    if (mounted) await _syncDevices();
  }

  Future<void> _onAddMpc() async {
    if (!lan.lanAvailable || _connecting) return;
    final added = await mpc_picker.showAddMpcFlow(context);
    if (added && mounted) {
      await _syncDevices();
    }
  }

  Future<void> _openOnboarding({required bool auto}) {
    final onAddMpc = lan.lanAvailable
        ? () async {
            await mpc_picker.showAddMpcFlow(context);
            if (mounted) await _syncDevices();
          }
        : null;
    final onAddGitHub = !platform.kIsWeb
        ? () async {
            await showAddGitHubRepoFlow(context);
          }
        : null;
    return auto
        ? maybeShowOnboarding(
            context,
            onAddMpc: onAddMpc,
            onAddGitHub: onAddGitHub,
            savedMpcCount: mpc_picker.savedMpcCount,
            savedGitHubCount: savedGitHubRepoCount,
            showMpc: lan.lanAvailable,
            showGitHub: !platform.kIsWeb,
            showFolder: isDesktop || _iosFolderPicker,
          )
        : showOnboarding(
            context,
            onAddMpc: onAddMpc,
            onAddGitHub: onAddGitHub,
            savedMpcCount: mpc_picker.savedMpcCount,
            savedGitHubCount: savedGitHubRepoCount,
            showMpc: lan.lanAvailable,
            showGitHub: !platform.kIsWeb,
            showFolder: isDesktop || _iosFolderPicker,
          );
  }

  String _tabTitle(ShellTab tab) => switch (tab) {
    ShellTab.devices => 'Devices',
    ShellTab.files => 'Files',
    ShellTab.remote => 'Remote',
    ShellTab.skins => 'Skins',
  };

  Widget _buildActiveDevicePill({required bool compact}) => ActiveDevicePill(
    activeEndpoint: _activeEndpoint,
    activeTitle: _activeTitle,
    devices: _devices,
    connecting: _connecting,
    compact: compact,
    onSelectDevice: _onSelectDeviceFromPill,
    onDisconnectDevice: _onDisconnectDevice,
    onAddDevice: lan.lanAvailable ? _onAddMpc : null,
    onManageDevices: _tab == ShellTab.devices ? null : () => _switchToTab(ShellTab.devices),
  );

  Widget _buildTabBody() {
    final endpoint = _activeEndpoint;
    return IndexedStack(
      index: _tab.index,
      children: [
        // Tab 0: Devices
        DashboardScreen(
          embedded: true,
          activeEndpoint: endpoint,
          onSelectDevice: _setActiveDevice,
          onOpenWorkspace: (tabIndex, {endpoint, title, openSamples}) {
            if (tabIndex >= 0 && tabIndex < ShellTab.values.length) {
              _switchToTab(
                ShellTab.values[tabIndex],
                endpoint: endpoint,
                title: title,
                openSamples: openSamples ?? false,
              );
            }
          },
        ),
        // Tab 1: Files (lazy)
        if (!_activatedTabs.contains(ShellTab.files))
          const SizedBox.shrink()
        else if (endpoint != null)
          MpcFileBrowserScreen(
            key: ValueKey('files-$endpoint'),
            endpoint: endpoint,
            deviceTitle: _activeTitle,
            embedded: true,
            active: _tab == ShellTab.files,
          )
        else
          _NoMpcEmptyState(
            icon: Icons.folder_outlined,
            title: 'Connect an MPC to browse files',
            subtitle:
                'Browse drives, move loops and samples, upload folders, and edit files '
                'with auto-save back to your MPC.',
            onGoToDevices: () => _switchToTab(ShellTab.devices),
            onAddMpc: lan.lanAvailable ? () => unawaited(_onAddMpc()) : null,
          ),
        // Tab 2: Remote (lazy)
        if (!_activatedTabs.contains(ShellTab.remote))
          const SizedBox.shrink()
        else if (endpoint != null)
          _buildRemoteWorkspace(endpoint)
        else
          _NoMpcEmptyState(
            icon: Icons.touch_app_outlined,
            title: 'Connect an MPC for Remote Control',
            subtitle:
                'Mirror and control your MPC touchscreen, capture screenshots & video, '
                'or batch-process project samples.',
            onGoToDevices: () => _switchToTab(ShellTab.devices),
            onRemoteScreen: remote_mpc.remoteMpcSupported
                ? () => unawaited(remote_mpc.showRemoteScreen(context))
                : null,
            onAddMpc: lan.lanAvailable ? () => unawaited(_onAddMpc()) : null,
          ),
        // Tab 3: Skins (lazy)
        if (!_activatedTabs.contains(ShellTab.skins))
          const SizedBox.shrink()
        else
          const ProjectsScreen(embedded: true),
      ],
    );
  }

  Widget _buildRemoteWorkspace(String endpoint) {
    final showLiveScreen =
        _tab == ShellTab.remote && _remoteSubTab == _RemoteSubTab.liveScreen;

    return IndexedStack(
      index: _remoteSubTab.index,
      children: [
        // Only keep live framebuffer stream active while visible.
        if (showLiveScreen)
          _SafeLiveScreenView(
            key: ValueKey('live-$endpoint'),
            endpoint: endpoint,
            onGoToDevices: () => _switchToTab(ShellTab.devices),
          )
        else
          const SizedBox.shrink(),
        RemoteToolsScreen(
          key: ValueKey('samples-$endpoint'),
          initialEndpoint: endpoint,
          standalone: false,
          embedded: true,
        ),
      ],
    );
  }

  Widget _buildRemoteModeToggleIcon(StudioTokens tokens) {
    final onSamples = _remoteSubTab == _RemoteSubTab.samples;
    return IconButton(
      tooltip: onSamples ? 'Switch to Live Screen' : 'Switch to Samples & Projects',
      onPressed: () => setState(() {
        _remoteSubTab =
            onSamples ? _RemoteSubTab.liveScreen : _RemoteSubTab.samples;
      }),
      icon: Icon(
        onSamples ? Icons.monitor_outlined : Icons.graphic_eq,
        size: 20,
        color: onSamples ? tokens.accent : null,
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final colours = Theme.of(context).colorScheme;
    final size = MediaQuery.sizeOf(context);
    final width = size.width;
    final compactHeight = size.height < 500;
    final wide = width >= 720;

    final Widget scaffold;
    if (wide) {
      scaffold = Scaffold(
        backgroundColor: colours.surfaceContainerLow,
        body: SafeArea(
          child: Row(
            children: [
              NavigationRail(
                backgroundColor: tokens.surface1,
                minWidth: compactHeight ? 52 : 72,
                selectedIndex: _tab.index,
                labelType: compactHeight
                    ? NavigationRailLabelType.none
                    : NavigationRailLabelType.all,
                onDestinationSelected: (index) => _switchToTab(ShellTab.values[index]),
                leading: Padding(
                  padding: EdgeInsets.only(top: compactHeight ? 4 : 8, bottom: compactHeight ? 4 : 12),
                  child: Tooltip(
                    message: 'TUISkinDeck',
                    child: StudioMark(),
                  ),
                ),
                destinations: const [
                  NavigationRailDestination(
                    icon: Icon(Icons.speaker_group_outlined),
                    selectedIcon: Icon(Icons.speaker_group),
                    label: Text('Devices'),
                  ),
                  NavigationRailDestination(
                    icon: Icon(Icons.folder_outlined),
                    selectedIcon: Icon(Icons.folder),
                    label: Text('Files'),
                  ),
                  NavigationRailDestination(
                    icon: Icon(Icons.touch_app_outlined),
                    selectedIcon: Icon(Icons.touch_app),
                    label: Text('Remote'),
                  ),
                  NavigationRailDestination(
                    icon: Icon(Icons.palette_outlined),
                    selectedIcon: Icon(Icons.palette),
                    label: Text('Skins'),
                  ),
                ],
                trailing: isMacOs ? null : Expanded(
                  child: Align(
                    alignment: Alignment.bottomCenter,
                    child: Padding(
                      padding: const EdgeInsets.only(bottom: 12),
                      child: Column(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          IconButton(
                            tooltip: 'Setup guide',
                            onPressed: () => unawaited(_openOnboarding(auto: false)),
                            icon: const Icon(Icons.help_outline, size: 20),
                          ),
                          IconButton(
                            tooltip: 'Report a problem',
                            onPressed: () => showIssueReporter(context),
                            icon: const Icon(Icons.bug_report_outlined, size: 20),
                          ),
                          IconButton(
                            tooltip: 'Settings',
                            onPressed: () => showStudioSettings(
                              context,
                              onOpenOnboarding: () => unawaited(_openOnboarding(auto: false)),
                            ),
                            icon: const Icon(Icons.settings_outlined, size: 20),
                          ),
                          const StudioThemeButton(),
                        ],
                      ),
                    ),
                  ),
                ),
              ),
              VerticalDivider(width: 1, thickness: 1, color: tokens.borderSubtle),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    Container(
                      height: compactHeight ? 40 : 52,
                      padding: EdgeInsets.symmetric(horizontal: compactHeight ? 12 : 20),
                      decoration: BoxDecoration(
                        color: tokens.surface1,
                        border: Border(bottom: BorderSide(color: tokens.borderSubtle)),
                      ),
                      child: Row(
                        children: [
                          Text(
                            _tab == ShellTab.devices
                                ? 'TUISkinDeck'
                                : (_tab == ShellTab.remote &&
                                        _remoteSubTab == _RemoteSubTab.samples
                                    ? 'Samples & Projects'
                                    : _tabTitle(_tab)),
                            style: compactHeight ? tokens.title : tokens.heading,
                          ),
                          const Spacer(),
                          if (_tab == ShellTab.remote && _activeEndpoint != null)
                            _buildRemoteModeToggleIcon(tokens),
                          IconButton(
                            tooltip: 'Assistant — voice & AI commands',
                            onPressed: () => unawaited(showDeckAgentSheet(context)),
                            icon: Icon(Icons.auto_awesome, size: 20, color: tokens.accent),
                          ),
                          if (supportsAgentDictation)
                            IconButton(
                              tooltip: 'Voice command',
                              onPressed: () =>
                                  unawaited(showDeckAgentSheet(context, startDictation: true)),
                              icon: const Icon(Icons.mic_none, size: 20),
                            ),
                          if (lan.lanAvailable) ...[
                            const SizedBox(width: 4),
                            _buildActiveDevicePill(compact: compactHeight),
                          ],
                        ],
                      ),
                    ),
                    Expanded(child: _buildTabBody()),
                  ],
                ),
              ),
            ],
          ),
        ),
      );
    } else {
      scaffold = Scaffold(
        backgroundColor: colours.surfaceContainerLow,
        appBar: AppBar(
          centerTitle: false,
          titleSpacing: 14,
          title: Row(
            children: [
              if (_tab == ShellTab.devices) ...[
                StudioMark(),
                const SizedBox(width: 8),
              ],
              Flexible(
                child: Text(
                  _tab == ShellTab.devices ? 'TUISkinDeck' : _tabTitle(_tab),
                  overflow: TextOverflow.ellipsis,
                  style: const TextStyle(fontWeight: FontWeight.w700, fontSize: 16),
                ),
              ),
            ],
          ),
          actions: [
            if (_tab == ShellTab.remote && _activeEndpoint != null)
              _buildRemoteModeToggleIcon(tokens),
            IconButton(
              tooltip: 'Assistant — voice & AI commands',
              onPressed: () => unawaited(showDeckAgentSheet(context)),
              icon: Icon(Icons.auto_awesome, size: 20, color: tokens.accent),
            ),
            if (supportsAgentDictation)
              IconButton(
                tooltip: 'Voice command',
                onPressed: () => unawaited(showDeckAgentSheet(context, startDictation: true)),
                icon: const Icon(Icons.mic_none, size: 20),
              ),
            if (lan.lanAvailable)
              Padding(
                padding: const EdgeInsets.only(right: 4),
                child: _buildActiveDevicePill(compact: true),
              ),
            if (!isMacOs)
            IconButton(
              tooltip: 'Settings',
              onPressed: () => showStudioSettings(
                context,
                onOpenOnboarding: () => unawaited(_openOnboarding(auto: false)),
              ),
              icon: const Icon(Icons.settings_outlined, size: 20),
            ),
            if (!isMacOs) const StudioThemeButton(),
            const SizedBox(width: 4),
          ],
        ),
        body: SafeArea(
          top: false,
          bottom: false,
          child: _buildTabBody(),
        ),
        bottomNavigationBar: NavigationBar(
          selectedIndex: _tab.index,
          onDestinationSelected: (index) => _switchToTab(ShellTab.values[index]),
          destinations: const [
            NavigationDestination(
              icon: Icon(Icons.speaker_group_outlined),
              selectedIcon: Icon(Icons.speaker_group),
              label: 'Devices',
            ),
            NavigationDestination(
              icon: Icon(Icons.folder_outlined),
              selectedIcon: Icon(Icons.folder),
              label: 'Files',
            ),
            NavigationDestination(
              icon: Icon(Icons.touch_app_outlined),
              selectedIcon: Icon(Icons.touch_app),
              label: 'Remote',
            ),
            NavigationDestination(
              icon: Icon(Icons.palette_outlined),
              selectedIcon: Icon(Icons.palette),
              label: 'Skins',
            ),
          ],
        ),
      );
    }

    if (!isMacOs) return scaffold;
    final appearance = StudioAppearance.of(context);
    return ScreenMenus(
      base: true,
      menus: [
        PlatformMenu(
          label: 'TUISkinDeck',
          menus: [
            if (PlatformProvidedMenuItem.hasMenu(PlatformProvidedMenuItemType.about))
              const PlatformProvidedMenuItem(type: PlatformProvidedMenuItemType.about),
            PlatformMenuItem(
              label: 'Settings…',
              shortcut: const SingleActivator(LogicalKeyboardKey.comma, meta: true),
              onSelected: () => showStudioSettings(
                context,
                onOpenOnboarding: () => unawaited(_openOnboarding(auto: false)),
              ),
            ),
            if (PlatformProvidedMenuItem.hasMenu(PlatformProvidedMenuItemType.quit))
              const PlatformProvidedMenuItem(type: PlatformProvidedMenuItemType.quit),
          ],
        ),
        PlatformMenu(
          label: 'File',
          menus: [
            if (lan.lanAvailable)
              PlatformMenuItem(
                label: 'Add MPC Device…',
                onSelected: _connecting ? null : () => unawaited(_onAddMpc()),
              ),
            PlatformMenuItem(
              label: 'Devices',
              shortcut: const SingleActivator(LogicalKeyboardKey.digit1, meta: true),
              onSelected: () => _switchToTab(ShellTab.devices),
            ),
            PlatformMenuItem(
              label: 'Files',
              shortcut: const SingleActivator(LogicalKeyboardKey.digit2, meta: true),
              onSelected: () => _switchToTab(ShellTab.files),
            ),
            PlatformMenuItem(
              label: 'Remote',
              shortcut: const SingleActivator(LogicalKeyboardKey.digit3, meta: true),
              onSelected: () => _switchToTab(ShellTab.remote),
            ),
            PlatformMenuItem(
              label: 'Skins',
              shortcut: const SingleActivator(LogicalKeyboardKey.digit4, meta: true),
              onSelected: () => _switchToTab(ShellTab.skins),
            ),
          ],
        ),
        if (appearance != null)
          PlatformMenu(
            label: 'View',
            menus: [
              PlatformMenuItem(
                label: appearance.dark ? 'Switch to Light Mode' : 'Switch to Dark Mode',
                onSelected: appearance.onToggle,
              ),
            ],
          ),
        PlatformMenu(
          label: 'Help',
          menus: [
            PlatformMenuItem(
              label: 'Setup Guide',
              onSelected: () => unawaited(_openOnboarding(auto: false)),
            ),
            PlatformMenuItem(
              label: 'Report a Problem…',
              onSelected: () => showIssueReporter(context),
            ),
          ],
        ),
      ],
      child: scaffold,
    );
  }
}

class _SafeLiveScreenView extends StatelessWidget {
  const _SafeLiveScreenView({
    super.key,
    required this.endpoint,
    required this.onGoToDevices,
  });

  final String endpoint;
  final VoidCallback onGoToDevices;

  @override
  Widget build(BuildContext context) {
    if (!remote_mpc.remoteMpcSupported) {
      return _NoMpcEmptyState(
        icon: Icons.monitor_outlined,
        title: 'Live Screen requires native app',
        subtitle: 'MPC screen mirroring connects over LAN SSH on desktop and mobile.',
        onGoToDevices: onGoToDevices,
      );
    }
    try {
      return remote_mpc.buildMpcRemoteControlPage(endpoint);
    } catch (_) {
      return _NoMpcEmptyState(
        icon: Icons.link_off_outlined,
        title: 'MPC session disconnected',
        subtitle: 'Reconnect to $endpoint to resume live screen control.',
        onGoToDevices: onGoToDevices,
      );
    }
  }
}

class _NoMpcEmptyState extends StatelessWidget {
  const _NoMpcEmptyState({
    required this.icon,
    required this.title,
    required this.subtitle,
    required this.onGoToDevices,
    this.onAddMpc,
    this.onRemoteScreen,
  });

  final IconData icon;
  final String title;
  final String subtitle;
  final VoidCallback onGoToDevices;
  final VoidCallback? onAddMpc;
  final VoidCallback? onRemoteScreen;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return Center(
      child: ConstrainedBox(
        constraints: const BoxConstraints(maxWidth: 440),
        child: Padding(
          padding: EdgeInsets.all(tokens.spaceXl),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              Container(
                width: 60,
                height: 60,
                decoration: BoxDecoration(
                  color: tokens.accent.withValues(alpha: 0.12),
                  borderRadius: BorderRadius.circular(tokens.radiusLg),
                  border: Border.all(color: tokens.accent.withValues(alpha: 0.3)),
                ),
                child: Icon(icon, size: 28, color: tokens.accent),
              ),
              SizedBox(height: tokens.spaceLg),
              Text(title, textAlign: TextAlign.center, style: tokens.title),
              SizedBox(height: tokens.spaceSm),
              Text(
                subtitle,
                textAlign: TextAlign.center,
                style: tokens.caption,
              ),
              SizedBox(height: tokens.spaceLg),
              Wrap(
                spacing: tokens.spaceSm,
                runSpacing: tokens.spaceSm,
                alignment: WrapAlignment.center,
                children: [
                  FilledButton.icon(
                    onPressed: onGoToDevices,
                    icon: const Icon(Icons.speaker_group_outlined, size: 18),
                    label: const Text('Go to Devices'),
                  ),
                  if (onRemoteScreen != null)
                    OutlinedButton.icon(
                      onPressed: onRemoteScreen,
                      icon: const Icon(Icons.monitor_outlined, size: 18),
                      label: const Text('MPC Remote Screen'),
                    ),
                  if (onAddMpc != null)
                    OutlinedButton.icon(
                      onPressed: onAddMpc,
                      icon: const Icon(Icons.add, size: 18),
                      label: const Text('Add MPC'),
                    ),
                ],
              ),
            ],
          ),
        ),
      ),
    );
  }
}
