// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../core/studio_log.dart';
import 'lan_sessions.dart' show mpcSecureStorage;
import 'remote_overlay.dart';
import 'remote_screen_client.dart';
import '../widgets/page_header.dart';
import 'remote_screen_settings.dart';
import 'shared_screen.dart';
import 'xl_remote_view.dart';
import 'xl_screen.dart';

const _howToSwitchOn =
    'On the MPC (OS 3.10.1 or later) open Preferences > Enhancements and switch on '
    'Enable Enhancements, then Remote Screen.';

/// Asks for the address that the MPC shows, then opens [RemoteScreenPage]. No SSH is needed.
Future<void> showRemoteScreen(BuildContext context) async {
  final host = await showDialog<String>(context: context, builder: (_) => const _AddressDialog());
  if (host == null || !context.mounted) return;
  await Navigator.of(context)
      .push(MaterialPageRoute<void>(builder: (_) => RemoteScreenPage(host: host)));
}

/// The MPC's own screen sharing. With [settings] (a saved SSH connection) the password comes
/// from the MPC itself; otherwise it is asked for once and kept in the secure storage.
/// [fallback] builds another view of the same MPC and gets the way back to this one.
class RemoteScreenPage extends StatefulWidget {
  const RemoteScreenPage({
    super.key,
    required this.host,
    this.deviceName,
    this.headerActions = const [],
    this.settings,
    this.overlay,
    this.pluginTap,
    this.pluginDrag,
    this.fallback,
    this.hardware,
    this.switchOn,
    this.shared,
  });

  /// The connection that outlives this page; without it the page has its own.
  final SharedScreen Function(String password)? shared;

  /// Switches Remote Screen on at the MPC, which restarts the MPC app.
  final Future<void> Function()? switchOn;

  /// The MPC's buttons, pads and knobs.
  final HardwareBuilder? hardware;

  final String host;
  final String? deviceName;
  final List<Widget> headerActions;
  final Future<RemoteScreenSettings> Function()? settings;
  final Widget Function(XlViewAction back, Widget? notice)? fallback;

  /// The plugin graphics, which the MPC leaves out of its screen sharing.
  final Stream<RemoteOverlay?> Function()? overlay;

  /// Touch as the MPC's touchscreen. Plugins read the touchscreen itself, which the screen
  /// sharing's touch does not pass through, so these are used while plugin graphics show.
  final Future<void> Function(int x, int y)? pluginTap;
  final Future<void> Function(int x1, int y1, int x2, int y2)? pluginDrag;

  @override
  State<RemoteScreenPage> createState() => _RemoteScreenPageState();
}

class _RemoteScreenPageState extends State<RemoteScreenPage> {
  final _password = TextEditingController();
  SharedScreen? _screen;
  var _loading = true;
  var _switchedOff = false;
  var _fromMpc = false;
  var _useFallback = false;
  var _pluginShown = false;
  var _switchingOn = false;
  var _asked = false;
  Object? _switchError;

  String get _key => 'studio.mpc-remote-screen.${widget.host.toLowerCase()}';

  @override
  void initState() {
    super.initState();
    unawaited(_load());
  }

  SharedScreen _open(String password) =>
      widget.shared?.call(password) ??
      SharedScreen(RemoteScreenClient(host: widget.host, password: password));

  /// A connection of the page's own ends with it; a shared one stays for the next view.
  void _forget() {
    if (widget.shared == null) _screen?.close();
    _screen = null;
  }

  @override
  void dispose() {
    _forget();
    _password.dispose();
    super.dispose();
  }

  Future<void> _load() async {
    setState(() {
      _loading = true;
      _switchedOff = false;
      _fromMpc = false;
      _forget();
    });
    String? password;
    try {
      final settings = await widget.settings?.call();
      if (settings != null && settings.known) {
        if (!settings.on) {
          if (mounted) {
            setState(() {
              _loading = false;
              _switchedOff = true;
              // The SSH picture right away, where there is one.
              _useFallback = widget.fallback != null;
            });
          }
          // Asked once by itself; the button over the picture stays for later.
          if (mounted && !_asked && widget.switchOn != null) {
            _asked = true;
            WidgetsBinding.instance.addPostFrameCallback((_) {
              if (mounted) unawaited(_switchOn());
            });
          }
          return;
        }
        _fromMpc = true;
        password = settings.password;
      }
    } catch (error) {
      StudioLog.warn('remote', 'Remote Screen settings could not be read: $error');
    }
    if (password == null) {
      try {
        password = await mpcSecureStorage.read(key: _key);
      } catch (error) {
        StudioLog.warn('remote', 'Saved Remote Screen password could not be read: $error');
      }
    }
    if (!mounted) return;
    setState(() {
      _loading = false;
      if (password != null) _screen = _open(password);
    });
  }

  void _connect() {
    setState(() {
      _screen = _open(_password.text);
    });
  }

  /// Keeps a typed password only once it has brought a picture.
  Stream<XlScreen> _frames(SharedScreen screen) async* {
    final client = screen.client;
    var saved = _fromMpc;
    await for (final frame in screen.frames()) {
      if (!saved) {
        saved = true;
        unawaited(
          mpcSecureStorage
              .write(key: _key, value: client.password)
              .catchError(
                (Object error) =>
                    StudioLog.warn('remote', 'Remote Screen password could not be saved: $error'),
              ),
        );
      }
      yield frame;
    }
  }

  /// [plugin] while a plugin draws on the screen, otherwise, or if that fails, [shared].
  Future<void> _touch(Future<void> Function()? plugin, Future<void> Function() shared) async {
    if (_pluginShown && plugin != null) {
      try {
        return await plugin();
      } catch (error) {
        StudioLog.warn('remote', 'Plugin touch failed: $error');
      }
    }
    await shared();
  }

  Future<void> _switchOn() async {
    final agreed = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: const Text('Switch Remote Screen on?'),
        content: const Text(
          'The MPC app restarts and an unsaved project is lost. Save your project on the MPC first.',
        ),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context, false), child: const Text('Cancel')),
          FilledButton(onPressed: () => Navigator.pop(context, true), child: const Text('Restart')),
        ],
      ),
    );
    if (agreed != true || !mounted) return;
    setState(() {
      _switchingOn = true;
      _switchError = null;
    });
    try {
      await widget.switchOn!();
      if (!mounted) return;
      setState(() => _useFallback = false);
      await _load();
    } catch (error) {
      StudioLog.error('remote', 'Remote Screen could not be switched on', error: error);
      if (mounted) setState(() => _switchError = error);
    } finally {
      if (mounted) setState(() => _switchingOn = false);
    }
  }

  /// Said over the SSH picture while Remote Screen is off.
  Widget _offNotice(BuildContext context) => Padding(
    padding: const EdgeInsets.fromLTRB(16, 8, 16, 0),
    child: Wrap(
      spacing: 12,
      runSpacing: 4,
      alignment: WrapAlignment.center,
      crossAxisAlignment: WrapCrossAlignment.center,
      children: [
        Text(
          _switchError != null
              ? 'Remote Screen could not be switched on: $_switchError'
              : 'Remote Screen is off on this MPC, so this slower picture comes over SSH.',
          style: Theme.of(context).textTheme.bodySmall,
        ),
        if (widget.switchOn != null)
          TextButton(
            onPressed: _switchingOn ? null : () => unawaited(_switchOn()),
            child: Text(_switchingOn ? 'Restarting the MPC app…' : 'Switch it on'),
          ),
      ],
    ),
  );

  void _newPassword() {
    unawaited(mpcSecureStorage.delete(key: _key).catchError((Object _) {}));
    _password.clear();
    _screen?.close();
    setState(() => _screen = null);
  }

  @override
  Widget build(BuildContext context) {
    final fallback = widget.fallback;
    if (_useFallback && fallback != null) {
      return fallback(
        XlViewAction(
          icon: Icons.monitor_outlined,
          label: 'Use MPC Remote Screen',
          onPressed: () {
            setState(() => _useFallback = false);
            unawaited(_load());
          },
        ),
        _switchedOff ? _offNotice(context) : null,
      );
    }
    final other = fallback == null
        ? null
        : XlViewAction(
            icon: Icons.terminal,
            label: 'SSH capture',
            onPressed: () => setState(() => _useFallback = true),
          );
    if (_loading) return _page(context, const Center(child: CircularProgressIndicator()));
    if (_switchedOff) {
      return _message(context, 'Remote Screen is off on this MPC. $_howToSwitchOn', [
        FilledButton(onPressed: () => unawaited(_load()), child: const Text('Retry')),
        if (other != null) TextButton(onPressed: other.onPressed, child: Text(other.label)),
      ]);
    }
    final screen = _screen;
    if (screen == null) {
      return _message(context, '$_howToSwitchOn Enter the password that the MPC shows.', [
        TextField(
          controller: _password,
          obscureText: true,
          autocorrect: false,
          decoration: const InputDecoration(labelText: 'Remote Screen password'),
          onSubmitted: (_) => _connect(),
        ),
        const SizedBox(height: 16),
        FilledButton(onPressed: _connect, child: const Text('Connect')),
        if (other != null) TextButton(onPressed: other.onPressed, child: Text(other.label)),
      ]);
    }
    return XlRemoteView(
      key: ObjectKey(screen),
      endpoint: '${widget.host}:$remoteScreenPort',
      frames: () {
        final overlay = widget.overlay;
        _pluginShown = false;
        return overlay == null
            ? _frames(screen)
            : withOverlay(_frames(screen), overlay, onShown: (shown) => _pluginShown = shown);
      },
      onTap: (x, y) {
        final tap = widget.pluginTap;
        return _touch(tap == null ? null : () => tap(x, y), () => screen.client.tap(x, y));
      },
      onDrag: (x1, y1, x2, y2) {
        final drag = widget.pluginDrag;
        return _touch(
          drag == null ? null : () => drag(x1, y1, x2, y2),
          () => screen.client.drag(x1, y1, x2, y2),
        );
      },
      deviceName: widget.deviceName,
      headerActions: widget.headerActions,
      hardware: widget.hardware,
      connection: 'Remote Screen',
      captureHint: 'MPC Remote Screen unavailable. $_howToSwitchOn',
      actions: [
        if (!_fromMpc)
          XlViewAction(icon: Icons.key, label: 'Change password', onPressed: _newPassword),
        ?other,
      ],
    );
  }

  /// The page before there is a picture, under the same header.
  Widget _page(BuildContext context, Widget body) => Scaffold(
    body: SafeArea(
      child: Column(
        children: [
          PageHeader(
            title: 'Screen',
            // A phone has room for the title only; the device picker names the MPC.
            chip: MediaQuery.sizeOf(context).width < 720 ? null : widget.deviceName,
            actions: [
              if (Navigator.of(context).canPop()) const BackButton(),
              ...widget.headerActions,
            ],
          ),
          Expanded(child: body),
        ],
      ),
    ),
  );

  Widget _message(BuildContext context, String text, List<Widget> controls) => _page(
    context,
    Center(
      child: SingleChildScrollView(
        padding: const EdgeInsets.all(24),
        child: ConstrainedBox(
          constraints: const BoxConstraints(maxWidth: 420),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              Text(text, textAlign: TextAlign.center),
              const SizedBox(height: 8),
              Text(widget.host, style: Theme.of(context).textTheme.bodySmall),
              const SizedBox(height: 12),
              ...controls,
            ],
          ),
        ),
      ),
    ),
  );
}

class _AddressDialog extends StatefulWidget {
  const _AddressDialog();

  @override
  State<_AddressDialog> createState() => _AddressDialogState();
}

class _AddressDialogState extends State<_AddressDialog> {
  final _host = TextEditingController();

  @override
  void dispose() {
    _host.dispose();
    super.dispose();
  }

  void _done() {
    final host = _host.text.trim();
    if (host.isNotEmpty) Navigator.of(context).pop(host);
  }

  @override
  Widget build(BuildContext context) => AlertDialog(
    title: const Text('MPC Remote Screen'),
    content: SizedBox(
      width: 380,
      child: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          const Text('$_howToSwitchOn Enter the IP address it shows.'),
          const SizedBox(height: 12),
          TextField(
            controller: _host,
            autocorrect: false,
            decoration: const InputDecoration(labelText: 'IP address'),
            onSubmitted: (_) => _done(),
          ),
        ],
      ),
    ),
    actions: [
      TextButton(onPressed: () => Navigator.of(context).pop(), child: const Text('Cancel')),
      FilledButton(onPressed: _done, child: const Text('Continue')),
    ],
  );
}
