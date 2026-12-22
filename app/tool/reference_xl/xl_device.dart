// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math';
import 'dart:typed_data';

import 'package:archive/archive.dart';
import 'package:crypto/crypto.dart';
import 'package:path/path.dart' as p;

import 'package:synthyboy_skin_studio/core/lossless_json.dart';
import 'package:synthyboy_skin_studio/core/plugin_export_layout.dart';
import 'package:synthyboy_skin_studio/image_candidate.dart';
import 'package:synthyboy_skin_studio/mpc/xl_plan.dart';
import 'package:synthyboy_skin_studio/mpc/xl_screen.dart';

Directory? toolsDirectory() {
  final env = Platform.environment['MPC_TOOLS'];
  if (env != null && env.isNotEmpty) return Directory(env);
  for (final path in [Platform.resolvedExecutable, Directory.current.path]) {
    var dir = Directory(path);
    while (dir.parent.path != dir.path) {
      final candidate = Directory(p.join(dir.path, '.hw-local', 'mpc-tools'));
      if (File(p.join(candidate.path, 'devices.env')).existsSync()) return candidate;
      dir = dir.parent;
    }
  }
  return null;
}

String xlHost(Directory dir) {
  final configured = Platform.environment['MPC_XL_HOST'];
  if (configured != null) return configured;
  final f = File(p.join(dir.path, 'devices.env'));
  if (!f.existsSync()) return '';
  return f
          .readAsLinesSync()
          .where((s) => s.startsWith('MPC_XL_HOST='))
          .firstOrNull
          ?.substring(12)
          .trim() ??
      '';
}

const _base = r"""set -eu
cd '/nvme/VST2 Plugins/Safian - VST - SynthyBoy'
test "$(cat /usr/share/Akai/SME0/VERSION)" = 3.11.0.12
test -f VST/synthyboy-arm64.so
""";
const _active = 'Plugin Skins';
const _workspace = '.studio-xl-preview';
const _backup = '$_workspace/previous';
const _stage = '$_workspace/next';
const _swap = '$_workspace/swap';
const _list = r'''test -z "$(find . -type l -print)"
sha256sum ./*.json ./*.png | sed 's@  \./@  @' ''';

class XlDevice {
  XlDevice(this.tools, this.host, this.progress);
  final Directory tools;
  final String host;
  final void Function(String) progress;
  final _id = Random.secure().nextInt(1 << 31);
  String get temp => '/tmp/studio-xl-$_id';
  String? _pid;

  Future<Uint8List> ssh(String command, [List<int>? input]) async {
    if (!RegExp(r'^(?:[a-zA-Z0-9_][a-zA-Z0-9_-]*@)?[a-zA-Z0-9][a-zA-Z0-9.-]*$').hasMatch(host)) {
      throw const CoreError('Set MPC_XL_HOST in devices.env to your XL SSH destination.');
    }
    final known = p.join(tools.absolute.path, 'studio_known_hosts');
    if (known.contains('"') || known.contains('\n') || known.contains('%')) {
      throw const CoreError('Choose a tools folder without quotes, newlines or percent signs.');
    }
    final process = await Process.start('/usr/bin/ssh', [
      '-T',
      '-o',
      'BatchMode=yes',
      '-o',
      'ConnectTimeout=6',
      '-o',
      'StrictHostKeyChecking=accept-new',
      '-o',
      'UserKnownHostsFile="$known"',
      '-o',
      'LogLevel=ERROR',
      '-o',
      'ClearAllForwardings=yes',
      '--',
      host,
      command,
    ]);
    final data = BytesBuilder(copy: false);
    Future<void> send() async {
      if (input != null) process.stdin.add(input);
      await process.stdin.close();
    }

    try {
      await Future.wait<void>([
        process.stdout.forEach((b) {
          if (data.length + b.length > 70000000) {
            process.kill();
            throw const CoreError('XL response too large.');
          }
          data.add(b);
        }),
        process.stderr.drain<void>(),
        send(),
      ]).timeout(const Duration(seconds: 60));
      final code = await process.exitCode.timeout(const Duration(seconds: 5));
      if (code == 255) {
        throw const CoreError(
          'XL unavailable. Check your local connection, SSH access and pinned host key. Offline editing still works.',
        );
      }
      if (code != 0) {
        throw const CoreError(
          'XL operation refused. Check firmware, installation, free space and the preview backup.',
        );
      }
      return data.takeBytes();
    } finally {
      process.kill();
    }
  }

  Future<void> locked(Future<void> Function() work, {bool touches = true}) async {
    if (host.isEmpty) throw const CoreError('Set MPC_XL_HOST in devices.env.');
    final lease = await acquireXlLock(tools);
    bool created = false;
    try {
      progress('Connecting to MPC XL…');
      final id = utf8.decode(await ssh('${_base}pidof MPC')).trim();
      if (!RegExp(r'^[0-9]+$').hasMatch(id)) throw const CoreError('Open MPC on the XL.');
      _pid = id;
      if (!touches) {
        await work();
        return;
      }
      await ssh('umask 077; mkdir $temp');
      created = true;
      final helpers = Archive();
      for (final name in ['xtouch-arm64', 'arm64/drmgrab']) {
        final f = File(p.join(tools.path, name));
        if (!await f.exists()) {
          throw const CoreError(
            'Choose the trusted mpc-tools folder with xtouch-arm64 and arm64/drmgrab.',
          );
        }
        helpers.add(ArchiveFile.bytes(p.basename(name), await f.readAsBytes()));
      }
      await ssh(
        'cd $temp && tar -xf - && chmod 700 drmgrab xtouch-arm64',
        TarEncoder().encodeBytes(helpers),
      );
      await work();
    } finally {
      if (created) {
        try {
          await ssh('rm -f $temp/drmgrab $temp/xtouch-arm64; rmdir $temp');
        } catch (_) {}
      }
      await releaseXlLock(lease);
    }
  }

  String get guard => '${_base}test "\$(pidof MPC)" = "$_pid"\n';
  Future<XlScreen> screen() async => XlScreen.decode(
    await ssh(
      '${guard}for c in /dev/dri/card*; do $temp/drmgrab "\$c" 2>/dev/null && exit 0; done; exit 1',
    ),
  );

  Future<XlScreen> tap(int x, int y, bool Function(XlScreen) check) async {
    if (!check(await screen())) {
      throw const CoreError('XL screen changed. No further touches sent.');
    }
    await ssh('$guard$temp/xtouch-arm64 tap $x $y && $temp/xtouch-arm64 tap $x $y');
    await Future<void>.delayed(const Duration(milliseconds: 700));
    return screen();
  }

  Future<Map<String, String>> active() => _listFiles(_active);
  Future<Map<String, String>> staged() => _listFiles(_stage);
  Future<String> identity() async {
    final binary = await ssh('${guard}sha256sum VST/synthyboy-arm64.so');
    return digest([...utf8.encode(host), 0, ...binary]);
  }

  Future<PluginFiles> readResources() async {
    final data = await ssh('${guard}cd "$_active" && tar -cf - .');
    final files = <String, Uint8List>{};
    for (final item in TarDecoder().decodeBytes(data)) {
      if (!item.isFile) continue;
      final name = item.name.replaceFirst(RegExp(r'^\./'), '');
      if (!deviceName(name) && name != 'browser_images/soundsmode.png') {
        throw CoreError('Unsupported file in XL skin: $name. Backup stopped.');
      }
      if (files.containsKey(name) || files.length >= 2048) {
        throw const CoreError('Unexpected XL archive.');
      }
      files[name] = item.readBytes()!;
    }
    return files;
  }

  Future<Map<String, String>> _listFiles(String folder) async =>
      inventory(utf8.decode(await ssh('${guard}cd "$folder"\n$_list')));
  Future<PluginFiles> changes(PluginFiles source, Map<String, String> installed) async {
    final current = <String, Uint8List>{};
    final raw = await ssh('${guard}cd "$_active" && tar -cf - ./*.json');
    for (final file in TarDecoder().decodeBytes(raw)) {
      if (file.isFile) current[file.name.replaceFirst(RegExp(r'^\./'), '')] = file.readBytes()!;
    }
    final result = delta(source, installed, current);
    for (final e in result.entries) {
      if (e.key.endsWith('.png')) await normalizeArtwork(e.value);
    }
    return result;
  }

  Future<void> stage(PluginFiles changes, {Set<String> remove = const {}}) async {
    if (remove.any((n) => !deviceName(n) || !n.endsWith('.png') || protectedArt(n))) {
      throw const CoreError('Unsafe restore request.');
    }
    final cleanup = remove.map((name) => "rm -f './$name'").join('\n');
    final tar = Archive();
    for (final e in changes.entries) {
      tar.add(ArchiveFile.bytes(e.key, e.value));
    }
    final hashes = changes.entries.map((e) => '${sha256.convert(e.value)}  ${e.key}').join('\n');
    await ssh('''${guard}if ! test -d $_workspace; then
  mkdir $_workspace
  echo studio-xl-v1 > $_workspace/owner
fi
test "\$(cat $_workspace/owner)" = studio-xl-v1
test ! -e $_stage
mkdir $_stage
cp -R "$_active/." $_stage/
cd $_stage
$cleanup
tar -xf -
${hashes.isEmpty ? 'true' : "sha256sum -c - <<'HASHES'\n$hashes\nHASHES"}
''', TarEncoder().encodeBytes(tar));
  }

  Future<void> swap() async {
    // All moves stay on one volume. A dropped connection never deletes the last good tree.
    const candidate = _stage;
    await ssh('''${guard}test -f "$candidate/TUI.json"
test ! -e $_swap
mv "$_active" $_swap
if ! mv "$candidate" "$_active"; then mv $_swap "$_active"; exit 1; fi
if test -d $_backup; then mv $_backup $_stage; fi
mv $_swap $_backup
if test -d $_stage; then rm -rf $_stage; fi
''');
  }

  Future<void> recover() async {
    await ssh('''${guard}test ! -L "$_active"
test ! -L $_workspace
if ! test -e $_workspace; then exit 0; fi
test "\$(cat $_workspace/owner)" = studio-xl-v1
for d in $_stage $_backup $_swap; do test ! -L "\$d"; done
if test -d $_swap; then
  if ! test -d "$_active"; then mv $_swap "$_active"
  else
    if test -d $_backup; then test ! -e $_stage; mv $_backup $_stage; fi
    mv $_swap $_backup
  fi
fi
test -f "$_active/TUI.json"
if test -d $_stage; then rm -rf $_stage; fi
''');
  }
}

// A pipe closes even if Studio quits inside a confirmation dialog. Allow
// the last SSH operation to time out before releasing an abandoned lease.
Future<Process> acquireXlLock(Directory tools) async {
  final lease = await Process.start('/bin/sh', [
    '-c',
    r'''
lock="$1/DEVICE-LOCK-XL"
/bin/mkdir "$lock" || exit 1
cd "$lock" || exit 1
echo ready
if ! read -r done; then /bin/sleep 65; fi
test . -ef "$lock" && /bin/rmdir "$lock"
''',
    'studio-xl',
    tools.absolute.path,
  ]);
  unawaited(lease.stderr.drain<void>());
  if (await lease.stdout.isEmpty) {
    await lease.stdin.close();
    throw const CoreError(
      'XL busy or tools folder read-only. After an interrupted session, retry in 65 seconds.',
    );
  }
  return lease;
}

Future<void> releaseXlLock(Process lease) async {
  lease.stdin.writeln('release');
  await lease.stdin.close();
  if (await lease.exitCode != 0) throw const CoreError('Check the XL lock in the tools folder.');
}
