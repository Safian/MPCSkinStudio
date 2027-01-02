// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';
import 'dart:math' show Random;

import '../core/parameter_catalogue.dart';

import 'dart:convert';
import 'dart:typed_data';

import 'package:archive/archive.dart';
import 'package:crypto/crypto.dart' show sha256;
import 'package:dartssh2/dartssh2.dart';
import 'package:flutter/foundation.dart' show listEquals, visibleForTesting;
import 'package:path/path.dart' as p;

import '../core/lossless_json.dart';
import '../core/plugin_export_layout.dart';
import '../core/studio_log.dart';
import '../image_candidate.dart';
import 'mpc_screen_capture.dart';
import 'remote_overlay.dart';
import 'xl_frames.dart';
import 'xl_plan.dart' show digest, protectedArt, visualContract;
import 'xl_screen.dart';

const _maxBytes = 72 * 1024 * 1024;
const _maxFiles = 4096;
final _part = RegExp(r'^[A-Za-z0-9_][A-Za-z0-9 _(),+.-]{0,117}$');
bool _validPart(String part) => _part.hasMatch(part) && !part.contains('..');
bool _validResource(String name) => name.length <= 230 && name.split('/').every(_validPart);
String _quote(String text) => "'${text.replaceAll("'", "'\"'\"'")}'";

class MpcLanTarget {
  const MpcLanTarget(this.path, this.previewSupported);
  final String path;
  final bool previewSupported;
  String get folder => p.posix.dirname(path);
  String get label => p.posix.basename(folder);
  String get layout => p.posix.basename(path);
}

/// Closing an SSH session only closes the remote command's input, so a command that does not read
/// it would run on to its end. This ends [command] when the input closes.
@visibleForTesting
String endOnHangUp(String command) =>
    'exec 3<&0; $command & c=\$!; (cat <&3 >/dev/null; kill \$c) >/dev/null 2>&1 & w=\$!; '
    'wait \$c; s=\$?; kill \$w 2>/dev/null; exit \$s';

class MpcLanDevice {
  MpcLanDevice._(this._client, this.peer);
  final SSHClient _client;
  final String peer;

  /// Encrypted TCP is available on native Flutter targets. The caller must
  /// either compare a pinned fingerprint or explicitly approve a new one.
  static Future<MpcLanDevice> connect({
    required String host,
    required int port,
    required String user,
    required String password,
    String? privateKey,
    required FutureOr<bool> Function(String key) trust,
  }) async {
    if (!RegExp(r'^[A-Za-z0-9][A-Za-z0-9.-]{0,252}$').hasMatch(host) ||
        port < 1 ||
        port > 65535 ||
        !RegExp(r'^[A-Za-z0-9_][A-Za-z0-9_-]{0,47}$').hasMatch(user)) {
      throw const CoreError('Enter an MPC hostname or IPv4 address, port and username.');
    }
    List<SSHKeyPair>? identities;
    if (privateKey != null) {
      try {
        identities = SSHKeyPair.fromPem(privateKey, password.isEmpty ? null : password);
      } catch (_) {
        throw const CoreError(
          'Could not read the SSH private key. Check its format and passphrase.',
        );
      }
    }
    final watch = Stopwatch()..start();
    final socket = await SSHSocket.connect(host, port, timeout: const Duration(seconds: 8));
    final client = SSHClient(
      socket,
      username: user,
      identities: identities,
      onPasswordRequest: () => password,
      onUserInfoRequest: (request) {
        final prompts = request.prompts;
        if (prompts.length == 1 &&
            !prompts.single.echo &&
            RegExp(
              r'^password:?$',
              caseSensitive: false,
            ).hasMatch(prompts.single.promptText.trim())) {
          return [password];
        }
        return null;
      },
      onVerifyHostKey: (type, key) {
        final fingerprint = base64.encode(sha256.convert(key).bytes).replaceAll('=', '');
        return trust('$type SHA256:$fingerprint');
      },
    );
    try {
      await client.authenticated.timeout(const Duration(minutes: 2));
      StudioLog.info('ssh', 'Connected to $host:$port', durationMs: watch.elapsedMilliseconds);
      return MpcLanDevice._(client, '$host:$port');
    } catch (error) {
      StudioLog.error(
        'ssh',
        'Connect failed ($host:$port)',
        error: error,
        durationMs: watch.elapsedMilliseconds,
      );
      client.close();
      rethrow;
    }
  }

  Future<void> get done => _client.done;
  bool get isClosed => _client.isClosed;
  void close() {
    _resetTouchShell();
    _client.close();
  }

  SSHSession? _touchShell;
  StreamSubscription<Uint8List>? _touchStdoutSub;
  Completer<void>? _touchAck;
  String? _touchExpectedToken;
  String _touchStdoutBuf = '';
  int _touchSeq = 0;
  int _touchInFlight = 0;
  Future<void> _touchChain = Future<void>.value();

  bool get isTouchBusy => _touchInFlight > 0;

  void _resetTouchShell([Object? error]) {
    final ack = _touchAck;
    _touchAck = null;
    _touchExpectedToken = null;
    if (ack != null && !ack.isCompleted) {
      if (error != null) {
        ack.completeError(error);
      } else {
        ack.completeError(const CoreError('SSH touch session closed.'));
      }
    }
    unawaited(_touchStdoutSub?.cancel());
    _touchStdoutSub = null;
    _touchShell?.close();
    _touchShell = null;
    _touchStdoutBuf = '';
  }

  Future<void> _sendFastTouch(String command) {
    final run = _touchChain.then((_) => _sendFastTouchSerial(command));
    _touchChain = run.catchError((Object _) {});
    return run;
  }

  Future<void> _sendFastTouchSerial(String command) async {
    if (_client.isClosed) return;
    _touchInFlight++;
    final totalWatch = Stopwatch()..start();
    try {
      var shell = _touchShell;
      if (shell == null) {
        final openWatch = Stopwatch()..start();
        shell = await _client.execute('/bin/sh').timeout(const Duration(seconds: 6));
        _touchShell = shell;
        _touchStdoutBuf = '';
        _touchStdoutSub = shell.stdout.listen(
          (chunk) {
            _touchStdoutBuf += utf8.decode(chunk, allowMalformed: true);
            final expected = _touchExpectedToken;
            if (expected != null && _touchStdoutBuf.contains(expected)) {
              _touchStdoutBuf = '';
              final ack = _touchAck;
              _touchAck = null;
              _touchExpectedToken = null;
              if (ack != null && !ack.isCompleted) ack.complete();
            } else if (_touchStdoutBuf.length > 4096) {
              _touchStdoutBuf = _touchStdoutBuf.substring(_touchStdoutBuf.length - 512);
            }
          },
          onDone: () => _resetTouchShell(const CoreError('SSH touch shell closed.')),
          onError: (Object error) => _resetTouchShell(error),
        );
        unawaited(shell.stderr.drain<void>());
        StudioLog.info(
          'ssh',
          'Opened persistent touch shell',
          durationMs: openWatch.elapsedMilliseconds,
        );
      }
      final token = '__OK_${++_touchSeq}__';
      final ack = Completer<void>();
      _touchExpectedToken = '$token\n';
      _touchAck = ack;
      shell.stdin.add(Uint8List.fromList(utf8.encode('$command; echo $token\n')));
      try {
        await ack.future.timeout(const Duration(seconds: 3));
        if (totalWatch.elapsedMilliseconds >= 250) {
          StudioLog.warn('ssh', 'Slow touch: $command', durationMs: totalWatch.elapsedMilliseconds);
        }
      } catch (error) {
        StudioLog.error(
          'ssh',
          'Touch failed: $command',
          error: error,
          durationMs: totalWatch.elapsedMilliseconds,
        );
        _resetTouchShell(error);
        rethrow;
      }
    } finally {
      _touchInFlight--;
    }
  }

  static final _validAlsaPort = RegExp(r'^[A-Za-z0-9:_,.-]{1,48}$');
  static final _validRawMidiDev = RegExp(r'^/dev/snd/midiC\d+D\d+$');

  bool xlCutoffReady = false;
  String? remoteTouchBinary;
  String? detectedModel;
  String? midiOutputTransport;
  String? midiOutputPort;
  String? customMidiPort;

  bool get hasMidiOutput =>
      (customMidiPort != null && customMidiPort!.trim().isNotEmpty) || midiOutputPort != null;

  String? get midiOutputLabel {
    final custom = customMidiPort?.trim();
    if (custom != null && custom.isNotEmpty) return custom;
    if (midiOutputPort == null) return null;
    return midiOutputTransport == 'amidi' ? 'amidi $midiOutputPort' : midiOutputPort;
  }

  /// Primary and overlay DRM plane IDs: MPC XL (arm64) uses 34/46,
  /// MPC Key 61 (armv7) uses 33/38.
  (int, int) get displayPlanes {
    final model = detectedModel?.toLowerCase() ?? '';
    if (model.contains('key 61') || remoteTouchBinary == '/tmp/mtouch') {
      return (33, 38);
    }
    return (34, 46);
  }

  Future<String?> detectTouchBinary() async {
    final watch = Stopwatch()..start();
    try {
      final raw = utf8
          .decode(
            await _run(
              'if test -x /tmp/xtouch; then echo /tmp/xtouch; elif test -x /tmp/mtouch; then echo /tmp/mtouch; fi',
              limit: 64,
              operationTimeout: const Duration(seconds: 4),
            ),
            allowMalformed: true,
          )
          .trim();
      final result = raw == '/tmp/xtouch' || raw == '/tmp/mtouch' ? raw : null;
      StudioLog.info(
        'ssh',
        'detectTouchBinary -> ${result ?? 'none'}',
        durationMs: watch.elapsedMilliseconds,
      );
      return result;
    } catch (error) {
      StudioLog.warn(
        'ssh',
        'detectTouchBinary failed: $error',
        durationMs: watch.elapsedMilliseconds,
      );
      return null;
    }
  }

  Future<String?> detectMidiOutput() async {
    final watch = Stopwatch()..start();
    try {
      final raw = utf8
          .decode(
            await _run(
              r'''
if command -v amidi >/dev/null 2>&1; then
  amidi -l 2>/dev/null | awk 'NR>1 && ($1 ~ /O/ || $1 ~ /IO/) {print "amidi|" $2; exit}'
fi
for d in /dev/snd/midiC*D*; do
  if [ -w "$d" ]; then printf 'rawmidi|%s\n' "$d"; break; fi
done
''',
              limit: 4096,
              operationTimeout: const Duration(seconds: 4),
            ),
            allowMalformed: true,
          )
          .trim();
      String? transport;
      String? port;
      for (final line in const LineSplitter().convert(raw)) {
        final idx = line.indexOf('|');
        if (idx <= 0) continue;
        final kind = line.substring(0, idx).trim();
        final candidate = line.substring(idx + 1).trim();
        if (kind == 'amidi' && _validAlsaPort.hasMatch(candidate)) {
          transport = 'amidi';
          port = candidate;
          break;
        }
        if (kind == 'rawmidi' && _validRawMidiDev.hasMatch(candidate)) {
          transport = 'rawmidi';
          port = candidate;
          break;
        }
      }
      midiOutputTransport = transport;
      midiOutputPort = port;
      StudioLog.info(
        'ssh',
        'detectMidiOutput -> ${midiOutputLabel ?? 'none'}',
        durationMs: watch.elapsedMilliseconds,
      );
      return midiOutputLabel;
    } catch (error) {
      StudioLog.warn(
        'ssh',
        'detectMidiOutput failed: $error',
        durationMs: watch.elapsedMilliseconds,
      );
      return null;
    }
  }

  Future<void> sendMidiCc(int channel, int cc, int value) async {
    final ch = channel.clamp(1, 16);
    final c = cc.clamp(0, 127);
    final v = value.clamp(0, 127);
    final b0 = (0xB0 | ((ch - 1) & 0x0F)).toRadixString(16).toUpperCase().padLeft(2, '0');
    final b1 = c.toRadixString(16).toUpperCase().padLeft(2, '0');
    final b2 = v.toRadixString(16).toUpperCase().padLeft(2, '0');

    final custom = customMidiPort?.trim();
    String cmd;
    if (custom != null && custom.isNotEmpty) {
      if (_validRawMidiDev.hasMatch(custom)) {
        cmd = "printf '\\\\x$b0\\\\x$b1\\\\x$b2' > ${_quote(custom)}";
      } else if (_validAlsaPort.hasMatch(custom)) {
        cmd = "amidi -p ${_quote(custom)} -S '$b0 $b1 $b2'";
      } else {
        throw const CoreError('Invalid custom MIDI port format.');
      }
    } else {
      if (midiOutputPort == null) {
        await detectMidiOutput();
      }
      final port = midiOutputPort;
      if (port == null) {
        throw const CoreError('No ALSA MIDI output port found on the MPC.');
      }
      if (midiOutputTransport == 'rawmidi') {
        cmd = "printf '\\\\x$b0\\\\x$b1\\\\x$b2' > ${_quote(port)}";
      } else {
        cmd = "amidi -p ${_quote(port)} -S '$b0 $b1 $b2'";
      }
    }
    await _sendFastTouch(cmd);
  }

  Future<void> remoteTap(int x, int y, {int holdMs = 30}) async {
    final bin = remoteTouchBinary ?? await detectTouchBinary();
    if (bin != '/tmp/xtouch' && bin != '/tmp/mtouch') {
      throw const CoreError(
        'Touch helper (/tmp/xtouch or /tmp/mtouch) is not available on the MPC.',
      );
    }
    remoteTouchBinary = bin;
    final cx = x.clamp(0, 1279);
    final cy = y.clamp(0, 799);
    final hold = holdMs.clamp(15, 1000);
    await _sendFastTouch('$bin tap $cx $cy $hold');
  }

  Future<void> remoteDrag(int x1, int y1, int x2, int y2, {int durationMs = 35}) async {
    final bin = remoteTouchBinary ?? await detectTouchBinary();
    if (bin != '/tmp/xtouch' && bin != '/tmp/mtouch') {
      throw const CoreError(
        'Touch helper (/tmp/xtouch or /tmp/mtouch) is not available on the MPC.',
      );
    }
    remoteTouchBinary = bin;
    final cx1 = x1.clamp(0, 1279);
    final cy1 = y1.clamp(0, 799);
    final cx2 = x2.clamp(0, 1279);
    final cy2 = y2.clamp(0, 799);
    final dur = durationMs.clamp(20, 1500);
    await _sendFastTouch('$bin drag $cx1 $cy1 $cx2 $cy2 $dur');
  }

  Future<bool> hasXlHelpers({required bool liveView}) async {
    try {
      await _run(
        'test -x /tmp/drmgrab && test -x /tmp/xtouch'
        '${liveView ? ' && test -x /tmp/pgrab && command -v gzip >/dev/null' : ''}',
        limit: 256,
        operationTimeout: const Duration(seconds: 4),
      );
      return true;
    } catch (_) {
      return false;
    }
  }

  Future<String?> modelName() async {
    try {
      final identity = await _run(
        r'''
if test -r /proc/device-tree/model; then tr -d '\000' < /proc/device-tree/model; fi
printf '\n'
if test -r /proc/asound/seq/clients; then head -n 40 /proc/asound/seq/clients; fi
''',
        limit: 8192,
        operationTimeout: const Duration(seconds: 4),
      );
      final model = RegExp(
        r'\b(?:MPC +(?:XL|Key +(?:61|37)|Live +(?:III|II)|Live|One\+|One|X +SE|X|Touch)|Force)'
        r'(?![A-Za-z0-9+])',
        caseSensitive: false,
      ).firstMatch(utf8.decode(identity, allowMalformed: true));
      final name = model?.group(0)?.replaceAll(RegExp(' +'), ' ');
      detectedModel = name;
      xlCutoffReady = name?.toLowerCase() == 'mpc xl' && await hasXlHelpers(liveView: true);
      remoteTouchBinary = await detectTouchBinary();
      return name;
    } catch (_) {
      // The verified SSH endpoint still identifies MPCs without a model name.
      return null;
    }
  }

  static const _hwFifo = '/tmp/hwctl/hw_0_0_1.fifo';
  static const _hwDropIn = '/run/systemd/system/acvs.service.d/zz-tuiskindeck-hwctl.conf';

  /// Whether the running MPC app takes control-surface bytes from this app.
  Future<bool> hardwareControlsOn() async {
    final answer = await _run(
      'if [ -p $_hwFifo ] && grep -q hwshim "/proc/\$(pidof MPC)/maps"; then echo on; fi',
      limit: 64,
      operationTimeout: const Duration(seconds: 4),
    );
    return utf8.decode(answer, allowMalformed: true).trim() == 'on';
  }

  /// The processor of the MPC, as `uname -m` names it.
  Future<String> architecture() async => utf8
      .decode(await _run('uname -m', limit: 64, operationTimeout: const Duration(seconds: 4)))
      .trim();

  /// Puts [shim] into the MPC app and restarts the app, which loses an unsaved project. It
  /// lasts until the MPC is switched off. Libraries that are already preloaded stay.
  Future<void> enableHardwareControls(Uint8List shim) async {
    await _run(
      '''
set -e
mkdir -p /tmp/tuiskindeck /run/systemd/system/acvs.service.d
cat > /tmp/tuiskindeck/hwshim.so.new
mv /tmp/tuiskindeck/hwshim.so.new /tmp/tuiskindeck/hwshim.so
keep=\$(tr '\\0' '\\n' < "/proc/\$(pidof MPC)/environ" | sed -n 's/^LD_PRELOAD=//p' | tr ': ' '\\n\\n' | grep -v '/hwshim\\.so\$' | tr '\\n' ':')
printf '[Service]\\nEnvironment="LD_PRELOAD=%s/tmp/tuiskindeck/hwshim.so"\\n' "\$keep" > $_hwDropIn
rm -rf /tmp/hwctl
systemctl daemon-reload
systemctl restart acvs
''',
      input: shim,
      limit: 4096,
      operationTimeout: const Duration(seconds: 60),
    );
  }

  /// Takes the library out again and restarts the MPC app.
  Future<void> disableHardwareControls() async {
    await _run(
      'rm -f $_hwDropIn && systemctl daemon-reload && systemctl restart acvs',
      limit: 4096,
      operationTimeout: const Duration(seconds: 60),
    );
  }

  /// Sends control-surface MIDI to the MPC app, as its own panel would.
  Future<void> sendHardware(List<int> bytes) {
    final escaped = bytes.map((b) => '\\x${(b & 0xFF).toRadixString(16).padLeft(2, '0')}').join();
    // The test keeps a missing FIFO from becoming an ordinary file.
    return _sendFastTouch("[ -p $_hwFifo ] && printf '$escaped' > $_hwFifo");
  }

  Future<SftpClient> openSftp() => _client.sftp().timeout(const Duration(seconds: 15));

  /// Streams [data] into the stdin of [command] without buffering the whole
  /// payload. Completes when the remote command exits with status 0.
  Future<void> streamToRemote(
    String command,
    Stream<List<int>> data, {
    Duration finishTimeout = const Duration(minutes: 2),
  }) async {
    final session = await _client.execute(command).timeout(const Duration(seconds: 15));
    final errors = BytesBuilder(copy: false);
    final errSub = session.stderr.listen((chunk) {
      if (errors.length + chunk.length <= 2048) errors.add(chunk);
    });
    unawaited(session.stdout.drain<void>());
    // The sink does not report an error of the source, so it is kept and thrown here.
    Object? sourceError;
    StackTrace? sourceStack;
    try {
      await session.stdin.addStream(
        data.map(Uint8List.fromList).handleError((Object error, StackTrace stack) {
          sourceError = error;
          sourceStack = stack;
        }),
      );
      await session.stdin.close();
      await session.done.timeout(finishTimeout);
      if (sourceError case final error?) Error.throwWithStackTrace(error, sourceStack!);
      if (session.exitCode != 0) {
        final text = utf8.decode(errors.takeBytes(), allowMalformed: true).trim();
        throw CoreError(text.isEmpty ? 'The MPC refused the write.' : text);
      }
    } finally {
      session.close();
      await errSub.cancel();
    }
  }

  /// Streams the stdout of [command] into [sink]. [isCancelled] is polled for
  /// every chunk; [onBytes] receives the size of each chunk.
  Future<void> streamFromRemote(
    String command,
    StreamSink<List<int>> sink, {
    bool Function()? isCancelled,
    void Function(int bytes)? onBytes,
  }) async {
    final session = await _client
        .execute(endOnHangUp(command))
        .timeout(const Duration(seconds: 15));
    final errors = BytesBuilder(copy: false);
    final errSub = session.stderr.listen((chunk) {
      if (errors.length + chunk.length <= 2048) errors.add(chunk);
    });
    try {
      await for (final chunk in session.stdout) {
        if (isCancelled?.call() ?? false) throw const CoreError('Transfer cancelled.');
        sink.add(chunk);
        onBytes?.call(chunk.length);
      }
      await session.done;
      if (session.exitCode != 0) {
        final text = utf8.decode(errors.takeBytes(), allowMalformed: true).trim();
        throw CoreError(text.isEmpty ? 'The MPC could not read the file.' : text);
      }
    } finally {
      session.close();
      await errSub.cancel();
    }
  }

  Future<Uint8List> runShell(
    String command, {
    Uint8List? input,
    int limit = _maxBytes,
    Duration operationTimeout = const Duration(minutes: 2),
  }) => _run(command, input: input, limit: limit, operationTimeout: operationTimeout);

  Future<Uint8List> _run(
    String command, {
    Uint8List? input,
    int limit = _maxBytes,
    Duration operationTimeout = const Duration(minutes: 2),
  }) async {
    final session = await _client.execute(command).timeout(const Duration(seconds: 15));
    final bytes = BytesBuilder(copy: false);
    final errors = BytesBuilder(copy: false);
    try {
      await Future.wait<void>([
        session.stdout.forEach((chunk) {
          if (bytes.length + chunk.length > limit) {
            session.close();
            throw const CoreError('The MPC response exceeds the transfer limit.');
          }
          bytes.add(chunk);
        }),
        session.stderr.forEach((chunk) {
          if (errors.length + chunk.length <= 2048) errors.add(chunk);
        }),
        if (input != null)
          session.stdin
              .addStream(
                Stream<Uint8List>.fromIterable(
                  Iterable.generate((input.length + 32767) ~/ 32768, (i) {
                    final end = (i + 1) * 32768;
                    return Uint8List.sublistView(
                      input,
                      i * 32768,
                      end < input.length ? end : input.length,
                    );
                  }),
                ),
              )
              .then((_) async {
                await session.stdin.close();
              })
        else
          session.stdin.close().then<void>((_) {}),
        session.done,
      ], eagerError: true).timeout(operationTimeout);
      if (session.exitCode != 0) {
        final reason = const LineSplitter()
            .convert(utf8.decode(errors.takeBytes(), allowMalformed: true))
            .where((line) => line.startsWith('Studio: '))
            .firstOrNull;
        throw CoreError(
          reason?.substring(8) ??
              'The MPC refused the operation. Check the connection, plugin folder and free space.',
        );
      }
      return bytes.takeBytes();
    } finally {
      session.close();
    }
  }

  Stream<XlScreen> watchXlScreen() async* {
    const capture = mpcScreenCaptureScript;
    if (detectedModel == null && remoteTouchBinary == null) {
      await modelName();
    }
    final (primaryPlane, overlayPlane) = displayPlanes;
    final isKey61 = primaryPlane == 33;
    StudioLog.info(
      'ssh',
      'watchXlScreen starting ($detectedModel, planes=$primaryPlane/$overlayPlane, key61=$isKey61)',
    );
    final session = await _client
        .execute("sh -c ${_quote(capture)} capture gzip $primaryPlane $overlayPlane")
        .timeout(const Duration(seconds: 8));
    final frames = XlFrames(session.stdout, key61Rotation: isKey61);
    final stderrBuf = BytesBuilder(copy: false);
    final errors = session.stderr.listen((chunk) {
      if (stderrBuf.length < 1024) {
        final take = (1024 - stderrBuf.length).clamp(0, chunk.length);
        stderrBuf.add(Uint8List.sublistView(chunk, 0, take));
      }
    });
    try {
      final unstable = Stopwatch()..start();
      while (true) {
        final stopwatch = Stopwatch()..start();
        session.stdin.add(Uint8List.fromList(const [10]));
        final frame = await frames.next().timeout(const Duration(seconds: 4));
        if (frame == null) {
          // A page change or an MPC restart can keep the planes moving for some seconds.
          if (unstable.elapsed > const Duration(seconds: 10)) {
            throw const CoreError('Could not read stable display frames.');
          }
        } else {
          unstable.reset();
          yield frame;
        }
        final delay = const Duration(milliseconds: 66) - stopwatch.elapsed;
        if (delay > Duration.zero) await Future<void>.delayed(delay);
      }
    } catch (error) {
      // Allow any trailing stderr chunk from an exiting remote shell to arrive.
      await Future<void>.delayed(const Duration(milliseconds: 40));
      final stderrText = utf8.decode(stderrBuf.takeBytes(), allowMalformed: true).trim();
      if (stderrText.isNotEmpty) {
        StudioLog.warn('remote', 'watchXlScreen stderr: $stderrText');
      }
      if (error is CoreError &&
          error.message == 'The MPC screen capture stopped.' &&
          stderrText.isNotEmpty) {
        final enriched = CoreError('The MPC screen capture stopped: $stderrText');
        StudioLog.error('remote', enriched.message);
        throw enriched;
      }
      StudioLog.error('remote', 'watchXlScreen failed', error: error);
      rethrow;
    } finally {
      session.close();
      await frames.close();
      await errors.cancel();
    }
  }

  /// The plugin plane alone, for the MPC's own screen sharing, which does not contain it.
  Stream<RemoteOverlay?> watchOverlay() async* {
    if (detectedModel == null && remoteTouchBinary == null) {
      await modelName();
    }
    final (primaryPlane, overlayPlane) = displayPlanes;
    final session = await _client
        .execute("sh -c ${_quote(mpcOverlayCaptureScript)} overlay $primaryPlane $overlayPlane")
        .timeout(const Duration(seconds: 8));
    final overlays = RemoteOverlayReader(session.stdout, key61Rotation: primaryPlane == 33);
    final errors = session.stderr.listen((chunk) {
      StudioLog.warn('remote', 'overlay: ${utf8.decode(chunk, allowMalformed: true).trim()}');
    });
    RemoteOverlay? shown;
    try {
      while (true) {
        final stopwatch = Stopwatch()..start();
        session.stdin.add(Uint8List.fromList(const [10]));
        final next = await overlays.next().timeout(const Duration(seconds: 8));
        if (next.changed) shown = next.overlay;
        // Yield each time, changed or not: a cancelled stream stops only at a yield.
        yield shown;
        final delay = const Duration(milliseconds: 66) - stopwatch.elapsed;
        if (delay > Duration.zero) await Future<void>.delayed(delay);
      }
    } finally {
      session.close();
      await overlays.close();
      await errors.cancel();
    }
  }

  static const _allowedStatusFiles = {
    '/tmp/synthyboy-overlay-status.txt',
    '/tmp/synthyboyeq-overlay-status.txt',
  };

  /// Streams `(state, view)` transitions from the SynthyBoy overlay status file
  /// on the MPC (`visible play1`, `visible osca`, `hidden play1`, ...).
  /// Emits only when the state/view pair changes so idle overhead is near zero.
  Stream<({String state, String view})> watchActiveView({
    String statusFile = '/tmp/synthyboy-overlay-status.txt',
  }) {
    if (!_allowedStatusFiles.contains(statusFile)) {
      throw const CoreError('Invalid MPC status file path.');
    }
    // The loop runs in the background and the shell waits for stdin to end, which happens when
    // the session is closed or the connection drops. Closing alone would leave the loop running.
    final cmd =
        'f=${_quote(statusFile)}; '
        r'''watch() { last=""; while true; do
  if [ -r "$f" ]; then
    cur=$(awk '/^state:/{sub(/^state:[ \t]*/,""); gsub(/\r/,""); s=$0} /^view:/{sub(/^view:[ \t]*/,""); gsub(/\r/,""); v=$0} END{if(s!="" && v!="") printf "%s|%s", s, v}' "$f" 2>/dev/null || true)
    if [ -n "$cur" ] && [ "$cur" != "$last" ]; then
      printf '%s\n' "$cur"
      last="$cur"
    fi
  fi
  sleep 0.25
done; }
watch & pid=$!
cat >/dev/null
kill "$pid" 2>/dev/null''';

    // A controller closes the session as soon as the listener cancels; a generator would only
    // notice at its next value.
    late final StreamController<({String state, String view})> controller;
    SSHSession? session;
    var cancelled = false;

    Future<void> run() async {
      try {
        final started = await _client.execute(cmd).timeout(const Duration(seconds: 6));
        if (cancelled) {
          started.close();
          return;
        }
        session = started;
        final errors = started.stderr.listen((_) {});
        try {
          await for (final line
              in utf8.decoder.bind(started.stdout).transform(const LineSplitter())) {
            final idx = line.indexOf('|');
            if (idx <= 0) continue;
            final state = line.substring(0, idx).trim();
            final view = line.substring(idx + 1).trim();
            if (state.isNotEmpty && view.isNotEmpty && !cancelled) {
              controller.add((state: state, view: view));
            }
          }
        } finally {
          started.close();
          await errors.cancel();
        }
      } catch (error, stack) {
        if (!cancelled) controller.addError(error, stack);
      }
      if (!cancelled) await controller.close();
    }

    controller = StreamController(
      onListen: () => unawaited(run()),
      onCancel: () {
        cancelled = true;
        session?.close();
      },
    );
    return controller.stream;
  }

  Future<List<MpcLanTarget>> targets() async {
    final response = utf8.decode(
      await _run(r'''
set -eu
ready=no
if command -v systemctl >/dev/null 2>&1 && systemctl is-active --quiet acvs && pidof MPC >/dev/null; then ready=yes; fi
printf '%s\n' "$ready"
seen=' '
for drive in /sdcard /nvme /media/* /media/*/* /mnt/* /mnt/*/*; do
  [ -d "$drive/VST2 Plugins" ] && [ ! -L "$drive" ] && [ ! -L "$drive/VST2 Plugins" ] || continue
  for plugin in "$drive/VST2 Plugins/"*; do
    [ -d "$plugin" ] && [ ! -L "$plugin" ] && [ -f "$plugin/plugin.json" ] || continue
    for skin in "$plugin/Plugin Skins" "$plugin/Data/Plugin Skins"; do
      [ -d "$skin" ] && [ ! -L "$skin" ] && [ -f "$skin/TUI.json" ] || continue
      entry=$(stat -c '%d:%i' "$skin" 2>/dev/null) || entry=
      if [ -n "$entry" ]; then
        case "$seen" in *" $entry "*) continue ;; esac
        seen="$seen$entry "
      fi
      printf '%s\n' "$skin"
    done
  done
done
''', limit: 256 * 1024),
    );
    final lines = const LineSplitter().convert(response);
    return [
      for (final path in lines.skip(1).toSet().where(_isTarget))
        MpcLanTarget(path, lines.first == 'yes'),
    ]..sort((a, b) => a.path.compareTo(b.path));
  }

  static bool _isTarget(String path) {
    final parts = path.split('/');
    final index = parts.indexOf('VST2 Plugins');
    if (!path.startsWith('/') ||
        path.length > 384 ||
        index < 2 ||
        !parts.skip(1).every(_validPart)) {
      return false;
    }
    final root = parts[1];
    final validRoot =
        const {'sdcard', 'nvme'}.contains(root) && index == 2 ||
        const {'media', 'mnt'}.contains(root) && index >= 3 && index <= 4;
    final afterPlugin = parts.skip(index + 2).join('/');
    return validRoot && const {'Plugin Skins', 'Data/Plugin Skins'}.contains(afterPlugin);
  }

  String _inTarget(MpcLanTarget target) {
    if (!_isTarget(target.path)) throw const CoreError('Invalid MPC skin location.');
    final quoted = _quote(target.path);
    return 'set -eu\ncd $quoted\ntest "\$(pwd -P)" = $quoted\ntest -f TUI.json\ntest ! -L TUI.json\n';
  }

  Future<String> layoutDigest(MpcLanTarget target) async => utf8
      .decode(await _run('${_inTarget(target)}sha256sum TUI.json', limit: 256))
      .split(' ')
      .first;

  Future<ParameterCatalogue?> catalogue(MpcLanTarget target) async => null;

  Future<String> readValues(String channel, String page, Set<int> ids) async {
    final valid = RegExp(r'^[A-Za-z0-9_-]{1,64}$');
    if (!valid.hasMatch(channel) ||
        !valid.hasMatch(page) ||
        ids.isEmpty ||
        ids.any((i) => i < 0 || i >= 4096)) {
      throw const CoreError('Invalid preview request.');
    }
    final random = Random.secure();
    final nonce = List.generate(
      16,
      (_) => random.nextInt(256).toRadixString(16).padLeft(2, '0'),
    ).join();
    final watch = Stopwatch()..start();
    final bytes = await _run(
      'dir=/tmp/mpc-studio-$channel\ntoken=$nonce\nrequest="$nonce $page ${ids.join(' ')}"\n'
      r'''set -eu
umask 077
mkdir "$dir" 2>/dev/null || exit 0
cd "$dir"
trap 'rm -f request pending "request.$token"; rmdir "$dir" 2>/dev/null || true' EXIT
printf '%s\n' "$request" > pending
mv pending request
i=0
while [ "$i" -lt 30 ]; do
  if [ -f "request.$token" ]; then cat "request.$token"; break; fi
  sleep 0.1
  i=$((i+1))
done
''',
      limit: 2097152,
      operationTimeout: const Duration(seconds: 6),
    );
    if (watch.elapsedMilliseconds >= 350) {
      StudioLog.warn(
        'feed',
        'Slow readValues ($page, ${ids.length} ids, ${bytes.length}B)',
        durationMs: watch.elapsedMilliseconds,
      );
    }
    return utf8.decode(bytes);
  }

  Future<PluginFiles> readSkin(MpcLanTarget target) async {
    final bytes = await _run(
      '${_inTarget(target)}\n'
      r'''test -z "$(find . ! -type d ! -type f -print)"
tar -cf - .
''',
    );
    final files = <String, Uint8List>{};
    final paths = <String>{};
    for (final entry in TarDecoder().decodeBytes(bytes)) {
      if (!entry.isFile) continue;
      final name = entry.name.replaceFirst(RegExp(r'^\./'), '');
      if (!_validResource(name) || !paths.add(name.toLowerCase()) || files.length >= _maxFiles) {
        throw const CoreError('The MPC skin contains an unsupported or duplicate filename.');
      }
      files[name] = entry.readBytes()!;
    }
    if (!files.containsKey('TUI.json')) throw const CoreError('The MPC skin is incomplete.');
    return files;
  }

  Future<(Map<String, String>, String)> verifyXlFilterTouch(
    MpcLanTarget target,
    PluginFiles source,
    int x,
    int y,
  ) async {
    final installed = await readSkin(target);
    if (visualChanges(nativePluginLayout(installed), source).isNotEmpty) {
      throw const CoreError(
        'Open a current backup of the installed skin or preview this skin on the XL first.',
      );
    }
    final layout = {
      for (final entry in installed.entries)
        if (entry.key.endsWith('.json')) entry.key: digest(entry.value),
    };
    final stamp = utf8
        .decode(
          await _run(
            '${_xlFilterGuard(target, layout, x, y)}\nprintf "%s\\n" "\$caption"',
            limit: 1024,
            operationTimeout: const Duration(seconds: 8),
          ),
        )
        .trim();
    if (!_touchHash.hasMatch(stamp)) {
      throw const CoreError('Could not verify the Cutoff caption on the XL.');
    }
    return (Map<String, String>.unmodifiable(layout), stamp);
  }

  Future<void> dragXlFilterCutoff(
    MpcLanTarget target,
    Map<String, String> layout,
    String caption,
    int x,
    int y,
    int deltaY,
  ) async {
    if (!_touchHash.hasMatch(caption) || deltaY.abs() < 4 || deltaY.abs() > 90) {
      throw const CoreError('The Cutoff gesture is outside the verified XL touch area.');
    }
    final end = (y + deltaY).clamp(110, 735);
    await _run(
      '${_xlFilterGuard(target, layout, x, y)}\n'
      'test "\$caption" = $caption || fail "The XL Cutoff area changed. Enable live Cutoff again."\n'
      '/tmp/xtouch drag $x $y $x $end 280 || fail "Could not move the XL Cutoff."',
      limit: 1024,
      operationTimeout: const Duration(seconds: 8),
    );
  }

  static final _touchHash = RegExp(r'^[a-f0-9]{64}$');

  String _xlFilterGuard(MpcLanTarget target, Map<String, String> layout, int x, int y) {
    if (!layout.containsKey('TUI.json') ||
        !layout.entries.every((e) => _validResource(e.key) && _touchHash.hasMatch(e.value))) {
      throw const CoreError('Invalid verified skin fingerprint.');
    }
    if (x < 32 || x > 1247 || y < 190 || y > 690) {
      throw const CoreError('Invalid XL Cutoff anchor.');
    }
    final manifest = layout.entries.map((e) => '${e.value}  ${e.key}').join('\n');
    return '${_inTarget(target)}printf "%s\\n" ${_quote(manifest)} | sha256sum -c >/dev/null 2>&1 || { echo "Studio: The installed skin changed. Reconnect before using live control." >&2; exit 1; }\ntouch_x=$x\ntouch_y=$y\n$_xlFilterFrameCheck';
  }

  /// Keep plugin behavior and all resources outside the allowed visual edits.
  static PluginFiles visualChanges(PluginFiles installed, PluginFiles source) {
    if (!source.containsKey('TUI.json') ||
        source.length > _maxFiles ||
        source.values.fold<int>(0, (size, bytes) => size + bytes.length) > _maxBytes) {
      throw const CoreError('The preview needs a complete supported skin.');
    }
    final result = <String, Uint8List>{};
    final known = {for (final key in installed.keys) key.toLowerCase(): key};
    for (final name in installed.keys) {
      if (name.endsWith('.json') && !source.containsKey(name)) {
        throw CoreError('The open project is missing the installed definition $name.');
      }
    }
    for (final e in source.entries) {
      final name = e.key;
      final old = installed[name];
      if (old != null && digest(old) == digest(e.value)) continue;
      if (!_validResource(name) ||
          (known.containsKey(name.toLowerCase()) && known[name.toLowerCase()] != name) ||
          protectedArt(name)) {
        throw CoreError('Protected or unsupported MPC resource: $name.');
      }
      known[name.toLowerCase()] = name;
      if (name.endsWith('.json')) {
        // Q-Links and device metadata are preserved exactly, including their
        // parameter mapping. The visual contract only applies to skin pages.
        final equal =
            old != null &&
            (name == 'TUI.json' || name.startsWith('defs_')
                ? visualContract(old) == visualContract(e.value)
                : dumps(loads(utf8.decode(old))) == dumps(loads(utf8.decode(e.value))));
        if (!equal) {
          throw CoreError(
            'Choose an edit of this installed skin. Incompatible layout or mapping: $name.',
          );
        }
      } else if (!name.endsWith('.png')) {
        throw CoreError('Unsupported changed artwork: $name.');
      }
      result[name] = e.value;
    }
    return result;
  }

  Future<XlScreen> readXlPrimary() async => XlScreen.decode(
    await _run(
      '/tmp/drmgrab /dev/dri/card0',
      limit: 6 * 1024 * 1024,
      operationTimeout: const Duration(seconds: 5),
    ),
  );

  Future<XlScreen> tapXl(int x, int y, bool Function(XlScreen) check) async {
    if (!check(await readXlPrimary())) {
      throw const CoreError('The XL screen changed. No touch was sent.');
    }
    await _run(
      '/tmp/xtouch tap $x $y && /tmp/xtouch tap $x $y',
      limit: 1024,
      operationTimeout: const Duration(seconds: 5),
    );
    await Future<void>.delayed(const Duration(milliseconds: 700));
    return readXlPrimary();
  }

  Future<void> withXlReload(Future<void> Function() work) async {
    final lease = await _client
        .execute(r'''
lock=/tmp/studio-xl-plugin-reload
mkdir "$lock" || exit 1
trap 'rmdir "$lock"' EXIT
trap 'exit 1' HUP INT TERM
printf 'ready\n'
cat >/dev/null
''')
        .timeout(const Duration(seconds: 8));
    final errors = lease.stderr.listen((_) {});
    try {
      final ready = await utf8.decoder
          .bind(lease.stdout)
          .transform(const LineSplitter())
          .first
          .timeout(const Duration(seconds: 5));
      if (ready != 'ready') {
        throw const CoreError('Could not reserve the XL reload.');
      }
      await work();
    } finally {
      try {
        await lease.stdin.close().timeout(const Duration(seconds: 2));
        await lease.done.timeout(const Duration(seconds: 2));
      } on TimeoutException {
        // Closing the channel also releases the lease if the network is alive.
      } finally {
        lease.close();
        await errors.cancel();
      }
    }
  }

  Future<void> reinsertXlSynthyBoy(XlScreen empty, XlScreen menu) async {
    final selector = await tapXl(
      467,
      67,
      (s) => s.blankTrack && s.sameArea(empty, 365, 12, 320, 81),
    );
    if (!selector.menu(false) || !selector.sameRows(menu)) {
      throw const CoreError('The XL plugin list changed. Check the slot and load SynthyBoy.');
    }
    var screen = await tapXl(353, 533, (s) => s.menu(false) && s.sameMenu(selector));
    for (var i = 0; i < 5 && !screen.trackLoaded; i++) {
      await Future<void>.delayed(const Duration(milliseconds: 600));
      screen = await readXlPrimary();
    }
    if (!screen.trackLoaded) {
      throw const CoreError('Could not confirm SynthyBoy reopened. Check the XL plugin slot.');
    }
  }

  static bool matchesStudioSkin(PluginFiles installed, PluginFiles preview) {
    final active = nativePluginLayout(installed);
    return active.length == preview.length &&
        preview.entries.every((e) => listEquals(active[e.key], e.value));
  }

  /// A preview stages the entire validated runtime snapshot in an empty
  /// folder. Restoring has no preview payload and uses the original backup.
  Future<void> switchSkin(
    MpcLanTarget target,
    PluginFiles installed, {
    PluginFiles? preview,
  }) async {
    if (!target.previewSupported) {
      throw const CoreError('The MPC did not report a running acvs service. Backup is available.');
    }
    if (installed.keys.any((name) => !_validResource(name)) ||
        (preview?.keys.any((name) => !_validResource(name)) ?? false)) {
      throw const CoreError('Invalid MPC skin resource.');
    }
    String manifest(PluginFiles files) =>
        '${files.entries.map((e) => '${digest(e.value)}  ./${e.key}').join('\n')}\n';
    final payload = Archive()
      ..add(ArchiveFile.bytes('active.sha256', utf8.encode(manifest(installed))));
    if (preview != null) {
      if (!preview.containsKey('TUI.json') ||
          preview.length > _maxFiles ||
          preview.values.fold<int>(0, (total, bytes) => total + bytes.length) > _maxBytes) {
        throw const CoreError('The preview needs a complete supported skin.');
      }
      payload.add(ArchiveFile.bytes('candidate.sha256', utf8.encode(manifest(preview))));
      for (final e in preview.entries) {
        if (e.key.endsWith('.png') && !listEquals(installed[e.key], e.value)) {
          await normalizeArtwork(e.value);
        }
        payload.add(ArchiveFile.bytes('skin/${e.key}', e.value));
      }
    }
    // Send inventories in the transfer archive. A full skin can exceed the
    // remote shell's single-argument limit even before any assets are sent.
    await _run(
      '${_inTarget(target)}'
      r'''
active="$(pwd -P)"
cd ..
'''
      "work=.${target.layout == 'Plugin Skins' ? 'studio-lan-preview-v1' : 'studio-lan-v1'}\n"
      r'''
fail() { printf 'Studio: %s\n' "$*" >&2; exit 1; }
verify() {
  test -f "$2" &&
    (cd "$1" && sha256sum -c - >/dev/null) <"$2" &&
    [ "$(find "$1" -type f | wc -l)" -eq "$(wc -l <"$2")" ]
}
test ! -L "$work" || fail 'The recovery folder is a symlink.'
mkdir -p "$work" || fail 'Could not open the skin recovery folder.'
lock=/tmp/studio-lan-skin-lock
mkdir "$lock" || fail 'Another Studio operation owns this skin folder.'
moved=no
old=""
upload=""
cleanup() {
  result=$?
  trap - EXIT HUP INT TERM
  set +e
  if [ "$result" -ne 0 ] && [ "$moved" = yes ] && [ -d "$old/skin" ]; then
    if [ ! -e "$active" ] || mv "$active" "$old/rejected"; then
      mv "$old/skin" "$active" || result=1
    fi
  fi
  if [ -n "$upload" ] && [ -d "$upload" ]; then rm -rf "$upload"; fi
  rmdir "$lock"
  exit "$result"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
host_pid="$(pidof MPC)" || fail 'The MPC app is no longer ready.'
test ! -e .studio-xl-preview/next && test ! -e .studio-xl-preview/swap ||
  fail 'Finish the existing XL preview operation first.'
test -d "$active" && test ! -L "$active" || fail 'The installed skin moved.'
test -z "$(find "$active" ! -type d ! -type f -print)" || fail 'The skin contains links or special files.'
upload="$(mktemp -d "$work/stage.XXXXXX")" || fail 'Could not create the skin staging folder.'
(cd "$upload" && tar -xf -) || fail 'Could not unpack the staged skin.'
verify "$active" "$upload/active.sha256" || fail 'The installed skin changed. Open the preview again.'
stage="$upload/skin"
original="$work/original"
original_list="$work/original.sha256"
test ! -L "$original" && test ! -L "$original_list" || fail 'Unsafe original backup path.'
if [ -f "$upload/candidate.sha256" ]; then
  verify "$stage" "$upload/candidate.sha256" || fail 'The candidate failed verification.'
  if [ ! -e "$original" ] && [ ! -e "$original_list" ]; then
    mkdir "$upload/backup"
    cp -pR "$active/." "$upload/backup/"
    verify "$upload/backup" "$upload/active.sha256" || fail 'The original backup failed verification.'
    mv "$upload/backup" "$original"
    mv "$upload/active.sha256" "$original_list"
  fi
  test -d "$original" && test -f "$original_list" || fail 'The original backup needs recovery.'
else
  test -d "$original" && test -f "$original_list" || fail 'There is no original preview backup on this MPC.'
  test -z "$(find "$original" ! -type d ! -type f -print)" || fail 'The original contains links or special files.'
  verify "$original" "$original_list" || fail 'Original backup failed verification.'
  mkdir "$stage"
  cp -pR "$original/." "$stage/"
  verify "$stage" "$original_list" || fail 'The restore candidate failed verification.'
fi
test -f "$stage/TUI.json" || fail 'The candidate has no layout.'
chmod "$(stat -c '%a' "$active")" "$stage"
systemctl is-active --quiet acvs && test "$(pidof MPC)" = "$host_pid" ||
  fail 'The MPC application changed during the transfer.'
old="$(mktemp -d "$work/previous.XXXXXX")"
moved=yes
mv "$active" "$old/skin"
mv "$stage" "$active"
sync
test "$(pidof MPC)" = "$host_pid" || fail 'The MPC application changed during activation.'
# Commit before retiring recovery files. Cleanup failures must not undo the switch.
moved=no
if [ ! -f "$upload/candidate.sha256" ]; then
  mv "$original" "$upload/restored" || fail 'Skin restored. Could not retire the original.'
  mv "$original_list" "$upload/restored.sha256" || fail 'Skin restored. Could not retire the original manifest.'
fi
for prior in "$work"/previous.??????; do
  [ "$prior" != "$old" ] && [ -d "$prior" ] && [ ! -L "$prior" ] || continue
  rm -rf "$prior" || fail 'Skin switched. Could not remove an older recovery copy.'
done
''',
      input: TarEncoder().encodeBytes(payload),
      limit: 4096,
    );
  }
}

const _xlFilterFrameCheck = r'''
fail() { printf 'Studio: %s\n' "$*" >&2; exit 1; }
test -x /tmp/xtouch && test -x /tmp/drmgrab || fail 'The XL touch and capture helpers are unavailable.'
lock=/tmp/studio-lan-skin-lock
mkdir "$lock" || fail 'Another Studio operation is in progress.'
frame="$lock/host"
trap 'rm -f "$frame"; rmdir "$lock"' EXIT
trap 'exit 1' HUP INT TERM
/tmp/drmgrab /dev/dri/card0 > "$frame" 2>/dev/null ||
  fail 'Could not verify the current XL screen.'
IFS= read -r header < "$frame" || fail 'Could not read the XL frame.'
set -- $header
test "$#" -eq 5 && test "$1" = 800 && test "$2" = 1280 ||
  fail 'This live touch route requires the XL screen.'
pitch=$3
case "$pitch" in ''|*[!0-9]*) fail 'Unsupported XL framebuffer stride.' ;; esac
test "$pitch" -ge 3200 && test "$pitch" -le 16384 ||
  fail 'Unsupported XL framebuffer stride.'
case "$4" in XR24|AR24) ;; *) fail 'Unsupported XL framebuffer format.' ;; esac
offset=$(( ${#header} + 1 ))
# Upright XL (x, y) corresponds to raw coordinates (799 - y, x).
pixel() {
  dd if="$frame" bs=1 skip="$((offset + $1 * pitch + (799 - $2) * 4))" count=3 2>/dev/null |
    hexdump -v -e '1/1 "%02x"'
}
test "$(pixel 36 117)" = 2c3a10 && test "$(pixel 1244 117)" = 64103a ||
  fail 'Open the awake SynthyBoy Filter 1 screen on the XL and close any pop-ups.'
# Compare a strip across the nameplate above the dial. Keep the indicator
# and changing Hz display outside this sample.
caption=$(
  for dx in -24 -20 -16 -12 -8 -4 0 4 8 12 16 20 24; do
    dd if="$frame" bs=1 skip="$((offset + (touch_x + dx) * pitch + (799 - (touch_y - 61)) * 4))" \
      count=72 2>/dev/null || exit 1
  done | sha256sum | cut -d ' ' -f 1
)
''';
