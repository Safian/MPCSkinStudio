// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';
import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

import 'core/studio_log.dart';
import 'features/shell/shell_sidebar.dart' show ShellTab;
import 'mpc/lan_stub.dart' if (dart.library.io) 'mpc/lan_dialog.dart' as lan;
import 'mpc/mpc_device_assets.dart';
import 'mpc/mpc_discovery_stub.dart'
    if (dart.library.io) 'mpc/mpc_discovery.dart'
    as discovery;
import 'mpc/mpc_picker_stub.dart'
    if (dart.library.io) 'mpc/mpc_picker_dialog.dart'
    as mpc_picker;
import 'mpc/mpc_remote_models.dart';
import 'mpc/mpc_remote_stub.dart'
    if (dart.library.io) 'mpc/mpc_remote_projects.dart'
    as remote_mpc;
import 'platform/platform_info.dart';
import 'studio_theme.dart';
import 'widgets/page_header.dart';

class _Device {
  const _Device({
    required this.endpoint,
    required this.host,
    required this.port,
    required this.title,
    required this.connected,
    required this.saved,
    required this.onlineOnLan,
    required this.likelyMpc,
    this.savedEntry,
    this.discovered,
  });

  final String endpoint;
  final String host;
  final int port;
  final String title;
  final bool connected;
  final bool saved;
  final bool onlineOnLan;
  final bool likelyMpc;
  final mpc_picker.MpcDeviceEntry? savedEntry;
  final DiscoveredMpc? discovered;

  String? get hardwareModel =>
      mpcDeviceModel(savedEntry?.model) ??
      mpcDeviceModel(discovered?.modelGuess) ??
      mpcDeviceModel(title);

  String get statusLabel {
    if (connected) return 'Connected';
    if (saved && !onlineOnLan) return 'Saved · Offline';
    return 'On the network';
  }

  String get origin => !saved
      ? 'found on the network'
      : isMacOs
      ? 'saved on this Mac'
      : 'saved on this device';
}

/// The Devices page: every saved or discovered MPC as a card, with the way back
/// into Skin Studio below (or, on very wide windows, beside) them.
class DashboardScreen extends StatefulWidget {
  const DashboardScreen({
    super.key,
    required this.activeEndpoint,
    required this.onOpenWorkspace,
    required this.onOpenProject,
    required this.onDevicesChanged,
    required this.continueSkin,
    required this.recentSkins,
    this.shellDevices = const [],
    this.headerActions = const [],
    this.visible = true,
  });

  final String? activeEndpoint;
  final void Function(ShellTab tab, {String? endpoint, String? title}) onOpenWorkspace;
  final void Function(String endpoint, String title, MpcRemoteProject project) onOpenProject;

  /// An MPC was added, connected or disconnected here.
  final VoidCallback onDevicesChanged;

  final Widget continueSkin;
  final Widget recentSkins;

  /// The shell's device list; a new one means the saved MPCs changed elsewhere.
  final List<mpc_picker.MpcDeviceEntry> shellDevices;
  final List<Widget> headerActions;

  /// False while the page is kept alive in a hidden tab.
  final bool visible;

  @override
  State<DashboardScreen> createState() => _DashboardScreenState();
}

class _DashboardScreenState extends State<DashboardScreen> {
  List<mpc_picker.MpcDeviceEntry> _savedEntries = const [];
  final Map<String, DiscoveredMpc> _discoveredByEndpoint = {};
  bool _scanning = false;
  bool _showOtherLanHosts = false;
  String? _connectingEndpoint;

  /// Projects of the connected MPCs, listed only where the layout shows them.
  final Map<String, List<MpcRemoteProject>> _projects = {};
  final Set<String> _listingProjects = {};

  @override
  void initState() {
    super.initState();
    lan.lanStatus.addListener(_onLanChanged);
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (!mounted) return;
      unawaited(_loadAndScan());
    });
  }

  @override
  void didUpdateWidget(covariant DashboardScreen oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (!identical(oldWidget.shellDevices, widget.shellDevices)) {
      unawaited(_refreshSavedEntries());
    }
  }

  @override
  void dispose() {
    lan.lanStatus.removeListener(_onLanChanged);
    super.dispose();
  }

  void _onLanChanged() {
    if (!mounted) return;
    unawaited(_refreshSavedEntries());
  }

  Future<void> _refreshSavedEntries() async {
    if (!lan.lanAvailable) return;
    final entries = await mpc_picker.listMpcEntries();
    if (!mounted) return;
    setState(() {
      _savedEntries = entries;
      _projects.removeWhere(
        (endpoint, _) => !entries.any((e) => e.endpoint == endpoint && e.connected),
      );
    });
  }

  Future<void> _loadAndScan() async {
    await _refreshSavedEntries();
    await _scanLan(autoAddIfEmpty: _savedEntries.isEmpty);
  }

  Future<void> _scanLan({bool autoAddIfEmpty = false}) async {
    if (!discovery.discoverySupported || _scanning) return;
    setState(() {
      _scanning = true;
      _discoveredByEndpoint.clear();
      _projects.clear();
    });
    try {
      final results = await discovery.discoverLanMpcs(
        onFound: (device) {
          if (!mounted) return;
          setState(() {
            _discoveredByEndpoint[device.endpoint] = device;
          });
        },
      );
      if (autoAddIfEmpty && _savedEntries.isEmpty) {
        final mpcs = [for (final d in results) if (d.likelyMpc) d];
        if (mpcs.isNotEmpty) {
          for (final d in mpcs) {
            await mpc_picker.saveDiscoveredMpc(
              host: d.host,
              port: d.port,
              model: d.modelGuess ?? d.displayTitle,
            );
          }
          await _refreshSavedEntries();
          if (mounted) widget.onDevicesChanged();
        }
      }
    } finally {
      if (mounted) setState(() => _scanning = false);
    }
  }

  Future<void> _listProjects(String endpoint) async {
    if (_projects.containsKey(endpoint) || !_listingProjects.add(endpoint)) return;
    var projects = const <MpcRemoteProject>[];
    try {
      projects = await remote_mpc.listMpcProjects(endpoint);
    } catch (error) {
      // The card then shows no project list; the Samples page reports the reason.
      StudioLog.warn('devices', 'Could not list the projects on $endpoint: $error');
    }
    _listingProjects.remove(endpoint);
    if (mounted) setState(() => _projects[endpoint] = projects);
  }

  (List<_Device>, int otherLanCount) _buildDevices() {
    final items = <_Device>[];
    final seenEndpoints = <String>{};

    // 1. Saved / connected devices first (connected sorted before disconnected).
    final sortedSaved = List<mpc_picker.MpcDeviceEntry>.of(_savedEntries)
      ..sort((a, b) {
        if (a.connected != b.connected) return a.connected ? -1 : 1;
        return a.displayTitle.toLowerCase().compareTo(b.displayTitle.toLowerCase());
      });

    for (final entry in sortedSaved) {
      seenEndpoints.add(entry.endpoint);
      final disc = _discoveredByEndpoint[entry.endpoint];
      items.add(
        _Device(
          endpoint: entry.endpoint,
          host: entry.host,
          port: entry.port,
          title: entry.displayTitle,
          connected: entry.connected,
          saved: true,
          onlineOnLan: disc != null,
          likelyMpc: true,
          savedEntry: entry,
          discovered: disc,
        ),
      );
    }

    // 2. Newly discovered LAN hosts not yet saved.
    var otherCount = 0;
    final newDiscovered = [
      for (final d in _discoveredByEndpoint.values)
        if (!seenEndpoints.contains(d.endpoint)) d,
    ]..sort((a, b) {
        if (a.likelyMpc != b.likelyMpc) return a.likelyMpc ? -1 : 1;
        return a.displayTitle.toLowerCase().compareTo(b.displayTitle.toLowerCase());
      });

    for (final d in newDiscovered) {
      if (!d.likelyMpc) {
        otherCount++;
        if (!_showOtherLanHosts) continue;
      }
      items.add(
        _Device(
          endpoint: d.endpoint,
          host: d.host,
          port: d.port,
          title: d.displayTitle,
          connected: false,
          saved: false,
          onlineOnLan: true,
          likelyMpc: d.likelyMpc,
          discovered: d,
        ),
      );
    }

    return (items, otherCount);
  }

  /// A tap on an MPC opens its screen, after connecting to it if needed.
  void _openScreen(_Device device) =>
      widget.onOpenWorkspace(ShellTab.screen, endpoint: device.endpoint, title: device.title);

  Future<void> _onTapDevice(_Device device) async {
    if (_connectingEndpoint != null) return;
    if (device.connected) {
      _openScreen(device);
      return;
    }

    setState(() => _connectingEndpoint = device.endpoint);
    var connectedNow = false;
    try {
      if (device.savedEntry != null) {
        connectedNow = await mpc_picker.connectMpcEntry(context, device.savedEntry!);
      } else {
        connectedNow = await remote_mpc.connectDiscoveredMpc(context, device.host, device.port);
      }
      if (!mounted) return;
      await _refreshSavedEntries();
    } finally {
      if (mounted) setState(() => _connectingEndpoint = null);
    }

    if (!mounted) return;
    widget.onDevicesChanged();
    if (!connectedNow) return;
    final (items, _) = _buildDevices();
    final updated = items.where((d) => d.endpoint == device.endpoint && d.connected).firstOrNull;
    if (updated != null) _openScreen(updated);
  }

  Future<void> _disconnectDevice(_Device device) async {
    await remote_mpc.disconnectMpcEndpoint(device.endpoint);
    if (!mounted) return;
    await _refreshSavedEntries();
    if (mounted) widget.onDevicesChanged();
  }

  Future<void> _addManualMpc() async {
    final added = await mpc_picker.showAddMpcFlow(context);
    if (!mounted || !added) return;
    await _refreshSavedEntries();
    if (mounted) widget.onDevicesChanged();
  }

  List<Widget> _actions(bool phone) {
    final add = _connectingEndpoint != null ? null : () => unawaited(_addManualMpc());
    final scan = _scanning ? null : () => unawaited(_scanLan());
    const spinner = SizedBox.square(
      dimension: 16,
      child: CircularProgressIndicator(strokeWidth: 2),
    );
    return [
      if (discovery.discoverySupported)
        phone
            ? IconButton(
                tooltip: 'Scan again',
                onPressed: scan,
                icon: _scanning ? spinner : const Icon(Icons.radar, size: 20),
              )
            : OutlinedButton(
                onPressed: scan,
                child: Text(_scanning ? 'Scanning…' : 'Scan again'),
              ),
      if (lan.lanAvailable)
        phone
            ? OutlinedButton(
                onPressed: add,
                style: OutlinedButton.styleFrom(
                  minimumSize: const Size(0, 36),
                  padding: const EdgeInsets.symmetric(horizontal: 12),
                ),
                child: const Text('Add'),
              )
            : FilledButton(onPressed: add, child: const Text('Add MPC')),
    ];
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final phone = MediaQuery.sizeOf(context).width < 720;
    final (devices, otherLanCount) = _buildDevices();
    final onNetwork = devices.where((d) => d.likelyMpc && (d.connected || d.onlineOnLan)).length;

    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        PageHeader(
          title: 'Devices',
          chip: phone || !discovery.discoverySupported ? null : '$onNetwork on this network',
          actions: [..._actions(phone), ...widget.headerActions],
        ),
        Expanded(
          child: LayoutBuilder(
            builder: (context, bounds) {
              final padding = phone ? 16.0 : 24.0;
              final gap = phone ? 12.0 : 20.0;
              // Room for the recent skins beside the devices.
              final wide = bounds.maxWidth >= 1200;
              const asideWidth = 380.0;
              final gridWidth = math.max(
                0.0,
                math.min(bounds.maxWidth - padding * 2, wide ? 1800.0 : 1060.0) -
                    (wide ? asideWidth + gap : 0),
              );
              final fits = math.max(1, math.min(3, ((gridWidth + gap) / (360 + gap)).floor()));
              final columns = phone ? 1 : math.min(fits, math.max(2, devices.length));
              final cardWidth = (gridWidth - gap * (columns - 1)) / columns;
              final pictureHeight = wide
                  ? (bounds.maxHeight * 0.4).clamp(220.0, 420.0)
                  : (cardWidth * 0.46).clamp(180.0, 240.0);

              Widget card(_Device device) {
                final selected =
                    device.connected &&
                    (widget.activeEndpoint == null || widget.activeEndpoint == device.endpoint);
                if (wide && widget.visible && selected && remote_mpc.remoteMpcSupported) {
                  WidgetsBinding.instance.addPostFrameCallback((_) {
                    if (mounted) unawaited(_listProjects(device.endpoint));
                  });
                }
                return _DeviceCard(
                  device: device,
                  selected: selected,
                  phone: phone,
                  pictureHeight: pictureHeight,
                  connecting: _connectingEndpoint == device.endpoint,
                  busy: _connectingEndpoint != null,
                  projects: wide ? _projects[device.endpoint] : null,
                  onTap: () => unawaited(_onTapDevice(device)),
                  onOpen: (tab) => widget.onOpenWorkspace(
                    tab,
                    endpoint: device.endpoint,
                    title: device.title,
                  ),
                  onOpenProject: (project) =>
                      widget.onOpenProject(device.endpoint, device.title, project),
                  onDisconnect: () => unawaited(_disconnectDevice(device)),
                );
              }

              final grid = Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  if (devices.isEmpty)
                    _NoDevicesCard(
                      scanning: _scanning,
                      onAdd: lan.lanAvailable ? () => unawaited(_addManualMpc()) : null,
                    )
                  else
                    for (var start = 0; start < devices.length; start += columns) ...[
                      if (start > 0) SizedBox(height: gap),
                      if (columns == 1)
                        card(devices[start])
                      else
                        IntrinsicHeight(
                          child: Row(
                            crossAxisAlignment: CrossAxisAlignment.stretch,
                            children: [
                              for (var i = start; i < start + columns; i++) ...[
                                if (i > start) SizedBox(width: gap),
                                Expanded(
                                  child: i < devices.length
                                      ? card(devices[i])
                                      : const SizedBox.shrink(),
                                ),
                              ],
                            ],
                          ),
                        ),
                    ],
                  if (otherLanCount > 0) ...[
                    const SizedBox(height: 12),
                    Align(
                      alignment: Alignment.centerLeft,
                      child: FilterChip(
                        label: Text('Other network hosts ($otherLanCount)'),
                        selected: _showOtherLanHosts,
                        onSelected: (v) => setState(() => _showOtherLanHosts = v),
                      ),
                    ),
                  ],
                  if (!wide) ...[SizedBox(height: gap), widget.continueSkin],
                ],
              );

              return SingleChildScrollView(
                padding: EdgeInsets.fromLTRB(padding, phone ? 4 : padding, padding, padding),
                child: Align(
                  alignment: Alignment.topLeft,
                  child: wide
                      ? ConstrainedBox(
                          constraints: const BoxConstraints(maxWidth: 1800),
                          child: Row(
                            crossAxisAlignment: CrossAxisAlignment.start,
                            children: [
                              Expanded(child: grid),
                              SizedBox(width: gap),
                              SizedBox(width: asideWidth, child: widget.recentSkins),
                            ],
                          ),
                        )
                      : ConstrainedBox(
                          constraints: const BoxConstraints(maxWidth: 1060),
                          child: grid,
                        ),
                ),
              );
            },
          ),
        ),
        if (!lan.lanAvailable)
          Padding(
            padding: const EdgeInsets.all(12),
            child: Text(
              'Connecting to an MPC needs the desktop or mobile app.',
              textAlign: TextAlign.center,
              style: tokens.caption,
            ),
          ),
      ],
    );
  }
}

class _DeviceCard extends StatelessWidget {
  const _DeviceCard({
    required this.device,
    required this.selected,
    required this.phone,
    required this.pictureHeight,
    required this.connecting,
    required this.busy,
    required this.projects,
    required this.onTap,
    required this.onOpen,
    required this.onOpenProject,
    required this.onDisconnect,
  });

  final _Device device;
  final bool selected;
  final bool phone;
  final double pictureHeight;
  final bool connecting;
  final bool busy;
  final List<MpcRemoteProject>? projects;
  final VoidCallback onTap;
  final ValueChanged<ShellTab> onOpen;
  final ValueChanged<MpcRemoteProject> onOpenProject;
  final VoidCallback onDisconnect;

  /// The photo of the model, its name where there is none, or an icon for unknown hardware.
  Widget _picture(StudioTokens tokens, {double? width, required double height}) {
    final model = device.hardwareModel;
    final photo = mpcDeviceImageAsset(model);
    return Container(
      width: width,
      height: height,
      padding: EdgeInsets.all(height > 100 ? 16 : 6),
      decoration: BoxDecoration(
        color: tokens.surface4,
        borderRadius: BorderRadius.circular(10),
      ),
      child: photo != null
          ? Image.asset(photo, fit: BoxFit.contain, filterQuality: FilterQuality.medium)
          : Center(
              child: model != null
                  ? FittedBox(
                      fit: BoxFit.scaleDown,
                      child: Text(model, style: tokens.title.copyWith(color: tokens.textMuted)),
                    )
                  : Icon(
                      Icons.speaker_group_outlined,
                      size: math.min(48, height / 2),
                      color: tokens.textMuted,
                    ),
            ),
    );
  }

  Widget _connectButton() => FilledButton(
    onPressed: busy ? null : onTap,
    style: FilledButton.styleFrom(minimumSize: const Size(0, 40)),
    child: connecting
        ? const SizedBox.square(dimension: 16, child: CircularProgressIndicator(strokeWidth: 2))
        : const Text('Connect'),
  );

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final connected = device.connected;
    final name = Text(
      device.title,
      maxLines: 1,
      overflow: TextOverflow.ellipsis,
      style: tokens.heading.copyWith(fontSize: phone ? 16 : 20),
    );
    final address = tokens.mono.copyWith(fontSize: 12, color: tokens.textMuted);

    final Widget content;
    if (phone && !connected) {
      content = Row(
        children: [
          _picture(tokens, width: 96, height: 56),
          const SizedBox(width: 10),
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                name,
                Text(device.endpoint, maxLines: 1, overflow: TextOverflow.ellipsis, style: address),
                Text(device.statusLabel, style: tokens.caption),
              ],
            ),
          ),
          const SizedBox(width: 8),
          _connectButton(),
        ],
      );
    } else {
      final list = projects;
      content = Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          SizedBox(
            height: 32,
            child: Row(
              children: [
                Expanded(
                  child: Row(
                    children: [
                      Flexible(child: name),
                      const SizedBox(width: 10),
                      StatusChip(
                        label: device.statusLabel,
                        color: connected ? tokens.success : null,
                      ),
                    ],
                  ),
                ),
                if (connected && phone)
                  IconButton(
                    tooltip: 'Disconnect',
                    visualDensity: VisualDensity.compact,
                    onPressed: onDisconnect,
                    icon: const Icon(Icons.link_off, size: 18),
                  )
                else if (connected)
                  TextButton(
                    onPressed: onDisconnect,
                    style: TextButton.styleFrom(
                      foregroundColor: tokens.textPrimary,
                      side: BorderSide(color: tokens.borderSubtle),
                    ),
                    child: const Text('Disconnect'),
                  ),
              ],
            ),
          ),
          const SizedBox(height: 14),
          _picture(tokens, height: pictureHeight),
          const SizedBox(height: 12),
          Text(
            connected && phone ? device.endpoint : '${device.endpoint}  ·  ${device.origin}',
            maxLines: 1,
            overflow: TextOverflow.ellipsis,
            style: address,
          ),
          if (!connected) ...[const SizedBox(height: 14), _connectButton()],
          // On phones the bottom tabs open these for the active MPC.
          if (connected && !phone) ...[
            const SizedBox(height: 14),
            Row(
              children: [
                for (final tab in const [ShellTab.files, ShellTab.samples, ShellTab.screen]) ...[
                  if (tab != ShellTab.files) const SizedBox(width: 8),
                  Expanded(
                    child: OutlinedButton(
                      onPressed: () => onOpen(tab),
                      style: OutlinedButton.styleFrom(minimumSize: const Size(0, 40)),
                      child: Text(tab.title),
                    ),
                  ),
                ],
              ],
            ),
          ],
          if (connected && list != null && list.isNotEmpty) ...[
            const SizedBox(height: 24),
            Text('Projects on this MPC', style: tokens.title.copyWith(fontSize: 14)),
            const SizedBox(height: 6),
            for (final project in list.take(5))
              InkWell(
                onTap: () => onOpenProject(project),
                child: Container(
                  height: 40,
                  padding: const EdgeInsets.symmetric(horizontal: 12),
                  decoration: BoxDecoration(
                    border: Border(bottom: BorderSide(color: tokens.borderSubtle)),
                  ),
                  child: Row(
                    children: [
                      Expanded(
                        child: Text(
                          // The same name on two drives is told apart by its drive.
                          list.where((other) => other.name == project.name).length > 1
                              ? '${project.name} · ${project.driveLabel}'
                              : project.name,
                          maxLines: 1,
                          overflow: TextOverflow.ellipsis,
                          style: tokens.body,
                        ),
                      ),
                      const SizedBox(width: 8),
                      Text('${project.wavCount} WAVs', style: tokens.caption),
                    ],
                  ),
                ),
              ),
          ],
        ],
      );
    }

    return Material(
      color: tokens.surface2,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(tokens.radiusLg),
        side: BorderSide(color: selected ? tokens.accent : tokens.borderSubtle),
      ),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        onTap: busy ? null : onTap,
        child: Padding(padding: EdgeInsets.all(phone ? 14 : 18), child: content),
      ),
    );
  }
}

class _NoDevicesCard extends StatelessWidget {
  const _NoDevicesCard({required this.scanning, required this.onAdd});

  final bool scanning;
  final VoidCallback? onAdd;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return Card(
      margin: EdgeInsets.zero,
      child: Padding(
        padding: const EdgeInsets.all(24),
        child: Column(
          children: [
            Text(scanning ? 'Looking for MPCs…' : 'No MPC yet', style: tokens.title),
            const SizedBox(height: 6),
            Text(
              'Add one by its IP address, or scan your network.',
              textAlign: TextAlign.center,
              style: tokens.caption,
            ),
            if (onAdd != null) ...[
              const SizedBox(height: 16),
              FilledButton(onPressed: onAdd, child: const Text('Add MPC')),
            ],
          ],
        ),
      ),
    );
  }
}
