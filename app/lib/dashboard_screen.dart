// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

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
import 'state/project_library_cubit.dart';
import 'studio_theme.dart';

class _CarouselDevice {
  const _CarouselDevice({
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

  String? get hardwareImageAsset =>
      mpcDeviceImageAsset(savedEntry?.model) ??
      mpcDeviceImageAsset(discovered?.modelGuess) ??
      mpcDeviceImageAsset(title);

  String get statusLabel {
    if (connected) return 'Connected';
    if (saved && onlineOnLan) return 'Online on LAN';
    if (saved) return 'Saved · Offline';
    return 'Found on LAN';
  }
}

class DashboardScreen extends ConsumerStatefulWidget {
  const DashboardScreen({
    super.key,
    this.activeEndpoint,
    required this.onSelectDevice,
    required this.onOpenWorkspace,
  });

  final String? activeEndpoint;
  final void Function(String endpoint, String title) onSelectDevice;
  final void Function(
    int tabIndex, {
    String? endpoint,
    String? title,
    bool? openSamples,
  }) onOpenWorkspace;

  @override
  ConsumerState<DashboardScreen> createState() => _DashboardScreenState();
}

class _DashboardScreenState extends ConsumerState<DashboardScreen> {
  List<mpc_picker.MpcDeviceEntry> _savedEntries = const [];
  final Map<String, DiscoveredMpc> _discoveredByEndpoint = {};
  bool _scanning = false;
  bool _showOtherLanHosts = false;
  String? _connectingEndpoint;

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
    setState(() => _savedEntries = entries);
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
        }
      }
    } finally {
      if (mounted) setState(() => _scanning = false);
    }
  }

  (List<_CarouselDevice>, int otherLanCount) _buildCarouselItems() {
    final items = <_CarouselDevice>[];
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
        _CarouselDevice(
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
        _CarouselDevice(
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

  Future<void> _onTapDevice(_CarouselDevice device) async {
    if (_connectingEndpoint != null) return;
    if (device.connected) {
      widget.onSelectDevice(device.endpoint, device.title);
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

    if (!mounted || !connectedNow) return;
    final (items, _) = _buildCarouselItems();
    final updated = items.where((d) => d.endpoint == device.endpoint && d.connected).firstOrNull;
    if (updated != null) widget.onSelectDevice(updated.endpoint, updated.title);
  }

  void _openFiles(_CarouselDevice device) {
    widget.onOpenWorkspace(1, endpoint: device.endpoint, title: device.title);
  }

  void _openRemote(_CarouselDevice device) {
    widget.onOpenWorkspace(
      2,
      endpoint: device.endpoint,
      title: device.title,
      openSamples: false,
    );
  }

  void _openSamples(_CarouselDevice device) {
    widget.onOpenWorkspace(
      2,
      endpoint: device.endpoint,
      title: device.title,
      openSamples: true,
    );
  }

  Future<void> _disconnectDevice(_CarouselDevice device) async {
    await remote_mpc.disconnectMpcEndpoint(device.endpoint);
    if (mounted) await _refreshSavedEntries();
  }

  Future<void> _addManualMpc() async {
    final added = await mpc_picker.showAddMpcFlow(context);
    if (!mounted) return;
    if (added) {
      await _refreshSavedEntries();
    }
  }

  void _openSkinEditor() => widget.onOpenWorkspace(3);

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final narrow = MediaQuery.sizeOf(context).width < 600;
    final hPad = narrow ? 16.0 : 32.0;
    final (carouselItems, otherLanCount) = _buildCarouselItems();

    return Align(
      alignment: Alignment.topCenter,
      child: ConstrainedBox(
        constraints: const BoxConstraints(maxWidth: 1384),
        child: SingleChildScrollView(
          padding: EdgeInsets.fromLTRB(hPad, narrow ? 12 : 20, hPad, 24),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Row(
                children: [
                  Text('MPC Devices', style: tokens.heading),
                  SizedBox(width: tokens.spaceSm),
                  if (_scanning)
                    Row(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        const SizedBox(
                          width: 13,
                          height: 13,
                          child: CircularProgressIndicator(strokeWidth: 2),
                        ),
                        SizedBox(width: tokens.spaceXs),
                        Text('Scanning LAN…', style: tokens.caption),
                      ],
                    ),
                  const Spacer(),
                  if (otherLanCount > 0) ...[
                    FilterChip(
                      label: Text('Other LAN ($otherLanCount)'),
                      selected: _showOtherLanHosts,
                      onSelected: (v) => setState(() => _showOtherLanHosts = v),
                    ),
                    SizedBox(width: tokens.spaceSm),
                  ],
                  if (discovery.discoverySupported)
                    OutlinedButton.icon(
                      onPressed: _scanning ? null : () => unawaited(_scanLan()),
                      style: OutlinedButton.styleFrom(
                        minimumSize: const Size(0, 32),
                        padding: const EdgeInsets.symmetric(horizontal: 10),
                      ),
                      icon: const Icon(Icons.radar, size: 16),
                      label: const Text('Scan'),
                    ),
                ],
              ),
              SizedBox(height: tokens.spaceMd),
              SizedBox(
                height: MediaQuery.sizeOf(context).height < 520 ? 200 : 222,
                child: ListView.separated(
                  scrollDirection: Axis.horizontal,
                  itemCount: carouselItems.length + 1,
                  separatorBuilder: (_, _) => SizedBox(width: tokens.spaceMd),
                  itemBuilder: (context, index) {
                    if (index == carouselItems.length) {
                      return _AddMpcCard(
                        onTap: _connectingEndpoint != null ? null : () => unawaited(_addManualMpc()),
                      );
                    }
                    final device = carouselItems[index];
                    final isSelected = device.connected &&
                        (widget.activeEndpoint == null ||
                            widget.activeEndpoint == device.endpoint);
                    return _MpcCarouselCard(
                      device: device,
                      selected: isSelected,
                      connecting: _connectingEndpoint == device.endpoint,
                      onTap: () => unawaited(_onTapDevice(device)),
                      onOpenFiles: device.connected ? () => _openFiles(device) : null,
                      onOpenRemote: device.connected ? () => _openRemote(device) : null,
                      onOpenSamples: device.connected ? () => _openSamples(device) : null,
                      onDisconnect: device.connected
                          ? () => unawaited(_disconnectDevice(device))
                          : null,
                    );
                  },
                ),
              ),
              SizedBox(height: tokens.spaceXl),
              Text('Tools', style: tokens.heading),
              SizedBox(height: tokens.spaceMd),
              BlocBuilder<ProjectLibraryCubit, ProjectLibraryState>(
                builder: (context, libraryState) {
                  final count = libraryState.projects.length;
                  return _SkinEditorToolCard(
                    skinCount: libraryState.loaded ? count : null,
                    onTap: _openSkinEditor,
                  );
                },
              ),
            ],
          ),
        ),
      ),
    );
  }
}

class _MpcCarouselCard extends StatelessWidget {
  const _MpcCarouselCard({
    required this.device,
    required this.selected,
    required this.connecting,
    required this.onTap,
    this.onOpenFiles,
    this.onOpenRemote,
    this.onOpenSamples,
    this.onDisconnect,
  });

  final _CarouselDevice device;
  final bool selected;
  final bool connecting;
  final VoidCallback onTap;
  final VoidCallback? onOpenFiles;
  final VoidCallback? onOpenRemote;
  final VoidCallback? onOpenSamples;
  final VoidCallback? onDisconnect;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final connected = device.connected;

    final card = InkWell(
      onTap: onTap,
      borderRadius: BorderRadius.circular(tokens.radiusLg),
      child: Container(
        width: 296,
        padding: EdgeInsets.all(tokens.spaceLg),
        decoration: BoxDecoration(
          color: connected ? tokens.surface2 : tokens.surface1,
          borderRadius: BorderRadius.circular(tokens.radiusLg),
          border: Border.all(
            color: selected
                ? tokens.accent
                : connected
                ? tokens.success.withValues(alpha: 0.5)
                : tokens.borderSubtle,
            width: selected ? 1.5 : 1.0,
          ),
          boxShadow: selected
              ? [
                  BoxShadow(
                    color: tokens.accent.withValues(alpha: 0.16),
                    blurRadius: 18,
                    offset: const Offset(0, 6),
                  ),
                ]
              : null,
        ),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Row(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Expanded(
                  child: device.hardwareImageAsset != null
                      ? Align(
                          alignment: Alignment.centerLeft,
                          child: SizedBox(
                            height: 60,
                            child: Image.asset(
                              device.hardwareImageAsset!,
                              fit: BoxFit.contain,
                            ),
                          ),
                        )
                      : Align(
                          alignment: Alignment.centerLeft,
                          child: _MpcMiniBadge(active: connected),
                        ),
                ),
                const SizedBox(width: 8),
                if (connecting)
                  const SizedBox(
                    width: 16,
                    height: 16,
                    child: CircularProgressIndicator(strokeWidth: 2),
                  )
                else
                  Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      Container(
                        padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 3),
                        decoration: BoxDecoration(
                          color: (connected ? tokens.success : tokens.textMuted).withValues(
                            alpha: 0.14,
                          ),
                          borderRadius: BorderRadius.circular(tokens.radiusPill),
                        ),
                        child: Row(
                          mainAxisSize: MainAxisSize.min,
                          children: [
                            Icon(
                              Icons.circle,
                              size: 7,
                              color: connected
                                  ? tokens.success
                                  : device.onlineOnLan
                                  ? tokens.accent
                                  : tokens.textMuted,
                            ),
                            const SizedBox(width: 5),
                            Text(
                              device.statusLabel,
                              style: tokens.caption.copyWith(
                                fontWeight: FontWeight.w600,
                                color: connected ? tokens.success : tokens.textSecondary,
                              ),
                            ),
                          ],
                        ),
                      ),
                      if (connected && onDisconnect != null) ...[
                        const SizedBox(width: 2),
                        SizedBox(
                          width: 24,
                          height: 24,
                          child: IconButton(
                            tooltip: 'Disconnect',
                            padding: EdgeInsets.zero,
                            iconSize: 15,
                            color: tokens.textMuted,
                            onPressed: onDisconnect,
                            icon: const Icon(Icons.link_off),
                          ),
                        ),
                      ],
                    ],
                  ),
              ],
            ),
            const Spacer(),
            Text(
              device.title,
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
              style: tokens.title,
            ),
            const SizedBox(height: 2),
            Text(
              device.endpoint,
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
              style: tokens.mono.copyWith(color: tokens.textSecondary),
            ),
            SizedBox(height: tokens.spaceSm),
            if (connected)
              Row(
                children: [
                  Expanded(
                    child: _QuickActionChip(
                      icon: Icons.folder_outlined,
                      label: 'Files',
                      onTap: onOpenFiles,
                    ),
                  ),
                  SizedBox(width: tokens.spaceXs + 2),
                  Expanded(
                    child: _QuickActionChip(
                      icon: Icons.touch_app_outlined,
                      label: 'Remote',
                      onTap: onOpenRemote,
                    ),
                  ),
                  SizedBox(width: tokens.spaceXs + 2),
                  Expanded(
                    child: _QuickActionChip(
                      icon: Icons.graphic_eq,
                      label: 'Samples',
                      onTap: onOpenSamples,
                    ),
                  ),
                ],
              )
            else
              Text(
                'Tap to connect',
                style: tokens.caption.copyWith(color: tokens.textMuted),
              ),
          ],
        ),
      ),
    );

    return Opacity(
      opacity: connected ? 1.0 : 0.48,
      child: card,
    );
  }
}

class _QuickActionChip extends StatelessWidget {
  const _QuickActionChip({
    required this.icon,
    required this.label,
    required this.onTap,
  });

  final IconData icon;
  final String label;
  final VoidCallback? onTap;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return Material(
      color: tokens.surface3,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(tokens.radiusSm),
        side: BorderSide(color: tokens.borderSubtle),
      ),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        onTap: onTap,
        child: Padding(
          padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 6),
          child: Row(
            mainAxisAlignment: MainAxisAlignment.center,
            mainAxisSize: MainAxisSize.min,
            children: [
              Icon(icon, size: 13.5, color: tokens.accent),
              const SizedBox(width: 4),
              Flexible(
                child: Text(
                  label,
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  style: tokens.caption.copyWith(
                    color: tokens.textPrimary,
                    fontWeight: FontWeight.w600,
                    fontSize: 11,
                  ),
                ),
              ),
            ],
          ),
        ),
      ),
    );
  }
}

class _MpcMiniBadge extends StatelessWidget {
  const _MpcMiniBadge({required this.active});

  final bool active;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final fg = active ? tokens.accent : tokens.textSecondary;
    return Container(
      width: 44,
      height: 36,
      padding: const EdgeInsets.all(5),
      decoration: BoxDecoration(
        color: active ? tokens.accent.withValues(alpha: 0.14) : tokens.surface3,
        borderRadius: BorderRadius.circular(tokens.radiusSm),
        border: Border.all(color: active ? tokens.accent.withValues(alpha: 0.4) : tokens.borderSubtle),
      ),
      child: Row(
        children: [
          Expanded(
            child: Column(
              mainAxisAlignment: MainAxisAlignment.spaceBetween,
              children: [
                for (var r = 0; r < 3; r++)
                  Row(
                    mainAxisAlignment: MainAxisAlignment.spaceBetween,
                    children: [
                      for (var c = 0; c < 3; c++)
                        Container(
                          width: 4,
                          height: 4,
                          decoration: BoxDecoration(
                            color: fg.withValues(alpha: 0.75),
                            borderRadius: BorderRadius.circular(1),
                          ),
                        ),
                    ],
                  ),
              ],
            ),
          ),
          const SizedBox(width: 4),
          Container(
            width: 12,
            height: 18,
            decoration: BoxDecoration(
              color: fg.withValues(alpha: 0.28),
              borderRadius: BorderRadius.circular(2),
              border: Border.all(color: fg.withValues(alpha: 0.6), width: 0.8),
            ),
          ),
        ],
      ),
    );
  }
}

class _AddMpcCard extends StatelessWidget {
  const _AddMpcCard({required this.onTap});

  final VoidCallback? onTap;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return InkWell(
      onTap: onTap,
      borderRadius: BorderRadius.circular(tokens.radiusLg),
      child: Container(
        width: 168,
        padding: EdgeInsets.all(tokens.spaceLg),
        decoration: BoxDecoration(
          color: tokens.surface1,
          borderRadius: BorderRadius.circular(tokens.radiusLg),
          border: Border.all(color: tokens.borderSubtle),
        ),
        child: Column(
          mainAxisAlignment: MainAxisAlignment.center,
          children: [
            Icon(Icons.add_circle_outline, size: 28, color: tokens.accent),
            SizedBox(height: tokens.spaceSm),
            Text('Add MPC', style: tokens.bodyStrong),
            SizedBox(height: tokens.spaceXs),
            Text(
              'Connect by IP',
              textAlign: TextAlign.center,
              style: tokens.caption,
            ),
          ],
        ),
      ),
    );
  }
}

class _SkinEditorToolCard extends StatelessWidget {
  const _SkinEditorToolCard({
    required this.skinCount,
    required this.onTap,
  });

  final int? skinCount;
  final VoidCallback onTap;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return InkWell(
      onTap: onTap,
      borderRadius: BorderRadius.circular(tokens.radiusLg),
      child: Container(
        padding: EdgeInsets.all(tokens.spaceLg),
        decoration: BoxDecoration(
          color: tokens.surface2,
          borderRadius: BorderRadius.circular(tokens.radiusLg),
          border: Border.all(color: tokens.borderSubtle),
        ),
        child: Row(
          children: [
            Container(
              width: 48,
              height: 48,
              decoration: BoxDecoration(
                color: tokens.accent.withValues(alpha: 0.14),
                borderRadius: BorderRadius.circular(tokens.radiusMd),
                border: Border.all(color: tokens.accent.withValues(alpha: 0.35)),
              ),
              child: Icon(Icons.palette_outlined, color: tokens.accent, size: 24),
            ),
            SizedBox(width: tokens.spaceLg),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Row(
                    children: [
                      Text('Skin Editor', style: tokens.title),
                      if (skinCount != null) ...[
                        SizedBox(width: tokens.spaceSm),
                        Container(
                          padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 2),
                          decoration: BoxDecoration(
                            color: tokens.surface3,
                            borderRadius: BorderRadius.circular(tokens.radiusPill),
                            border: Border.all(color: tokens.borderSubtle),
                          ),
                          child: Text('$skinCount skins', style: tokens.caption),
                        ),
                      ],
                    ],
                  ),
                  SizedBox(height: tokens.spaceXs),
                  Text(
                    'Open, edit, and preview MPC plugin skins, Q-Links, and artwork',
                    style: tokens.caption,
                  ),
                ],
              ),
            ),
            SizedBox(width: tokens.spaceMd),
            FilledButton.icon(
              onPressed: onTap,
              icon: const Icon(Icons.arrow_forward, size: 17),
              label: const Text('Open'),
            ),
          ],
        ),
      ),
    );
  }
}
