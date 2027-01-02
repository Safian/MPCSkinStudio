// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';
import 'dart:ui' show AppExitResponse;

import 'package:flutter/foundation.dart'
    as platform
    show kIsWeb;
import 'package:flutter/services.dart' show LogicalKeyboardKey, SystemUiOverlayStyle;
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../../agent_dictation.dart';
import '../../app_name.dart';
import '../../dashboard_screen.dart';
import '../../issue_report.dart';
import '../../mpc/mpc_remote_models.dart';
import '../../mpc/lan_stub.dart' if (dart.library.io) '../../mpc/lan_dialog.dart' as lan;
import '../../mpc/mpc_picker_stub.dart'
    if (dart.library.io) '../../mpc/mpc_picker_dialog.dart'
    as mpc_picker;
import '../../mpc/mpc_remote_stub.dart'
    if (dart.library.io) '../../mpc/mpc_remote_projects.dart'
    as remote_mpc;
import '../../platform/platform_info.dart';
import '../../mpc/mpc_plugin_guard.dart';
import '../../remote/commander_widgets.dart' show confirmDialog;
import '../../remote/mpc_edit_sessions.dart';
import '../../remote/mpc_file_browser_screen.dart';
import '../../remote/remote_tools_screen.dart';
import '../../studio_theme.dart';
import '../../widgets/mpc_stop_consent_dialog.dart';
import '../../widgets/app_menu.dart';
import '../../widgets/onboarding_dialog.dart';
import '../../widgets/page_header.dart';
import '../../widgets/studio_settings_dialog.dart';
import '../deck_agent/deck_agent_models.dart';
import '../deck_agent/deck_agent_sheet.dart';
import '../skin_studio/skin_studio.dart';
import 'active_device_pill.dart';
import 'shell_sidebar.dart';

export 'shell_sidebar.dart' show ShellTab;


/// The root shell: Devices, Files, Samples and Screen for the active MPC, and
/// Skins for Skin Studio. A sidebar on wide windows, bottom tabs on phones.
class AppShell extends ConsumerStatefulWidget {
  const AppShell({super.key, this.initialTab = ShellTab.devices});

  final ShellTab initialTab;

  @override
  ConsumerState<AppShell> createState() => _AppShellState();
}

class _AppShellState extends ConsumerState<AppShell> {
  late ShellTab _tab;

  /// The pages move between the wide and the narrow shell, as when a phone is turned, and keep
  /// their state.
  final _bodyKey = GlobalKey();
  final Set<ShellTab> _activatedTabs = <ShellTab>{};

  List<mpc_picker.MpcDeviceEntry> _devices = const [];
  String? _activeEndpoint;
  String? _activeTitle;
  bool _connecting = false;
  VoidCallback? _stopSharedProjects;
  SampleProjectRequest? _projectRequest;
  late final AppLifecycleListener _exitListener;
  bool _askingToExit = false;

  @override
  void initState() {
    super.initState();
    _tab = widget.initialTab;
    _activatedTabs.add(_tab);
    _registerDeckAgent();
    mpcStopConsent = (_, folders) async => mounted && await showMpcStopConsent(context, folders);
    _exitListener = AppLifecycleListener(onExitRequested: _confirmExit);
    lan.lanStatus.addListener(_onLanChanged);
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (!mounted) return;
      refreshSkins(context);
      unawaited(_openOnboarding(auto: true));
      unawaited(_syncDevices());
    });
    _stopSharedProjects = listenForSharedSkins(context);
  }

  @override
  void dispose() {
    _unregisterDeckAgent();
    mpcStopConsent = null;
    _exitListener.dispose();
    lan.lanStatus.removeListener(_onLanChanged);
    _stopSharedProjects?.call();
    super.dispose();
  }

  /// Quitting forgets the MPC edit sessions, so changes that were not sent need a yes.
  Future<AppExitResponse> _confirmExit() async {
    if (_askingToExit) return AppExitResponse.cancel;
    _askingToExit = true;
    try {
      final names = await mpcEditSessions.unsyncedNames();
      if (names.isEmpty || !mounted) return AppExitResponse.exit;
      final ok = await confirmDialog(
        context,
        title: 'Quit without syncing?',
        message:
            'Your latest changes to ${names.map((name) => '"$name"').join(', ')} have not reached the MPC. Quitting discards them.',
        confirmLabel: 'Quit and discard',
        destructive: true,
      );
      return ok == null ? AppExitResponse.cancel : AppExitResponse.exit;
    } finally {
      _askingToExit = false;
    }
  }

  void _registerDeckAgent() {
    deckAgentRegistry.getActiveWorkspace = () => _tab.name;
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
        case 'screen' || 'remote':
          _switchToTab(ShellTab.screen);
        case 'samples':
          _switchToTab(ShellTab.samples);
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

  void _switchToTab(ShellTab tab, {String? endpoint, String? title}) {
    setState(() {
      _tab = tab;
      _activatedTabs.add(tab);
      if (endpoint != null) {
        _activeEndpoint = endpoint;
        if (title != null) {
          _activeTitle = title;
        }
      }
    });
  }

  void _openSamplesProject(String endpoint, String title, MpcRemoteProject project) {
    _projectRequest = SampleProjectRequest(endpoint, project);
    _switchToTab(ShellTab.samples, endpoint: endpoint, title: title);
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
    final onAddGitHub = !platform.kIsWeb ? () => addSkinRepository(context) : null;
    return auto
        ? maybeShowOnboarding(
            context,
            onAddMpc: onAddMpc,
            onAddGitHub: onAddGitHub,
            savedMpcCount: mpc_picker.savedMpcCount,
            savedGitHubCount: savedSkinRepositoryCount,
            showMpc: lan.lanAvailable,
            showGitHub: !platform.kIsWeb,
            showFolder: isDesktop || isIos,
          )
        : showOnboarding(
            context,
            onAddMpc: onAddMpc,
            onAddGitHub: onAddGitHub,
            savedMpcCount: mpc_picker.savedMpcCount,
            savedGitHubCount: savedSkinRepositoryCount,
            showMpc: lan.lanAvailable,
            showGitHub: !platform.kIsWeb,
            showFolder: isDesktop || isIos,
          );
  }

  void _openAssistant({bool dictate = false}) =>
      unawaited(showDeckAgentSheet(context, startDictation: dictate));

  void _openSettings() => showStudioSettings(
    context,
    onOpenOnboarding: () => unawaited(_openOnboarding(auto: false)),
  );

  Widget _buildActiveDevicePill({bool compact = false, bool sidebar = false}) => ActiveDevicePill(
    activeEndpoint: _activeEndpoint,
    activeTitle: _activeTitle,
    devices: _devices,
    connecting: _connecting,
    compact: compact,
    sidebar: sidebar,
    onSelectDevice: _onSelectDeviceFromPill,
    onDisconnectDevice: _onDisconnectDevice,
    onAddDevice: lan.lanAvailable ? _onAddMpc : null,
    onManageDevices: _tab == ShellTab.devices ? null : () => _switchToTab(ShellTab.devices),
  );

  /// On phones the page header carries what the sidebar holds on wide windows.
  List<Widget> _phoneActions() => [
    IconButton(
      tooltip: 'Assistant — voice & AI commands',
      onPressed: _openAssistant,
      icon: Icon(Icons.auto_awesome, size: 20, color: context.studio.accent),
    ),
    if (supportsAgentDictation)
      IconButton(
        tooltip: 'Voice command',
        onPressed: () => _openAssistant(dictate: true),
        icon: const Icon(Icons.mic_none, size: 20),
      ),
    // The Devices page lists the MPCs itself.
    if (lan.lanAvailable && _tab != ShellTab.devices) _buildActiveDevicePill(compact: true),
    if (!isMacOs)
      IconButton(
        tooltip: 'Settings',
        onPressed: _openSettings,
        icon: const Icon(Icons.settings_outlined, size: 20),
      ),
  ];

  Widget _buildTabBody(List<Widget> headerActions) {
    final endpoint = _activeEndpoint;
    return IndexedStack(
      index: _tab.index,
      children: [
        DashboardScreen(
          activeEndpoint: endpoint,
          visible: _tab == ShellTab.devices,
          shellDevices: _devices,
          headerActions: headerActions,

          onDevicesChanged: () => unawaited(_syncDevices()),
          onOpenWorkspace: _switchToTab,
          onOpenProject: _openSamplesProject,
          continueSkin: continueSkinCard(onAllSkins: () => _switchToTab(ShellTab.skins)),
          recentSkins: recentSkinsColumn(onAllSkins: () => _switchToTab(ShellTab.skins)),
        ),
        // Files and the later pages are built on the first visit.
        if (!_activatedTabs.contains(ShellTab.files))
          const SizedBox.shrink()
        else if (endpoint != null)
          MpcFileBrowserScreen(
            key: ValueKey('files-$endpoint'),
            endpoint: endpoint,
            deviceTitle: _activeTitle,
            embedded: true,
            active: _tab == ShellTab.files,
            headerActions: headerActions,
          )
        else
          _page(
            ShellTab.files,
            headerActions,
            _noMpc(
              icon: Icons.folder_outlined,
              title: 'Connect an MPC to browse files',
              subtitle:
                  'Browse drives, move loops and samples, upload folders, and edit files '
                  'with auto-save back to your MPC.',
            ),
          ),
        if (!_activatedTabs.contains(ShellTab.samples))
          const SizedBox.shrink()
        else if (endpoint != null)
          RemoteToolsScreen(
            key: ValueKey('samples-$endpoint'),
            initialEndpoint: endpoint,
            openProject: _projectRequest?.endpoint == endpoint ? _projectRequest : null,
            embedded: true,
            deviceTitle: _activeTitle,
            headerActions: headerActions,
          )
        else
          _page(
            ShellTab.samples,
            headerActions,
            _noMpc(
              icon: Icons.graphic_eq,
              title: 'Connect an MPC to work with samples',
              subtitle:
                  'Browse project samples, normalize them, set BPM and root note, '
                  'and export WAVs.',
            ),
          ),
        if (!_activatedTabs.contains(ShellTab.screen))
          const SizedBox.shrink()
        else if (endpoint == null)
          _page(
            ShellTab.screen,
            headerActions,
            _noMpc(
              icon: Icons.touch_app_outlined,
              title: 'Connect an MPC to see its screen',
              subtitle:
                  'Mirror and control your MPC touchscreen, and capture screenshots '
                  'and video.',
              onRemoteScreen: remote_mpc.remoteMpcSupported
                  ? () => unawaited(remote_mpc.showRemoteScreen(context))
                  : null,
            ),
          )
        // Only keep the live framebuffer stream active while visible.
        else if (_tab == ShellTab.screen)
          _SafeLiveScreenView(
            key: ValueKey('live-$endpoint'),
            endpoint: endpoint,
            deviceName: _activeTitle,
            headerActions: headerActions,
            onGoToDevices: () => _switchToTab(ShellTab.devices),
          )
        else
          const SizedBox.shrink(),
        if (!_activatedTabs.contains(ShellTab.skins))
          const SizedBox.shrink()
        else
          skinStudioHome(headerActions: headerActions),
      ],
    );
  }


  Widget _page(ShellTab tab, List<Widget> headerActions, Widget body) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      PageHeader(title: tab.title, actions: headerActions),
      Expanded(child: body),
    ],
  );

  Widget _noMpc({
    required IconData icon,
    required String title,
    required String subtitle,
    VoidCallback? onRemoteScreen,
  }) => _NoMpcEmptyState(
    icon: icon,
    title: title,
    subtitle: subtitle,
    onGoToDevices: () => _switchToTab(ShellTab.devices),
    onRemoteScreen: onRemoteScreen,
    onAddMpc: lan.lanAvailable ? () => unawaited(_onAddMpc()) : null,
  );

  List<PlatformMenu> _menus(StudioAppearance? appearance) => [
    PlatformMenu(
      label: appName,
      menus: [
        if (PlatformProvidedMenuItem.hasMenu(PlatformProvidedMenuItemType.about))
          const PlatformProvidedMenuItem(type: PlatformProvidedMenuItemType.about),
        PlatformMenuItem(
          label: 'Settings…',
          shortcut: const SingleActivator(LogicalKeyboardKey.comma, meta: true),
          onSelected: _openSettings,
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
        for (final (tab, key) in const [
          (ShellTab.devices, LogicalKeyboardKey.digit1),
          (ShellTab.files, LogicalKeyboardKey.digit2),
          (ShellTab.samples, LogicalKeyboardKey.digit3),
          (ShellTab.screen, LogicalKeyboardKey.digit4),
          (ShellTab.skins, LogicalKeyboardKey.digit5),
        ])
          PlatformMenuItem(
            label: tab.title,
            shortcut: SingleActivator(key, meta: true),
            onSelected: () => _switchToTab(tab),
          ),
        PlatformMenuItem(
          label: 'Assistant',
          shortcut: const SingleActivator(LogicalKeyboardKey.keyK, meta: true),
          onSelected: _openAssistant,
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
  ];

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final width = MediaQuery.sizeOf(context).width;

    final Widget scaffold;
    if (width >= 720) {
      scaffold = Scaffold(
        backgroundColor: tokens.surface1,
        body: SafeArea(
          child: Row(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              ShellSidebar(
                width: width >= 900 ? 220 : 180,
                selected: _tab,
                onSelect: _switchToTab,
                onAssistant: _openAssistant,
                onDictate: supportsAgentDictation ? () => _openAssistant(dictate: true) : null,
                switcher: lan.lanAvailable ? _buildActiveDevicePill(sidebar: true) : null,
                utilities: isMacOs
                    ? const []
                    : [
                        IconButton(
                          tooltip: 'Setup guide',
                          onPressed: () => unawaited(_openOnboarding(auto: false)),
                          icon: const Icon(Icons.help_outline, size: 20),
                        ),
                        IconButton(
                          tooltip: 'Settings',
                          onPressed: _openSettings,
                          icon: const Icon(Icons.settings_outlined, size: 20),
                        ),
                        const StudioThemeButton(),
                      ],
              ),
              Expanded(
                child: KeyedSubtree(key: _bodyKey, child: _buildTabBody(const [])),
              ),
            ],
          ),
        ),
      );
    } else {
      scaffold = AnnotatedRegion<SystemUiOverlayStyle>(
        // There is no app bar to set the status bar's icon colour.
        value: tokens.dark ? SystemUiOverlayStyle.light : SystemUiOverlayStyle.dark,
        child: Scaffold(
          backgroundColor: tokens.surface1,
          body: SafeArea(
            bottom: false,
            child: KeyedSubtree(key: _bodyKey, child: _buildTabBody(_phoneActions())),
          ),
          bottomNavigationBar: NavigationBar(
            selectedIndex: _tab.index,
            onDestinationSelected: (index) => _switchToTab(ShellTab.values[index]),
            destinations: [
              for (final tab in ShellTab.values)
                NavigationDestination(
                  icon: Icon(tab.icon),
                  selectedIcon: Icon(tab.selectedIcon),
                  label: tab.title,
                ),
            ],
          ),
        ),
      );
    }

    if (!isMacOs) {
      // macOS gets this shortcut from its menu.
      return CallbackShortcuts(
        bindings: {
          const SingleActivator(LogicalKeyboardKey.keyK, control: true): _openAssistant,
          const SingleActivator(LogicalKeyboardKey.keyK, meta: true): _openAssistant,
          const SingleActivator(LogicalKeyboardKey.comma, control: true): _openSettings,
          const SingleActivator(LogicalKeyboardKey.comma, meta: true): _openSettings,
        },
        child: Focus(autofocus: true, child: scaffold),
      );
    }
    return ScreenMenus(
      base: true,
      menus: _menus(StudioAppearance.of(context)),
      child: scaffold,
    );
  }
}

class _SafeLiveScreenView extends StatelessWidget {
  const _SafeLiveScreenView({
    super.key,
    required this.endpoint,
    required this.onGoToDevices,
    this.deviceName,
    this.headerActions = const [],
  });

  final String endpoint;
  final VoidCallback onGoToDevices;
  final String? deviceName;
  final List<Widget> headerActions;

  Widget _withHeader(Widget body) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      PageHeader(title: ShellTab.screen.title, actions: headerActions),
      Expanded(child: body),
    ],
  );

  @override
  Widget build(BuildContext context) {
    if (!remote_mpc.remoteMpcSupported) {
      return _withHeader(
        _NoMpcEmptyState(
          icon: Icons.monitor_outlined,
          title: 'Live Screen requires native app',
          subtitle: 'MPC screen mirroring connects over LAN SSH on desktop and mobile.',
          onGoToDevices: onGoToDevices,
        ),
      );
    }
    try {
      return remote_mpc.buildMpcRemoteControlPage(
        endpoint,
        deviceName: deviceName,
        headerActions: headerActions,
      );
    } catch (_) {
      return _withHeader(
        _NoMpcEmptyState(
          icon: Icons.link_off_outlined,
          title: 'MPC session disconnected',
          subtitle: 'Reconnect to $endpoint to resume live screen control.',
          onGoToDevices: onGoToDevices,
        ),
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
