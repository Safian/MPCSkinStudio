// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:material_ui/material_ui.dart';

import 'remote_screen_client.dart';
import 'xl_remote_view.dart';

/// Asks for the address and password that the MPC shows when Remote Screen is switched on,
/// then opens the live view over it. No SSH is needed. The password is not stored.
Future<void> showRemoteScreen(BuildContext context, {String host = ''}) async {
  final target = await showDialog<(String, String)>(
    context: context,
    builder: (_) => _RemoteScreenDialog(host: host),
  );
  if (target == null || !context.mounted) return;
  final client = RemoteScreenClient(host: target.$1, password: target.$2);
  await Navigator.of(context).push(
    MaterialPageRoute<void>(
      builder: (_) => XlRemoteView(
        endpoint: '${target.$1}:$remoteScreenPort',
        frames: client.frames,
        onTap: client.tap,
        onDrag: client.drag,
        title: 'MPC Remote Screen',
        captureHint:
            'MPC Remote Screen unavailable. Check Preferences > Enhancements on the MPC.',
      ),
    ),
  );
}

class _RemoteScreenDialog extends StatefulWidget {
  const _RemoteScreenDialog({required this.host});
  final String host;

  @override
  State<_RemoteScreenDialog> createState() => _RemoteScreenDialogState();
}

class _RemoteScreenDialogState extends State<_RemoteScreenDialog> {
  late final _host = TextEditingController(text: widget.host);
  final _password = TextEditingController();

  @override
  void dispose() {
    _host.dispose();
    _password.dispose();
    super.dispose();
  }

  void _connect() {
    final host = _host.text.trim();
    if (host.isEmpty) return;
    Navigator.of(context).pop((host, _password.text.trim()));
  }

  @override
  Widget build(BuildContext context) => AlertDialog(
    title: const Text('MPC Remote Screen'),
    content: SizedBox(
      width: 380,
      child: Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          const Text(
            'On the MPC, open Preferences > Enhancements and switch on Enable Enhancements, '
            'then Remote Screen. Enter the address and password it shows. '
            'Graphics that plugins draw themselves are not part of this picture.',
          ),
          const SizedBox(height: 12),
          TextField(
            controller: _host,
            autocorrect: false,
            decoration: const InputDecoration(labelText: 'IP address'),
          ),
          TextField(
            controller: _password,
            obscureText: true,
            autocorrect: false,
            decoration: const InputDecoration(labelText: 'Password'),
            onSubmitted: (_) => _connect(),
          ),
        ],
      ),
    ),
    actions: [
      TextButton(onPressed: () => Navigator.of(context).pop(), child: const Text('Cancel')),
      FilledButton(onPressed: _connect, child: const Text('Connect')),
    ],
  );
}
