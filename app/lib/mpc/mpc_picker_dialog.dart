// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../core/bridge_types.dart';
import '../widgets/studio_chrome.dart';
import 'lan_dialog.dart';
import 'lan_sessions.dart';
import 'saved_mpcs.dart';

typedef MpcDeviceEntry = ({
  String endpoint,
  String host,
  int port,
  String user,
  String displayTitle,
  String? name,
  bool connected,
});

Future<int> savedMpcCount() async => (await listSavedMpcs()).length;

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
        final displayTitle = (sessionModel != null && sessionModel.isNotEmpty)
            ? sessionModel
            : device.displayTitle;
        return (
          endpoint: device.endpoint,
          host: device.host,
          port: device.port,
          user: device.user,
          displayTitle: displayTitle,
          name: device.name,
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
  if (!context.mounted) return false;
  await newFromMpcLan(context, startAdding: true, prefill: device.address);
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
    final openByEndpoint = <String, LanSession>{
      for (final session in sessions)
        if (!session.device.isClosed) session.address.endpoint: session,
    };

    return PopScope(
      canPop: !_busy,
      child: AlertDialog(
        title: const Text('Import from MPC'),
        content: SizedBox(
          width: 440,
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              if (_loading)
                const Padding(
                  padding: EdgeInsets.symmetric(vertical: 24),
                  child: Center(child: CircularProgressIndicator()),
                )
              else if (_devices.isEmpty)
                Padding(
                  padding: const EdgeInsets.symmetric(vertical: 12),
                  child: Text(
                    'No saved MPC devices yet. Add an MPC on your local network to get started.',
                    style: Theme.of(context).textTheme.bodyMedium,
                  ),
                )
              else
                ConstrainedBox(
                  constraints: const BoxConstraints(maxHeight: 320),
                  child: ListView.separated(
                    shrinkWrap: true,
                    itemCount: _devices.length,
                    separatorBuilder: (_, _) => const Divider(height: 1),
                    itemBuilder: (context, index) {
                      final device = _devices[index];
                      final openSession = openByEndpoint[device.endpoint];
                      final isConnected = openSession != null;
                      final sessionModel = openSession?.model?.trim();
                      final title = (sessionModel != null && sessionModel.isNotEmpty)
                          ? sessionModel
                          : device.displayTitle;
                      final connecting = _connectingEndpoint == device.endpoint;

                      return ListTile(
                        enabled: !_busy,
                        onTap: _busy ? null : () => _selectDevice(device),
                        leading: Icon(
                          isConnected ? Icons.dns : Icons.dns_outlined,
                          color: isConnected ? Colors.green : null,
                        ),
                        title: Row(
                          children: [
                            Expanded(child: Text(title, overflow: TextOverflow.ellipsis)),
                            if (isConnected) ...[
                              const SizedBox(width: 8),
                              Container(
                                padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 2),
                                decoration: BoxDecoration(
                                  color: Colors.green.withValues(alpha: 0.15),
                                  borderRadius: BorderRadius.circular(12),
                                  border: Border.all(color: Colors.green),
                                ),
                                child: const Row(
                                  mainAxisSize: MainAxisSize.min,
                                  children: [
                                    Icon(Icons.circle, size: 8, color: Colors.green),
                                    SizedBox(width: 4),
                                    Text(
                                      'Connected',
                                      style: TextStyle(
                                        fontSize: 11,
                                        color: Colors.green,
                                        fontWeight: FontWeight.w600,
                                      ),
                                    ),
                                  ],
                                ),
                              ),
                            ],
                          ],
                        ),
                        subtitle: Text(
                          '${device.user}@${device.host}:${device.port}',
                          overflow: TextOverflow.ellipsis,
                        ),
                        trailing: connecting
                            ? const SizedBox(
                                width: 20,
                                height: 20,
                                child: CircularProgressIndicator(strokeWidth: 2),
                              )
                            : Row(
                                mainAxisSize: MainAxisSize.min,
                                children: [
                                  IconButton(
                                    tooltip: 'Edit saved MPC',
                                    icon: const Icon(Icons.edit_outlined, size: 19),
                                    onPressed: _busy ? null : () => _editDevice(device),
                                  ),
                                  IconButton(
                                    tooltip: 'Remove saved MPC',
                                    icon: const Icon(Icons.delete_outline, size: 19),
                                    onPressed: _busy ? null : () => _deleteDevice(device),
                                  ),
                                ],
                              ),
                      );
                    },
                  ),
                ),
              const SizedBox(height: 12),
              FilledButton(
                onPressed: _busy ? null : _addNewMpc,
                child: const Text('+ Add new MPC'),
              ),
              if (_busy)
                const Padding(padding: EdgeInsets.only(top: 12), child: LinearProgressIndicator()),
            ],
          ),
        ),
        actions: [
          TextButton(
            onPressed: _busy ? null : () => Navigator.pop(context),
            child: const Text('Cancel'),
          ),
        ],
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
              decoration: const InputDecoration(labelText: 'Display name (optional)'),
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
