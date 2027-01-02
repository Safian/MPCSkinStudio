// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../core/bridge_types.dart';
import '../studio_theme.dart';
import '../widgets/studio_chrome.dart';
import 'lan_dialog.dart';
import 'lan_sessions.dart';
import 'mpc_device_assets.dart';
import 'saved_mpcs.dart';

typedef MpcDeviceEntry = ({
  String endpoint,
  String host,
  int port,
  String user,
  String displayTitle,
  String? name,
  String? model,
  bool connected,
});

Future<int> savedMpcCount() async => (await listSavedMpcs()).length;

Future<void> saveDiscoveredMpc({
  required String host,
  int port = 22,
  String user = 'root',
  String? model,
}) => saveMpcDevice(
  SavedMpcDevice(
    host: host,
    port: port,
    user: user,
    model: model,
  ),
);

Future<List<MpcDeviceEntry>> listMpcEntries() async {
  final devices = await listSavedMpcs();
  final openByEndpoint = <String, LanSession>{
    for (final session in sessions)
      if (!session.device.isClosed) session.address.endpoint: session,
  };
  return [
    for (final device in devices)
      () {
        final session = openByEndpoint[device.endpoint];
        final sessionModel = session?.model?.trim();
        final resolvedModel = (sessionModel != null && sessionModel.isNotEmpty)
            ? sessionModel
            : device.model;
        final displayTitle = (device.name != null && device.name!.trim().isNotEmpty)
            ? device.name!.trim()
            : ((resolvedModel != null && resolvedModel.trim().isNotEmpty)
                ? resolvedModel.trim()
                : device.displayTitle);
        return (
          endpoint: device.endpoint,
          host: device.host,
          port: device.port,
          user: device.user,
          displayTitle: displayTitle,
          name: device.name,
          model: resolvedModel,
          connected: session != null,
        );
      }(),
  ];
}

Future<void> deleteSavedMpcEntry(String endpoint) async {
  final normalized = endpoint.trim().toLowerCase();
  final matching = [
    for (final session in sessions)
      if (session.address.endpoint == normalized) session,
  ];
  for (final session in matching) {
    await disconnectMpc(session);
  }
  await removeSavedMpc(normalized);
}

Future<bool> connectMpcEntry(BuildContext context, MpcDeviceEntry entry) async {
  final device = SavedMpcDevice(
    host: entry.host,
    port: entry.port,
    user: entry.user,
    name: entry.name,
  );
  final session = await quickConnectSavedMpc(device);
  if (session != null) return true;
  // The login form then says why it is there.
  final saved = await hasSavedMpcLogin(device);
  if (!context.mounted) return false;
  await newFromMpcLan(
    context,
    startAdding: true,
    prefill: device.address,
    notice: saved
        ? 'Could not connect with the saved login. Check that the MPC is on and on this '
              'network, then enter its password again.'
        : 'There is no saved login for this MPC. Enter its password to connect.',
  );
  return sessions.any((s) => !s.device.isClosed && s.address.endpoint == entry.endpoint);
}

Future<bool> showEditMpcDialog(BuildContext context, MpcDeviceEntry entry) async =>
    await showDialog<bool>(
      context: context,
      barrierDismissible: false,
      builder: (_) => _EditMpcDialog(entry: entry),
    ) ??
    false;

Future<Json?> showMpcImportPicker(BuildContext context) => showDialog<Json>(
  context: context,
  barrierDismissible: false,
  builder: (_) => const _MpcPickerDialog(),
);

Future<bool> showAddMpcFlow(BuildContext context) async {
  final beforeCount = await savedMpcCount();
  final beforeSessions = Set<LanSession>.identity()..addAll(sessions);
  if (!context.mounted) return false;
  final imported = await newFromMpcLan(context, startAdding: true);
  final afterCount = await savedMpcCount();
  final connected = sessions.any((s) => !beforeSessions.contains(s));
  return imported != null || connected || afterCount > beforeCount;
}

class _MpcPickerDialog extends StatefulWidget {
  const _MpcPickerDialog();

  @override
  State<_MpcPickerDialog> createState() => _MpcPickerDialogState();
}

class _MpcPickerDialogState extends State<_MpcPickerDialog> {
  bool _loading = true;
  bool _busy = false;
  String? _connectingEndpoint;
  List<SavedMpcDevice> _devices = const [];

  @override
  void initState() {
    super.initState();
    lanConnections.addListener(_onConnectionsChanged);
    unawaited(_reload());
  }

  @override
  void dispose() {
    lanConnections.removeListener(_onConnectionsChanged);
    super.dispose();
  }

  void _onConnectionsChanged() {
    if (mounted) setState(() {});
  }

  Future<void> _reload() async {
    final devices = await listSavedMpcs();
    if (!mounted) return;
    setState(() {
      _devices = devices;
      _loading = false;
    });
  }

  Future<void> _selectDevice(SavedMpcDevice device) async {
    if (_busy) return;
    setState(() {
      _busy = true;
      _connectingEndpoint = device.endpoint;
    });
    LanSession? session;
    try {
      session = await quickConnectSavedMpc(device);
    } finally {
      if (mounted) {
        setState(() {
          _busy = false;
          _connectingEndpoint = null;
        });
      }
    }
    if (!mounted) return;
    final Json? imported = session != null
        ? await newFromMpcLan(context)
        : await newFromMpcLan(context, startAdding: true, prefill: device.address);
    if (!mounted) return;
    if (imported != null) {
      Navigator.pop(context, imported);
    } else {
      await _reload();
    }
  }

  Future<void> _addNewMpc() async {
    if (_busy) return;
    final imported = await newFromMpcLan(context, startAdding: true);
    if (!mounted) return;
    if (imported != null) {
      Navigator.pop(context, imported);
    } else {
      await _reload();
    }
  }

  Future<void> _editDevice(SavedMpcDevice device) async {
    if (_busy) return;
    final open = sessions.any((s) => !s.device.isClosed && s.address.endpoint == device.endpoint);
    final updated = await showEditMpcDialog(context, (
      endpoint: device.endpoint,
      host: device.host,
      port: device.port,
      user: device.user,
      displayTitle: device.displayTitle,
      name: device.name,
      model: device.model,
      connected: open,
    ));
    if (updated && mounted) await _reload();
  }

  Future<void> _deleteDevice(SavedMpcDevice device) async {
    if (_busy) return;
    setState(() => _busy = true);
    try {
      await removeSavedMpc(device.endpoint);
    } finally {
      if (mounted) setState(() => _busy = false);
    }
    await _reload();
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final openByEndpoint = <String, LanSession>{
      for (final session in sessions)
        if (!session.device.isClosed) session.address.endpoint: session,
    };

    return PopScope(
      canPop: !_busy,
      child: StudioModal(
        title: 'Import from MPC',
        titleIcon: Icons.router_outlined,
        width: 460,
        canClose: !_busy,
        footer: Row(
          mainAxisAlignment: MainAxisAlignment.end,
          children: [
            TextButton(
              onPressed: _busy ? null : () => Navigator.pop(context),
              child: const Text('Cancel'),
            ),
            SizedBox(width: tokens.spaceSm),
            FilledButton.icon(
              onPressed: _busy ? null : _addNewMpc,
              icon: const Icon(Icons.add, size: 18),
              label: const Text('Add new MPC'),
            ),
          ],
        ),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            if (_loading)
              const Padding(
                padding: EdgeInsets.symmetric(vertical: 32),
                child: Center(child: CircularProgressIndicator()),
              )
            else if (_devices.isEmpty)
              Container(
                padding: EdgeInsets.all(tokens.spaceLg),
                decoration: BoxDecoration(
                  color: tokens.surface2,
                  borderRadius: BorderRadius.circular(tokens.radiusMd),
                  border: Border.all(color: tokens.borderSubtle),
                ),
                child: Text(
                  'No saved MPC devices yet. Add an MPC on your local network to get started.',
                  style: tokens.body.copyWith(color: tokens.textSecondary),
                ),
              )
            else
              Flexible(
                child: ConstrainedBox(
                  constraints: const BoxConstraints(maxHeight: 360),
                  child: ListView.separated(
                    shrinkWrap: true,
                    itemCount: _devices.length,
                    separatorBuilder: (_, _) => SizedBox(height: tokens.spaceSm),
                    itemBuilder: (context, index) {
                      final device = _devices[index];
                      final openSession = openByEndpoint[device.endpoint];
                      final isConnected = openSession != null;
                      final sessionModel = openSession?.model?.trim();
                      final title = (sessionModel != null && sessionModel.isNotEmpty)
                          ? sessionModel
                          : device.displayTitle;
                      final connecting = _connectingEndpoint == device.endpoint;

                      return Material(
                        color: tokens.surface2,
                        borderRadius: BorderRadius.circular(tokens.radiusMd),
                        child: InkWell(
                          borderRadius: BorderRadius.circular(tokens.radiusMd),
                          onTap: _busy ? null : () => _selectDevice(device),
                          child: Container(
                            padding: EdgeInsets.symmetric(
                              horizontal: tokens.spaceMd,
                              vertical: 10,
                            ),
                            decoration: BoxDecoration(
                              borderRadius: BorderRadius.circular(tokens.radiusMd),
                              border: Border.all(
                                color: isConnected
                                    ? tokens.success.withValues(alpha: 0.45)
                                    : tokens.borderSubtle,
                              ),
                            ),
                            child: Row(
                              children: [
                                Container(
                                  width: 38,
                                  height: 38,
                                  decoration: BoxDecoration(
                                    color: (isConnected ? tokens.success : tokens.textSecondary)
                                        .withValues(alpha: 0.14),
                                    borderRadius: BorderRadius.circular(tokens.radiusSm),
                                  ),
                                  child: Icon(
                                    Icons.dns_rounded,
                                    size: 19,
                                    color: isConnected ? tokens.success : tokens.textSecondary,
                                  ),
                                ),
                                SizedBox(width: tokens.spaceMd),
                                Expanded(
                                  child: Column(
                                    crossAxisAlignment: CrossAxisAlignment.start,
                                    mainAxisSize: MainAxisSize.min,
                                    children: [
                                      Text(
                                        title,
                                        maxLines: 1,
                                        overflow: TextOverflow.ellipsis,
                                        style: tokens.bodyStrong,
                                      ),
                                      const SizedBox(height: 3),
                                      Row(
                                        children: [
                                          if (isConnected) ...[
                                            Container(
                                              width: 7,
                                              height: 7,
                                              decoration: BoxDecoration(
                                                color: tokens.success,
                                                shape: BoxShape.circle,
                                              ),
                                            ),
                                            const SizedBox(width: 5),
                                            Text(
                                              'Connected',
                                              style: tokens.caption.copyWith(
                                                color: tokens.success,
                                                fontWeight: FontWeight.w600,
                                              ),
                                            ),
                                          ] else
                                            Text(
                                              'Tap to connect',
                                              style: tokens.caption.copyWith(
                                                color: tokens.textMuted,
                                              ),
                                            ),
                                        ],
                                      ),
                                    ],
                                  ),
                                ),
                                if (connecting)
                                  const Padding(
                                    padding: EdgeInsets.symmetric(horizontal: 8),
                                    child: SizedBox(
                                      width: 18,
                                      height: 18,
                                      child: CircularProgressIndicator(strokeWidth: 2),
                                    ),
                                  )
                                else ...[
                                  IconButton(
                                    tooltip: 'Edit saved MPC',
                                    visualDensity: VisualDensity.compact,
                                    constraints: const BoxConstraints.tightFor(width: 34, height: 34),
                                    icon: Icon(
                                      Icons.edit_outlined,
                                      size: 18,
                                      color: tokens.textSecondary,
                                    ),
                                    onPressed: _busy ? null : () => _editDevice(device),
                                  ),
                                  IconButton(
                                    tooltip: 'Remove saved MPC',
                                    visualDensity: VisualDensity.compact,
                                    constraints: const BoxConstraints.tightFor(width: 34, height: 34),
                                    icon: Icon(
                                      Icons.delete_outline,
                                      size: 18,
                                      color: tokens.textSecondary,
                                    ),
                                    onPressed: _busy ? null : () => _deleteDevice(device),
                                  ),
                                ],
                              ],
                            ),
                          ),
                        ),
                      );
                    },
                  ),
                ),
              ),
            if (_busy)
              const Padding(
                padding: EdgeInsets.only(top: 12),
                child: LinearProgressIndicator(),
              ),
          ],
        ),
      ),
    );
  }
}

class _EditMpcDialog extends StatefulWidget {
  const _EditMpcDialog({required this.entry});
  final MpcDeviceEntry entry;

  @override
  State<_EditMpcDialog> createState() => _EditMpcDialogState();
}

class _EditMpcDialogState extends State<_EditMpcDialog> {
  late final _nameController = TextEditingController(text: widget.entry.name ?? '');
  late final _hostController = TextEditingController(text: widget.entry.host);
  late final _portController = TextEditingController(text: '${widget.entry.port}');
  late final _userController = TextEditingController(text: widget.entry.user);
  late String? _model = knownMpcModels.contains(widget.entry.model) ? widget.entry.model : null;
  bool _saving = false;
  String? _error;

  @override
  void dispose() {
    _nameController.dispose();
    _hostController.dispose();
    _portController.dispose();
    _userController.dispose();
    super.dispose();
  }

  Future<void> _save() async {
    if (_saving) return;
    final host = _hostController.text.trim();
    final port = int.tryParse(_portController.text.trim());
    final user = _userController.text.trim();
    if (host.isEmpty) {
      setState(() => _error = 'Enter a host or IP address.');
      return;
    }
    if (port == null || port < 1 || port > 65535) {
      setState(() => _error = 'Enter a valid SSH port (1–65535).');
      return;
    }
    if (user.isEmpty) {
      setState(() => _error = 'Enter an SSH username.');
      return;
    }
    setState(() {
      _saving = true;
      _error = null;
    });
    try {
      await replaceSavedMpc(
        widget.entry.endpoint,
        SavedMpcDevice(
          host: host,
          port: port,
          user: user,
          name: _nameController.text.trim().isEmpty ? null : _nameController.text.trim(),
          model: _model ?? widget.entry.model,
        ),
      );
      if (mounted) Navigator.pop(context, true);
    } catch (e) {
      if (mounted) {
        setState(() {
          _saving = false;
          _error = e.toString();
        });
      }
    }
  }

  @override
  Widget build(BuildContext context) {
    return StudioModal(
      title: 'Edit MPC device',
      titleIcon: Icons.router_outlined,
      width: 420,
      canClose: !_saving,
      footer: Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          TextButton(
            onPressed: _saving ? null : () => Navigator.pop(context, false),
            child: const Text('Cancel'),
          ),
          const SizedBox(width: 8),
          FilledButton(onPressed: _saving ? null : _save, child: const Text('Save')),
        ],
      ),
      child: SingleChildScrollView(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            TextField(
              controller: _nameController,
              enabled: !_saving,
              decoration: const InputDecoration(
                labelText: 'Display name (optional)',
                hintText: 'Leave blank to use hardware model',
              ),
            ),
            const SizedBox(height: 10),
            DropdownButtonFormField<String?>(
              initialValue: _model,
              decoration: const InputDecoration(labelText: 'Hardware model (optional)'),
              items: [
                const DropdownMenuItem<String?>(value: null, child: Text('Auto-detect')),
                for (final m in knownMpcModels) DropdownMenuItem<String?>(value: m, child: Text(m)),
              ],
              onChanged: _saving ? null : (v) => setState(() => _model = v),
            ),
            const SizedBox(height: 10),
            TextField(
              controller: _hostController,
              enabled: !_saving,
              autocorrect: false,
              decoration: const InputDecoration(labelText: 'Host / IP'),
            ),
            const SizedBox(height: 10),
            TextField(
              controller: _portController,
              enabled: !_saving,
              keyboardType: TextInputType.number,
              decoration: const InputDecoration(labelText: 'SSH port'),
            ),
            const SizedBox(height: 10),
            TextField(
              controller: _userController,
              enabled: !_saving,
              autocorrect: false,
              decoration: const InputDecoration(labelText: 'Username'),
            ),
            if (_error != null)
              Padding(
                padding: const EdgeInsets.only(top: 10),
                child: Text(_error!, style: TextStyle(color: Theme.of(context).colorScheme.error)),
              ),
          ],
        ),
      ),
    );
  }
}
