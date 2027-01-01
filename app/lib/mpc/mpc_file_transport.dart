// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:dartssh2/dartssh2.dart';
import 'package:path/path.dart' as p;

import '../core/lossless_json.dart' show CoreError;
import '../core/studio_log.dart';
import 'lan_device.dart';
import 'lan_sessions.dart';
import 'mpc_plugin_guard.dart';
import 'mpc_remote_models.dart';

// ---------------------------------------------------------------------------
// Device lookup, transport mode and error formatting
// ---------------------------------------------------------------------------

MpcLanDevice requireMpcDevice(String endpoint) {
  final target = endpoint.trim().toLowerCase();
  for (final session in sessions) {
    if (session.address.endpoint == target && !session.device.isClosed) {
      return session.device;
    }
  }
  final active = activeSession;
  if (active != null && active.address.endpoint == target && !active.device.isClosed) {
    return active.device;
  }
  throw const CoreError('MPC is not connected. Connect to the device first.');
}

class _TransportState {
  MpcTransportMode mode = MpcTransportMode.unknown;
  SftpClient? sftp;

  /// The client being opened, so that concurrent first calls share it.
  Future<SftpClient?>? opening;
}

/// A listing or a stat answers quickly; a transfer step gets longer.
const _sftpBrowseTimeout = Duration(seconds: 30);
const _sftpTimeout = Duration(seconds: 60);

final Expando<_TransportState> _states = Expando<_TransportState>('mpc-transport');

_TransportState _stateOf(MpcLanDevice device) => _states[device] ??= _TransportState();

/// Returns a cached SFTP client, or `null` to use the plain SSH shell transport. An MPC that has
/// no SFTP subsystem (Dropbear without `sftp-server`) stays on the shell for the rest of the
/// session; a slow or broken link does not decide that.
Future<SftpClient?> _sftpFor(MpcLanDevice device) async {
  final state = _stateOf(device);
  if (state.mode == MpcTransportMode.sshFallback) return null;
  final cached = state.sftp;
  if (cached != null && !device.isClosed) return cached;
  return state.opening ??= _openSftp(device, state).whenComplete(() => state.opening = null);
}

Future<SftpClient?> _openSftp(MpcLanDevice device, _TransportState state) async {
  try {
    final client = await device.openSftp();
    state.sftp = client;
    state.mode = MpcTransportMode.sftp;
    return client;
  } catch (error) {
    state.sftp = null;
    if (error is! TimeoutException && !device.isClosed) state.mode = MpcTransportMode.sshFallback;
    StudioLog.warn('remote', 'SFTP unavailable, using SSH shell transport: $error');
    return null;
  }
}

void _dropSftp(MpcLanDevice device) {
  final state = _stateOf(device);
  final old = state.sftp;
  state.sftp = null;
  if (old != null) {
    try {
      old.close();
    } catch (_) {}
  }
}

MpcTransportMode getMpcTransportMode(String endpoint) {
  try {
    return _stateOf(requireMpcDevice(endpoint)).mode;
  } catch (_) {
    return MpcTransportMode.unknown;
  }
}

Future<MpcTransportMode> probeMpcTransport(String endpoint) async {
  final device = requireMpcDevice(endpoint);
  await _sftpFor(device);
  return _stateOf(device).mode;
}

final RegExp _badNameChars = RegExp(r'[\\:*?"<>|]');

/// Turns low-level failures into actionable English messages.
CoreError formatMpcRemoteError(Object error, {String? action, String? target, String? host}) {
  final what = action ?? 'The operation';
  final where = target == null ? '' : ' ("$target")';
  final raw = error is CoreError ? error.message : error.toString();
  final lower = raw.toLowerCase();

  String done(String cause, [String? hint]) =>
      '$what$where failed: $cause${hint == null ? '' : ' $hint'}';

  if (lower.contains('no space left') || lower.contains('enospc') || lower.contains('disk full')) {
    return CoreError(
      done(
        'the MPC drive is full.',
        'Free up space on that drive (delete unused samples or projects) or choose another drive.',
      ),
    );
  }
  if (lower.contains('read-only file system') || lower.contains('erofs')) {
    return CoreError(
      done(
        'the drive is read-only.',
        'If this is an SD card, check its physical write-protect switch. Otherwise try another drive.',
      ),
    );
  }
  if (lower.contains('permission denied') ||
      lower.contains('eacces') ||
      lower.contains('operation not permitted')) {
    return CoreError(
      done(
        'permission denied.',
        'Work inside the user drives (NVMe, SD Card, USB, Internal) and make sure the file is not locked by the MPC app.',
      ),
    );
  }
  if (lower.contains('no such file') || lower.contains('enoent')) {
    return CoreError(
      done(
        'the file or folder no longer exists on the MPC.',
        'Refresh the folder; it may have been moved or deleted on the device.',
      ),
    );
  }
  if (lower.contains('file exists') || lower.contains('already exists')) {
    return CoreError(
      done('an item with that name already exists.', 'Choose another name or delete the existing item first.'),
    );
  }
  if (error is SSHAuthError || lower.contains('authentication') || lower.contains('auth fail')) {
    return CoreError(
      done(
        'SSH sign-in was rejected.',
        'Check the SSH user (normally "root") and the password or key saved for this MPC.',
      ),
    );
  }
  if (error is SocketException ||
      error is TimeoutException ||
      lower.contains('connection refused') ||
      lower.contains('connection reset') ||
      lower.contains('broken pipe') ||
      lower.contains('connection closed') ||
      lower.contains('connection lost') ||
      lower.contains('host is unreachable') ||
      lower.contains('network is unreachable') ||
      lower.contains('timed out') ||
      lower.contains('timeout')) {
    return CoreError(
      done(
        'the MPC is not reachable.',
        'Make sure it is awake in Standalone mode, on the same Wi-Fi/Ethernet network as this device, '
        'and that Developer Mode (SSH) is enabled in the MPC Preferences. Then reconnect.',
      ),
    );
  }
  if (error is CoreError) return error;
  if (error is SftpError || error is SSHError) {
    return CoreError(done(raw.trim()));
  }
  return CoreError(done(raw.trim()));
}

Future<T> _guard<T>(String action, String endpoint, Future<T> Function() body, {String? target}) async {
  try {
    return await body();
  } on MpcTransferCancelled {
    rethrow;
  } catch (error) {
    if (error is CoreError && error.message == 'Transfer cancelled.') {
      throw const MpcTransferCancelled();
    }
    throw formatMpcRemoteError(error, action: action, target: target, host: endpoint);
  }
}

// ---------------------------------------------------------------------------
// Path and name safety
// ---------------------------------------------------------------------------

String _q(String text) => "'${text.replaceAll("'", "'\"'\"'")}'";

final Set<String> _discoveredDriveRoots = <String>{};

bool _isSystemPath(String path) {
  const blockedPrefixes = [
    '/bin',
    '/boot',
    '/dev',
    '/etc',
    '/lib',
    '/lib64',
    '/opt',
    '/proc',
    '/root',
    '/sbin',
    '/sys',
    '/tmp',
    '/usr',
    '/var',
  ];
  for (final prefix in blockedPrefixes) {
    if (path == prefix || path.startsWith('$prefix/')) return true;
  }
  if (path == '/run' || (path.startsWith('/run/') && !path.startsWith('/run/media/'))) return true;
  return false;
}

bool _isAllowedUserPath(String path) {
  if (!path.startsWith('/') || path.contains('\x00')) return false;
  final parts = path.split('/').where((s) => s.isNotEmpty).toList();
  if (parts.isEmpty || parts.contains('..') || parts.contains('.')) return false;
  if (_isSystemPath(path)) return false;
  for (final root in _discoveredDriveRoots) {
    if (path == root || path.startsWith('$root/')) return true;
  }
  const single = {'sdcard', 'nvme', 'internal'};
  if (single.contains(parts.first)) return true;
  if (parts.first.startsWith('usb') ||
      parts.first.startsWith('sata') ||
      parts.first.startsWith('ssd') ||
      parts.first.startsWith('hdd')) {
    return true;
  }
  if (const {'media', 'mnt'}.contains(parts.first) && parts.length >= 2) return true;
  if (parts.length >= 3 && parts[0] == 'run' && parts[1] == 'media') return true;
  return false;
}

bool _isMountRoot(String path) {
  if (_discoveredDriveRoots.contains(path)) return true;
  final parts = path.split('/').where((s) => s.isNotEmpty).toList();
  if (parts.isEmpty) return true;
  if (const {'sdcard', 'nvme', 'internal'}.contains(parts.first) ||
      parts.first.startsWith('usb') ||
      parts.first.startsWith('sata') ||
      parts.first.startsWith('ssd') ||
      parts.first.startsWith('hdd')) {
    return parts.length < 2;
  }
  if (parts[0] == 'run' && parts.length >= 2 && parts[1] == 'media') return parts.length < 4;
  return parts.length < 3;
}

String _requirePath(String path) {
  if (!_isAllowedUserPath(path)) {
    throw const CoreError(
      'That location is outside the MPC user drives. Only NVMe, SD Card, USB and Internal storage can be used.',
    );
  }
  return path;
}

String _requireEditable(String path) {
  _requirePath(path);
  if (_isMountRoot(path)) {
    throw const CoreError('A whole drive cannot be changed. Open the drive and choose a file or folder inside it.');
  }
  return path;
}

void validateMpcName(String name) {
  final trimmed = name.trim();
  if (trimmed.isEmpty || trimmed == '.' || trimmed == '..' || trimmed.contains('/') || trimmed.contains('\x00')) {
    throw const CoreError('Enter a valid file or folder name without slashes.');
  }
  final bad = _badNameChars.firstMatch(trimmed);
  if (bad != null) {
    throw CoreError(
      'The name "$trimmed" contains "${bad.group(0)}", which MPC drives (exFAT/FAT) do not allow. Remove or replace that character.',
    );
  }
}

String mpcDriveLabel(String path) {
  final parts = path.split('/').where((s) => s.isNotEmpty).toList();
  if (parts.isEmpty) return 'MPC';
  return switch (parts.first) {
    'sdcard' => 'SD Card',
    'nvme' => 'NVMe',
    'internal' => 'Internal',
    'media' || 'mnt' when parts.length >= 2 => parts.last,
    'run' when parts.length >= 3 && parts[1] == 'media' => parts.last,
    _ => parts.last,
  };
}

// ---------------------------------------------------------------------------
// Shell scripts
// ---------------------------------------------------------------------------

const String _shHeader = r'''
fail() { printf 'Studio: %s\n' "$*" >&2; exit 1; }
run() { out=$("$@" </dev/null 2>&1) || { out=$(printf '%s' "$out" | tr '\n' ' '); fail "$out"; }; }
''';

Future<Uint8List> _shell(
  MpcLanDevice device,
  String body, {
  Duration timeout = const Duration(minutes: 2),
  int limit = 64 * 1024,
}) => device.runShell(
  'sh -s',
  input: Uint8List.fromList(utf8.encode('$_shHeader\n$body\n')),
  limit: limit,
  operationTimeout: timeout,
);

Future<String> _shellText(
  MpcLanDevice device,
  String body, {
  Duration timeout = const Duration(seconds: 30),
  int limit = 8 * 1024 * 1024,
}) async => utf8.decode(await _shell(device, body, timeout: timeout, limit: limit), allowMalformed: true);

// ---------------------------------------------------------------------------
// Installed plug-ins
// ---------------------------------------------------------------------------

final _pluginChanges = <MpcLanDevice, Future<void>>{};

/// Runs [change], which modifies [paths]. Where that touches an installed plug-in while the MPC
/// application runs, the application is stopped for the change, if the user agrees.
Future<T> _changingPlugins<T>(
  String endpoint,
  MpcLanDevice device,
  Iterable<String> paths,
  Future<T> Function() change,
) async {
  final entries = pluginEntries(paths);
  if (entries.isEmpty) return change();
  // One at a time, so that no change restarts the application under another one.
  final previous = _pluginChanges[device] ?? Future<void>.value();
  final done = Completer<void>();
  _pluginChanges[device] = done.future;
  try {
    await previous;
    final listed = await _shellText(device, '''
pidof MPC >/dev/null 2>&1 || exit 0
for entry in ${entries.map(_q).join(' ')}; do
  [ -e "\$entry" ] && printf '%s\\n' "\$entry"
done
true
''');
    final installed = [
      for (final line in const LineSplitter().convert(listed))
        if (line.isNotEmpty) line,
    ];
    if (installed.isEmpty) return await change();
    if (await mpcStopConsent?.call(endpoint, installed) != true) {
      throw const CoreError(
        'Nothing was changed: an installed plug-in cannot be modified while the MPC application runs.',
      );
    }
    Future<bool> start() async {
      try {
        await _shell(device, 'run systemctl start acvs', timeout: const Duration(minutes: 1));
        return true;
      } catch (error) {
        StudioLog.warn('remote', 'Could not start the MPC application again: $error');
        return false;
      }
    }

    try {
      await _shell(device, '''
run systemctl stop acvs
n=0
while pidof MPC >/dev/null 2>&1; do
  n=\$((n+1))
  [ "\$n" -lt 30 ] || fail 'The MPC application did not stop, so nothing was changed.'
  sleep 1
done
''', timeout: const Duration(minutes: 1));
    } catch (error) {
      // The application may be down already, for example when the link dropped after the stop.
      if (await start()) rethrow;
      throw CoreError('$error The MPC application did not start again. Restart the MPC.');
    }
    final T result;
    try {
      result = await change();
    } catch (error) {
      if (await start()) rethrow;
      throw CoreError('$error The MPC application did not start again. Restart the MPC.');
    }
    if (!await start()) {
      throw const CoreError(
        'The change was made, but the MPC application did not start again. Restart the MPC.',
      );
    }
    return result;
  } finally {
    done.complete();
    if (identical(_pluginChanges[device], done.future)) _pluginChanges.remove(device);
  }
}

// ---------------------------------------------------------------------------
// Browsing
// ---------------------------------------------------------------------------

Future<List<MpcDrive>> listMpcDrives(String endpoint) => _guard('Listing MPC drives', endpoint, () async {
  final device = requireMpcDevice(endpoint);
  final raw = await _shellText(device, r'''
seen=' '
emit_drive() {
  drive="$1"
  fs_hint="$2"
  [ -d "$drive" ] || return 0
  entry=$(stat -c '%d:%i' "$drive" 2>/dev/null) || entry=
  if [ -n "$entry" ]; then
    case "$seen" in *" $entry "*) return 0 ;; esac
    seen="$seen$entry "
  fi
  total=$(df -Pk "$drive" 2>/dev/null | awk 'NR==2{print $2}')
  free=$(df -Pk "$drive" 2>/dev/null | awk 'NR==2{print $4}')
  fs=$(df -T "$drive" 2>/dev/null | awk 'NR==2{print $2}')
  [ -n "$fs" ] || fs="$fs_hint"
  printf '%s\t%s\t%s\t%s\n' "$drive" "${total:-0}" "${free:-0}" "$fs"
}

if [ -r /proc/mounts ]; then
  while IFS=' ' read -r dev mp fstype _rest; do
    case "$fstype" in
      proc|sysfs|tmpfs|devtmpfs|devpts|cgroup|cgroup2|squashfs|overlay|debugfs|tracefs|securityfs|pstore|configfs|fusectl|ramfs|autofs|rpc_pipefs|mqueue|hugetlbfs|binfmt_misc|efivarfs|bpf|nsfs|selinuxfs|pipefs|sockfs|anon_inodefs)
        continue
        ;;
    esac
    mp=$(printf '%b' "$mp")
    case "$mp" in
      /|/boot|/boot/*|/dev|/dev/*|/proc|/proc/*|/sys|/sys/*|/usr|/usr/*|/var|/var/*|/etc|/etc/*|/lib|/lib/*|/lib64|/lib64/*|/bin|/bin/*|/sbin|/sbin/*|/opt|/opt/*|/root|/root/*|/tmp|/tmp/*|/snap/*|/overlay/*|/home|/factory|/factory/*|/media/acvs-content|/media/acvs-content/*)
        continue
        ;;
      /run/media/*)
        ;;
      /run|/run/*)
        continue
        ;;
    esac
    emit_drive "$mp" "$fstype"
  done < /proc/mounts
fi

root_dev=$(stat -c '%d' / 2>/dev/null) || root_dev=
for drive in /sdcard /nvme /internal /media/* /media/*/* /mnt/* /mnt/*/* /run/media/* /run/media/*/*; do
  [ -d "$drive" ] || continue
  parent_dev=$(stat -c '%d' "$(dirname "$drive")" 2>/dev/null) || parent_dev=
  d_dev=$(stat -c '%d' "$drive" 2>/dev/null) || d_dev=
  [ -n "$d_dev" ] && [ -n "$parent_dev" ] && [ "$d_dev" != "$parent_dev" ] || continue
  [ -z "$root_dev" ] || [ "$d_dev" != "$root_dev" ] || continue
  emit_drive "$drive" ""
done
''', timeout: const Duration(seconds: 15));
  final drives = <MpcDrive>[];
  for (final line in const LineSplitter().convert(raw)) {
    if (line.trim().isEmpty) continue;
    final cols = line.split('\t');
    final path = cols[0].trim();
    if (path.isEmpty || _isSystemPath(path)) continue;
    _discoveredDriveRoots.add(path);
    if (!_isAllowedUserPath(path)) continue;
    final total = cols.length > 1 ? int.tryParse(cols[1]) : null;
    final free = cols.length > 2 ? int.tryParse(cols[2]) : null;
    final fs = cols.length > 3 && cols[3].trim().isNotEmpty ? cols[3].trim() : null;
    drives.add(
      MpcDrive(
        path: path,
        label: mpcDriveLabel(path),
        totalBytes: total != null && total > 0 ? total * 1024 : null,
        freeBytes: free != null && total != null && total > 0 ? free * 1024 : null,
        fsType: fs,
      ),
    );
  }
  return drives;
});

/// Resolves the best default directory to open on the MPC (preferring the user's
/// project folder such as `MPC Documents/Projects` or `Projects`).
Future<({String root, String dir})?> resolveMpcStartDir(String endpoint, List<MpcDrive> drives) =>
    _guard('Finding MPC project folder', endpoint, () async {
      if (drives.isEmpty) return null;
      final device = requireMpcDevice(endpoint);
      final quotedDrives = drives.map((d) => _q(d.path)).join(' ');
      final raw = await _shellText(
        device,
        '''
for d in $quotedDrives; do
  for sub in "MPC Documents/Projects" "Projects" "MPC Documents"; do
    if [ -d "\$d/\$sub" ]; then
      printf '%s\\t%s\\n' "\$d" "\$d/\$sub"
      exit 0
    fi
  done
done
''',
        timeout: const Duration(seconds: 10),
      );
      for (final line in const LineSplitter().convert(raw)) {
        final cols = line.split('\t');
        if (cols.length >= 2 && cols[0].isNotEmpty && cols[1].isNotEmpty) {
          return (root: cols[0], dir: cols[1]);
        }
      }
      return (root: drives.first.path, dir: drives.first.path);
    });

int _compareEntries(MpcFileEntry a, MpcFileEntry b) {
  if (a.isDirectory != b.isDirectory) return a.isDirectory ? -1 : 1;
  return a.name.toLowerCase().compareTo(b.name.toLowerCase());
}

MpcFileEntry? _parseStatLine(String dir, String line) {
  final tab = line.indexOf('\t');
  if (tab <= 0) return null;
  final name = line.substring(tab + 1);
  if (name.isEmpty) return null;
  final head = line.substring(0, tab).trim().split(RegExp(r'\s+'));
  if (head.length < 3) return null;
  final mtime = int.tryParse(head.last) ?? 0;
  final size = int.tryParse(head[head.length - 2]) ?? 0;
  final type = head.sublist(0, head.length - 2).join(' ');
  return MpcFileEntry(
    name: name,
    remotePath: dir == '/' ? '/$name' : p.posix.join(dir, name),
    isDirectory: type.contains('directory'),
    sizeBytes: size,
    modifiedEpochSec: mtime,
  );
}

Future<List<MpcFileEntry>> searchMpcDirectory(
  String endpoint,
  String directoryPath,
  String query, {
  String? extension,
  int? minBytes,
  bool includeHidden = false,
}) => _guard('Searching folder', endpoint, () async {
  _requirePath(directoryPath);
  final device = requireMpcDevice(endpoint);
  final q = query.trim().toLowerCase();
  final ext = (extension ?? '').trim().toLowerCase().replaceFirst('.', '');
  final minSize = minBytes ?? 0;
  final raw = await _shellText(
    device,
    '''
dir=${_q(directoryPath)}
find "\$dir" -maxdepth 6 2>/dev/null | head -n 1500 | while IFS= read -r item; do
  [ "\$item" = "\$dir" ] && continue
  stat -c '%F %s %Y\t%n' "\$item" 2>/dev/null || true
done
''',
    timeout: const Duration(seconds: 20),
  );
  final results = <MpcFileEntry>[];
  for (final line in const LineSplitter().convert(raw)) {
    final tab = line.indexOf('\t');
    if (tab <= 0) continue;
    final fullPath = line.substring(tab + 1);
    if (fullPath.isEmpty) continue;
    final name = p.posix.basename(fullPath);
    if (!includeHidden && name.startsWith('.')) continue;
    final head = line.substring(0, tab).trim().split(RegExp(r'\s+'));
    if (head.length < 3) continue;
    final mtime = int.tryParse(head.last) ?? 0;
    final size = int.tryParse(head[head.length - 2]) ?? 0;
    final isDir = head.sublist(0, head.length - 2).join(' ').contains('directory');
    if (q.isNotEmpty && !name.toLowerCase().contains(q)) continue;
    if (ext.isNotEmpty && (isDir || p.posix.extension(name).toLowerCase() != '.$ext')) continue;
    if (minSize > 0 && (isDir || size < minSize)) continue;
    results.add(
      MpcFileEntry(
        name: name,
        remotePath: fullPath,
        isDirectory: isDir,
        sizeBytes: size,
        modifiedEpochSec: mtime,
      ),
    );
  }
  return results..sort(_compareEntries);
});

Future<List<MpcFileEntry>> listMpcDirectory(String endpoint, String directoryPath) =>
    _guard('Opening the folder', endpoint, () async {
      _requirePath(directoryPath);
      final device = requireMpcDevice(endpoint);
      final sftp = await _sftpFor(device);
      if (sftp != null) {
        try {
          final items = await sftp.listdir(directoryPath).timeout(_sftpBrowseTimeout);
          final entries = <MpcFileEntry>[];
          for (final item in items) {
            final name = item.filename;
            if (name == '.' || name == '..') continue;
            entries.add(
              MpcFileEntry(
                name: name,
                remotePath: p.posix.join(directoryPath, name),
                isDirectory: item.attr.isDirectory,
                sizeBytes: item.attr.size ?? 0,
                modifiedEpochSec: item.attr.modifyTime ?? 0,
              ),
            );
          }
          return entries..sort(_compareEntries);
        } catch (error) {
          if (error is SftpStatusError && error.code == SftpStatusCode.noSuchFile) rethrow;
          _dropSftp(device);
          StudioLog.warn('remote', 'SFTP listing failed, retrying over SSH: $error');
        }
      }
      final raw = await _shellText(device, '''
cd ${_q(directoryPath)} 2>/dev/null || fail 'No such file or directory'
for f in * .[!.]* ..?*; do
  [ -e "\$f" ] || continue
  t=\$(stat -L -c '%F %s %Y' -- "\$f" 2>/dev/null) || continue
  printf '%s\\t%s\\n' "\$t" "\$f"
done
''', limit: 16 * 1024 * 1024);
      final entries = <MpcFileEntry>[
        for (final line in const LineSplitter().convert(raw))
          if (_parseStatLine(directoryPath, line) case final entry?) entry,
      ];
      return entries..sort(_compareEntries);
    }, target: p.posix.basename(directoryPath));

Future<MpcFileEntry?> statMpcEntry(String endpoint, String remotePath) =>
    _guard('Checking the file', endpoint, () async {
      _requirePath(remotePath);
      final device = requireMpcDevice(endpoint);
      final sftp = await _sftpFor(device);
      if (sftp != null) {
        try {
          final attr = await sftp.stat(remotePath).timeout(_sftpBrowseTimeout);
          return MpcFileEntry(
            name: p.posix.basename(remotePath),
            remotePath: remotePath,
            isDirectory: attr.isDirectory,
            sizeBytes: attr.size ?? 0,
            modifiedEpochSec: attr.modifyTime ?? 0,
          );
        } catch (error) {
          if (error is SftpStatusError && error.code == SftpStatusCode.noSuchFile) return null;
          _dropSftp(device);
        }
      }
      final raw = await _shellText(device, '''
t=\$(stat -L -c '%F %s %Y' -- ${_q(remotePath)} 2>/dev/null) || exit 0
printf '%s\\t%s\\n' "\$t" ${_q(p.posix.basename(remotePath))}
''', limit: 4096);
      final line = const LineSplitter().convert(raw).firstOrNull;
      if (line == null) return null;
      final parsed = _parseStatLine(p.posix.dirname(remotePath), line);
      return parsed == null
          ? null
          : MpcFileEntry(
              name: parsed.name,
              remotePath: remotePath,
              isDirectory: parsed.isDirectory,
              sizeBytes: parsed.sizeBytes,
              modifiedEpochSec: parsed.modifiedEpochSec,
            );
    });

/// Best effort: which of [paths] does the running MPC application hold open? A folder counts
/// when a file below it is open. One command for all of them, so that a large selection does not
/// run out of SSH channels.
Future<Set<String>> checkMpcOpenFiles(String endpoint, List<String> paths) async {
  try {
    paths.forEach(_requirePath);
    final device = requireMpcDevice(endpoint);
    final checks = [
      for (final path in paths)
        'printf \'%s\\n\' "\$open" | grep -q -x -F -e ${_q(path)} -e ${_q('$path (deleted)')} '
            '|| printf \'%s\\n\' "\$open" | grep -q -F -- ${_q('$path/')} '
            '&& printf \'%s\\n\' ${_q(path)}',
    ];
    final out = await _shellText(device, '''
pid=\$(pidof MPC 2>/dev/null | cut -d' ' -f1)
[ -n "\$pid" ] || exit 0
open=\$(ls -l /proc/\$pid/fd 2>/dev/null | sed -n 's/^.* -> //p')
${checks.join('\n')}
true
''', timeout: const Duration(seconds: 10), limit: 256 * 1024);
    return const LineSplitter().convert(out).toSet();
  } catch (error) {
    StudioLog.warn('remote', 'Could not check for open files: $error');
    return const {};
  }
}

// ---------------------------------------------------------------------------
// Structure changes (all through the shell so errors stay readable)
// ---------------------------------------------------------------------------

String _projectDataSibling(String xpjPath) {
  final dir = p.posix.dirname(xpjPath);
  final base = p.posix.basenameWithoutExtension(xpjPath);
  return p.posix.join(dir, '${base}_[ProjectData]');
}

bool _isXpj(String path) => path.toLowerCase().endsWith('.xpj');

Future<void> createMpcDirectory(String endpoint, String parentDir, String folderName) =>
    _guard('Creating the folder', endpoint, () async {
      _requirePath(parentDir);
      validateMpcName(folderName);
      final device = requireMpcDevice(endpoint);
      final path = p.posix.join(parentDir, folderName.trim());
      await _changingPlugins(endpoint, device, [path], () => _shell(device, '''
[ -e ${_q(path)} ] && fail 'File exists'
run mkdir -- ${_q(path)}
sync
''', timeout: const Duration(seconds: 20)));
    }, target: folderName.trim());

Future<void> renameMpcEntry(
  String endpoint,
  String remotePath,
  String newName, {
  bool includeProjectData = false,
}) => _guard('Renaming', endpoint, () async {
  _requireEditable(remotePath);
  validateMpcName(newName);
  final name = newName.trim();
  final parent = p.posix.dirname(remotePath);
  final target = p.posix.join(parent, name);
  if (target == remotePath) return;
  final device = requireMpcDevice(endpoint);
  final buffer = StringBuffer('''
rn() {
  s="\$1"; d="\$2"
  if [ -e "\$d" ]; then
    if [ "\$(stat -c %d:%i -- "\$s")" = "\$(stat -c %d:%i -- "\$d")" ]; then
      t="\$(dirname "\$s")/.tuiskindeck_rn_\$\$"
      run mv -- "\$s" "\$t"
      run mv -- "\$t" "\$d"
    else
      fail 'File exists'
    fi
  else
    run mv -- "\$s" "\$d"
  fi
}
[ -e ${_q(remotePath)} ] || fail 'No such file or directory'
rn ${_q(remotePath)} ${_q(target)}
''');
  final changed = [remotePath, target];
  if (includeProjectData && _isXpj(remotePath)) {
    final oldData = _projectDataSibling(remotePath);
    final newData = _projectDataSibling(target);
    buffer.writeln('[ -d ${_q(oldData)} ] && rn ${_q(oldData)} ${_q(newData)}');
    changed.addAll([oldData, newData]);
  }
  buffer.writeln('sync');
  await _changingPlugins(
    endpoint,
    device,
    changed,
    () => _shell(device, buffer.toString(), timeout: const Duration(minutes: 1)),
  );
}, target: p.posix.basename(remotePath));

/// Two items that land on the same name would replace each other. MPC drives ignore case.
void _rejectSameTargets(List<String> targets) {
  final seen = <String>{};
  for (final target in targets) {
    if (!seen.add(target.toLowerCase())) {
      throw CoreError(
        'Two of the selected items are named "${p.posix.basename(target)}". Do them one at a time.',
      );
    }
  }
}

List<String> _expandWithProjectData(List<MpcFileEntry> entries, bool include) {
  final paths = <String>[];
  for (final entry in entries) {
    _requireEditable(entry.remotePath);
    paths.add(entry.remotePath);
  }
  if (include) {
    for (final entry in entries) {
      if (!entry.isDirectory && _isXpj(entry.remotePath)) {
        final data = _projectDataSibling(entry.remotePath);
        if (!paths.contains(data)) paths.add(data);
      }
    }
  }
  return paths;
}

Future<void> moveMpcEntries(
  String endpoint,
  List<MpcFileEntry> entries,
  String destinationDir, {
  bool includeProjectData = false,
}) => _guard('Moving', endpoint, () async {
  _requirePath(destinationDir);
  if (entries.isEmpty) return;
  final paths = _expandWithProjectData(entries, includeProjectData);
  final mainCount = entries.length;
  final device = requireMpcDevice(endpoint);
  // Every destination is checked before the first move, so a clash cannot leave a project
  // without its data folder or a selection half moved.
  final checks = StringBuffer();
  final moves = StringBuffer();
  final changed = <String>[];
  _rejectSameTargets([for (final path in paths) p.posix.basename(path)]);
  for (var i = 0; i < paths.length; i++) {
    final src = paths[i];
    final dst = p.posix.join(destinationDir, p.posix.basename(src));
    if (dst == src) continue;
    if (destinationDir == src || destinationDir.startsWith('$src/')) {
      throw CoreError('A folder cannot be moved into itself ("${p.posix.basename(src)}").');
    }
    changed.addAll([src, dst]);
    final optional = i >= mainCount;
    final exists = _q('"${p.posix.basename(dst).replaceAll('"', '')}" already exists in the destination (File exists)');
    if (optional) {
      checks.writeln('if [ -e ${_q(src)} ] && [ -e ${_q(dst)} ]; then fail $exists; fi');
      moves.writeln('if [ -e ${_q(src)} ]; then run mv -- ${_q(src)} ${_q(dst)}; fi');
    } else {
      checks.writeln("[ -e ${_q(src)} ] || fail 'No such file or directory'");
      checks.writeln('[ -e ${_q(dst)} ] && fail $exists');
      moves.writeln('run mv -- ${_q(src)} ${_q(dst)}');
    }
  }
  await _changingPlugins(
    endpoint,
    device,
    changed,
    () => _shell(device, '$checks${moves}sync\n', timeout: const Duration(minutes: 10)),
  );
});

Future<void> copyMpcEntries(String endpoint, List<MpcFileEntry> entries, String destinationDir) =>
    _guard('Copying', endpoint, () async {
      _requirePath(destinationDir);
      if (entries.isEmpty) return;
      final device = requireMpcDevice(endpoint);
      final script = StringBuffer();
      final changed = <String>[];
      for (final entry in entries) {
        _requirePath(entry.remotePath);
        final src = entry.remotePath;
        var name = p.posix.basename(src);
        if (p.posix.dirname(src) == destinationDir) {
          final ext = p.posix.extension(name);
          final stem = ext.isEmpty ? name : name.substring(0, name.length - ext.length);
          name = '$stem copy$ext';
        }
        if (entry.isDirectory && (destinationDir == src || destinationDir.startsWith('$src/'))) {
          throw CoreError('A folder cannot be copied into itself ("${entry.name}").');
        }
        final dst = p.posix.join(destinationDir, name);
        changed.add(dst);
        script.writeln('[ -e ${_q(src)} ] || fail \'No such file or directory\'');
        script.writeln('[ -e ${_q(dst)} ] && fail \'File exists\'');
        script.writeln('run cp -R -- ${_q(src)} ${_q(dst)}');
      }
      script.writeln('sync');
      await _changingPlugins(
        endpoint,
        device,
        changed,
        () => _shell(device, script.toString(), timeout: const Duration(minutes: 20)),
      );
    });

Future<void> deleteMpcEntries(
  String endpoint,
  List<MpcFileEntry> entries, {
  bool includeProjectData = false,
}) => _guard('Deleting', endpoint, () async {
  if (entries.isEmpty) return;
  final paths = _expandWithProjectData(entries, includeProjectData);
  final device = requireMpcDevice(endpoint);
  final script = StringBuffer();
  for (final path in paths) {
    script.writeln('run rm -rf -- ${_q(path)}');
  }
  script.writeln('sync');
  await _changingPlugins(
    endpoint,
    device,
    paths,
    () => _shell(device, script.toString(), timeout: const Duration(minutes: 10)),
  );
});

// ---------------------------------------------------------------------------
// Originals kept before a file is processed
// ---------------------------------------------------------------------------

/// Shell script that copies [path] to the first free name next to it
/// (`kick_original.wav`, `kick_original_2.wav`, …) and prints that name. The
/// name is claimed with `noclobber`, so an existing file is never written over.
String keepOriginalScript(String path) {
  final ext = p.posix.extension(path);
  final stem = path.substring(0, path.length - ext.length);
  return '''
$_shHeader
src=${_q(path)}
stem=${_q('${stem}_original')}
ext=${_q(ext)}
[ -f "\$src" ] || fail 'No such file or directory'
dst="\$stem\$ext"
n=2
while [ -e "\$dst" ]; do dst="\${stem}_\$n\$ext"; n=\$((n + 1)); done
(set -C; : > "\$dst") 2>/dev/null || fail 'Could not create the copy'
if ! cp -- "\$src" "\$dst" || [ "\$(wc -c < "\$src")" -ne "\$(wc -c < "\$dst")" ]; then
  rm -f -- "\$dst"
  fail 'The copy failed (is the drive full?)'
fi
sync
printf '%s\\n' "\$dst"
''';
}

/// Keeps a copy of [remotePath] on the MPC and returns the copy's path.
Future<String> keepMpcOriginal(String endpoint, String remotePath) =>
    _guard('Keeping the original', endpoint, () async {
      _requireEditable(remotePath);
      final device = requireMpcDevice(endpoint);
      final out = await device.runShell(
        'sh -s',
        input: Uint8List.fromList(utf8.encode(keepOriginalScript(remotePath))),
        limit: 64 * 1024,
        operationTimeout: const Duration(minutes: 10),
      );
      return utf8.decode(out, allowMalformed: true).trim();
    }, target: p.posix.basename(remotePath));

/// Runs [body] with random access to one MPC file, for reading a few bytes of
/// it without downloading it.
Future<T> withMpcFileReader<T>(
  String endpoint,
  String remotePath,
  Future<T> Function(Future<Uint8List> Function(int offset, int length) read) body,
) async {
  _requirePath(remotePath);
  final device = requireMpcDevice(endpoint);
  final sftp = await _sftpFor(device);
  if (sftp != null) {
    final handle = await sftp.open(remotePath).timeout(_sftpTimeout);
    try {
      return await body(
        (offset, length) => handle.readBytes(offset: offset, length: length).timeout(_sftpTimeout),
      );
    } finally {
      await handle.close().timeout(_sftpTimeout);
    }
  }
  return body(
    (offset, length) => _shell(
      device,
      'tail -c +${offset + 1} -- ${_q(remotePath)} | head -c $length',
      timeout: const Duration(seconds: 20),
      limit: length + 1024,
    ),
  );
}

// ---------------------------------------------------------------------------
// Streaming transfers
// ---------------------------------------------------------------------------

typedef MpcProgressCallback = void Function(MpcTransferProgress progress);

class _Meter {
  _Meter({required this.bytesTotal, required this.filesTotal, this.onProgress});

  final int bytesTotal;
  final int filesTotal;
  final MpcProgressCallback? onProgress;
  final Stopwatch _clock = Stopwatch()..start();
  int bytesDone = 0;
  int filesDone = 0;
  String current = '';
  int _lastEmit = -1000;

  void add(int bytes) {
    bytesDone += bytes;
    _emit(false);
  }

  void file(String name) {
    current = name;
    _emit(true);
  }

  void fileDone() {
    filesDone++;
    _emit(true);
  }

  void finish() => _emit(true);

  void _emit(bool force) {
    final cb = onProgress;
    if (cb == null) return;
    final now = _clock.elapsedMilliseconds;
    if (!force && now - _lastEmit < 100) return;
    _lastEmit = now;
    final seconds = now / 1000.0;
    cb(
      MpcTransferProgress(
        bytesDone: bytesDone,
        bytesTotal: bytesTotal,
        filesDone: filesDone,
        filesTotal: filesTotal,
        currentName: current,
        bytesPerSecond: seconds > 0.2 ? bytesDone / seconds : 0,
      ),
    );
  }
}

void _checkCancel(BatchCancelToken? token) {
  if (token?.isCancelled ?? false) throw const MpcTransferCancelled();
}

class _LocalItem {
  const _LocalItem(this.localPath, this.relativePath, this.size, {this.isDirectory = false});
  final String localPath;
  final String relativePath;
  final int size;
  final bool isDirectory;
}

bool _skipLocalName(String name) => name == '.DS_Store' || name.startsWith('._') || name == 'Thumbs.db';

Future<List<_LocalItem>> _walkLocal(List<String> localPaths) async {
  final items = <_LocalItem>[];
  for (final path in localPaths) {
    final name = p.basename(path);
    if (_skipLocalName(name)) continue;
    validateMpcName(name);
    final type = await FileSystemEntity.type(path);
    if (type == FileSystemEntityType.directory) {
      items.add(_LocalItem(path, name, 0, isDirectory: true));
      await for (final entity in Directory(path).list(recursive: true, followLinks: false)) {
        final rel = p.relative(entity.path, from: p.dirname(path));
        final segments = p.split(rel);
        if (segments.any(_skipLocalName)) continue;
        for (final segment in segments) {
          validateMpcName(segment);
        }
        if (entity is Directory) {
          items.add(_LocalItem(entity.path, p.posix.joinAll(segments), 0, isDirectory: true));
        } else if (entity is File) {
          items.add(_LocalItem(entity.path, p.posix.joinAll(segments), await entity.length()));
        }
      }
    } else if (type == FileSystemEntityType.file) {
      items.add(_LocalItem(path, name, await File(path).length()));
    } else {
      throw CoreError('Could not read "$name" on this computer.');
    }
  }
  return items;
}

Stream<Uint8List> _localChunks(String path, BatchCancelToken? token) async* {
  await for (final chunk in File(path).openRead()) {
    _checkCancel(token);
    yield chunk is Uint8List ? chunk : Uint8List.fromList(chunk);
  }
}

/// `writeBytes` splits a block into 16 KB requests and sends them together, so the block size
/// sets how much is on the wire.
const _sftpBlock = 1024 * 1024;

/// Writes [source] to [handle] in order. Unlike [SftpFile.write] a failed write or a dead link
/// ends in an error here instead of a future that never completes.
Future<void> _writeSftp(SftpFile handle, Stream<Uint8List> source, _Meter meter) async {
  final block = BytesBuilder(copy: false);
  var offset = 0;

  Future<void> flush() async {
    if (block.isEmpty) return;
    final bytes = block.takeBytes();
    await handle.writeBytes(bytes, offset: offset).timeout(_sftpTimeout);
    offset += bytes.length;
    meter.add(bytes.length);
  }

  await for (final chunk in source) {
    block.add(chunk);
    if (block.length >= _sftpBlock) await flush();
  }
  await flush();
}

/// Replaces [remotePath] with the finished temporary file. Nothing is replaced unless the whole
/// file arrived: a dropped link or a cancel must not leave a shortened file behind.
Future<void> _commitUpload(MpcLanDevice device, String tmp, String remotePath, int size) => _shell(
  device,
  '''
got=\$(stat -c %s -- ${_q(tmp)} 2>/dev/null) || got=
[ "\$got" = $size ] || fail 'The upload was incomplete, so nothing was replaced.'
[ -d ${_q(remotePath)} ] && fail 'A folder with that name already exists'
run mv -f -- ${_q(tmp)} ${_q(remotePath)}
''',
  timeout: const Duration(seconds: 30),
);

Future<void> _uploadOne(
  MpcLanDevice device,
  String localPath,
  String remotePath,
  BatchCancelToken? token,
  _Meter meter,
) async {
  final tmp = '$remotePath.tuiskindeck.tmp';
  final sftp = await _sftpFor(device);
  meter.file(p.posix.basename(remotePath));
  try {
    final size = await File(localPath).length();
    if (sftp != null) {
      final handle = await sftp.open(
        tmp,
        mode: SftpFileOpenMode.create | SftpFileOpenMode.write | SftpFileOpenMode.truncate,
      );
      try {
        await _writeSftp(handle, _localChunks(localPath, token), meter);
      } finally {
        await handle.close().timeout(_sftpTimeout);
      }
    } else {
      final counted = _localChunks(localPath, token).map((chunk) {
        meter.add(chunk.length);
        return chunk;
      });
      await device.streamToRemote(
        'cat > ${_q(tmp)}',
        counted,
        finishTimeout: const Duration(minutes: 10),
      );
    }
    _checkCancel(token);
    await _commitUpload(device, tmp, remotePath, size);
  } catch (error) {
    if (sftp != null && error is! MpcTransferCancelled) {
      _dropSftp(device);
    }
    try {
      await _shell(device, 'rm -f -- ${_q(tmp)}', timeout: const Duration(seconds: 10));
    } catch (_) {}
    rethrow;
  }
}

/// Uploads files and whole folders into [targetDir]. Existing items with the
/// same name are replaced atomically.
Future<int> uploadLocalPathsToMpc({
  required String endpoint,
  required String targetDir,
  required List<String> localPaths,
  Future<void> Function(String source)? checkSource,
  MpcProgressCallback? onProgress,
  BatchCancelToken? cancelToken,
}) => _guard('Uploading', endpoint, () async {
  _requirePath(targetDir);
  final items = await _walkLocal(localPaths);
  if (items.isEmpty) return 0;
  // Every file and folder of the walk is checked before the first byte is sent.
  if (checkSource != null) {
    for (final item in items) {
      await checkSource(item.localPath);
    }
  }
  // Folders of the same name merge; two files on the same path would lose one of them.
  _rejectSameTargets([for (final item in items) if (!item.isDirectory) item.relativePath]);
  final folders = {for (final item in items) if (item.isDirectory) item.relativePath.toLowerCase()};
  for (final item in items) {
    if (!item.isDirectory && folders.contains(item.relativePath.toLowerCase())) {
      throw CoreError(
        'A selected file and folder are both named "${p.posix.basename(item.relativePath)}". '
        'Do them one at a time.',
      );
    }
  }
  final device = requireMpcDevice(endpoint);
  final files = items.where((i) => !i.isDirectory).toList();
  final meter = _Meter(
    bytesTotal: files.fold<int>(0, (sum, i) => sum + i.size),
    filesTotal: files.length,
    onProgress: onProgress,
  );
  var uploaded = 0;
  final targets = [for (final item in items) p.posix.join(targetDir, item.relativePath)];
  await _changingPlugins(endpoint, device, targets, () async {
    try {
      for (final item in items) {
        _checkCancel(cancelToken);
        final remote = p.posix.join(targetDir, item.relativePath);
        if (item.isDirectory) {
          await _shell(device, 'mkdir -p -- ${_q(remote)}', timeout: const Duration(seconds: 20));
          continue;
        }
        await _uploadOne(device, item.localPath, remote, cancelToken, meter);
        uploaded++;
        meter.fileDone();
      }
    } finally {
      try {
        await _shell(device, 'sync', timeout: const Duration(seconds: 30));
      } catch (_) {}
    }
  });
  meter.finish();
  return uploaded;
});

/// Uploads one local file to an exact remote path (used by edit sessions).
Future<void> uploadLocalFileToMpc({
  required String endpoint,
  required String localPath,
  required String remotePath,
  MpcProgressCallback? onProgress,
  BatchCancelToken? cancelToken,
}) => _guard('Saving to the MPC', endpoint, () async {
  _requireEditable(remotePath);
  validateMpcName(p.posix.basename(remotePath));
  final device = requireMpcDevice(endpoint);
  final size = await File(localPath).length();
  final meter = _Meter(bytesTotal: size, filesTotal: 1, onProgress: onProgress);
  await _changingPlugins(endpoint, device, [remotePath], () async {
    await _uploadOne(device, localPath, remotePath, cancelToken, meter);
    meter.fileDone();
    await _shell(device, 'sync', timeout: const Duration(seconds: 30));
  });
}, target: p.posix.basename(remotePath));

Future<void> _downloadOne(
  MpcLanDevice device,
  String remotePath,
  String localPath,
  BatchCancelToken? token,
  _Meter meter,
) async {
  final part = File('$localPath.tuiskindeck.part');
  await part.parent.create(recursive: true);
  // A link waiting under the staging name would carry the download somewhere else.
  if (await FileSystemEntity.isLink(part.path)) await Link(part.path).delete();
  final sink = part.openWrite();
  var closed = false;
  meter.file(p.posix.basename(remotePath));
  SftpClient? sftp;
  try {
    sftp = await _sftpFor(device);
    if (sftp != null) {
      final handle = await sftp.open(remotePath).timeout(_sftpTimeout);
      try {
        await for (final chunk in handle.read().timeout(_sftpTimeout)) {
          _checkCancel(token);
          sink.add(chunk);
          meter.add(chunk.length);
        }
      } finally {
        await handle.close().timeout(_sftpTimeout);
      }
    } else {
      await device.streamFromRemote(
        'cat -- ${_q(remotePath)}',
        sink,
        isCancelled: () => token?.isCancelled ?? false,
        onBytes: meter.add,
      );
    }
    await sink.flush();
    await sink.close();
    closed = true;
    final target = File(localPath);
    if (await target.exists()) await target.delete();
    await part.rename(localPath);
  } catch (error) {
    if (sftp != null && error is! MpcTransferCancelled) {
      _dropSftp(device);
    }
    if (!closed) {
      try {
        await sink.close();
      } catch (_) {}
    }
    try {
      if (await part.exists()) await part.delete();
    } catch (_) {}
    rethrow;
  }
}

/// Downloads one remote file to the exact [localPath].
Future<void> downloadMpcFileToLocal({
  required String endpoint,
  required MpcFileEntry entry,
  required String localPath,
  MpcProgressCallback? onProgress,
  BatchCancelToken? cancelToken,
}) => _guard('Downloading', endpoint, () async {
  _requirePath(entry.remotePath);
  final device = requireMpcDevice(endpoint);
  final meter = _Meter(bytesTotal: entry.sizeBytes, filesTotal: 1, onProgress: onProgress);
  await _downloadOne(device, entry.remotePath, localPath, cancelToken, meter);
  meter.fileDone();
}, target: entry.name);

/// Downloads files and whole folders into [destinationDir].
Future<int> downloadMpcEntriesToLocal({
  required String endpoint,
  required List<MpcFileEntry> entries,
  required String destinationDir,
  Future<void> Function(String target)? checkTarget,
  MpcProgressCallback? onProgress,
  BatchCancelToken? cancelToken,
  bool requireComplete = false,
}) => _guard('Downloading', endpoint, () async {
  if (entries.isEmpty) return 0;
  final device = requireMpcDevice(endpoint);
  final plan = <({String remote, String relative, int size})>[];
  final dirs = <String>[];
  for (final entry in entries) {
    _requirePath(entry.remotePath);
    if (!entry.isDirectory) {
      plan.add((remote: entry.remotePath, relative: entry.name, size: entry.sizeBytes));
      continue;
    }
    // A pipe hides the exit status of `find`, so each listing is checked before it is read.
    final complete = requireComplete
        ? '''
other=\$(find ${_q(entry.remotePath)} ! -type d ! -type f | head -n 1)
[ -z "\$other" ] || fail "Only files and folders can be moved between MPCs (\$other)"
'''
        : '';
    final raw = await _shellText(device, '''
$complete
dirs=\$(find ${_q(entry.remotePath)} -type d) || fail 'Could not read the whole folder'
files=\$(find ${_q(entry.remotePath)} -type f) || fail 'Could not read the whole folder'
printf '%s\\n' "\$dirs" | while IFS= read -r d; do printf 'D\\t%s\\n' "\$d"; done
printf '%s\\n' "\$files" | while IFS= read -r f; do
  [ -n "\$f" ] || continue
  s=\$(stat -c %s -- "\$f" 2>/dev/null) || s=0
  printf 'F\\t%s\\t%s\\n' "\$s" "\$f"
done
''', timeout: const Duration(minutes: 2), limit: 32 * 1024 * 1024);
    final base = p.posix.dirname(entry.remotePath);
    for (final line in const LineSplitter().convert(raw)) {
      final cols = line.split('\t');
      if (cols.length >= 2 && cols[0] == 'D') {
        dirs.add(p.posix.relative(cols.sublist(1).join('\t'), from: base));
      } else if (cols.length >= 3 && cols[0] == 'F') {
        final path = cols.sublist(2).join('\t');
        plan.add((
          remote: path,
          relative: p.posix.relative(path, from: base),
          size: int.tryParse(cols[1]) ?? 0,
        ));
      }
    }
  }
  await Directory(destinationDir).create(recursive: true);
  final destRoot = p.canonicalize(destinationDir);
  final localDirs = [for (final dir in dirs) _safeLocalTarget(destRoot, dir)];
  final localPlan = [
    for (final item in plan)
      (
        remote: item.remote,
        local: _safeLocalTarget(destRoot, item.relative),
        size: item.size,
      ),
  ];
  // Items with the same name, or names that differ only in case, would replace each other on
  // this computer and then count as downloaded.
  final targets = <String>{};
  for (final item in localPlan) {
    if (!targets.add(item.local.toLowerCase())) {
      throw CoreError(
        'Two of the selected files are named "${p.basename(item.local)}". Transfer them one at a time.',
      );
    }
  }
  // A folder and a file cannot share a path either; found now, nothing is half transferred.
  for (final dir in localDirs) {
    if (targets.contains(dir.toLowerCase())) {
      throw CoreError(
        'A selected file and folder are both named "${p.basename(dir)}". Transfer them one at a time.',
      );
    }
  }
  // Checked before anything is created, so a refused target leaves the computer untouched.
  if (checkTarget != null) {
    for (final target in [...localDirs, for (final item in localPlan) item.local]) {
      await checkTarget(target);
    }
  }
  for (final dir in localDirs) {
    await Directory(dir).create(recursive: true);
  }
  final meter = _Meter(
    bytesTotal: localPlan.fold<int>(0, (sum, i) => sum + i.size),
    filesTotal: localPlan.length,
    onProgress: onProgress,
  );
  var count = 0;
  for (final item in localPlan) {
    _checkCancel(cancelToken);
    await _downloadOne(device, item.remote, item.local, cancelToken, meter);
    count++;
    meter.fileDone();
  }
  meter.finish();
  return count;
});

String _safeLocalTarget(String destRoot, String relative) {
  if (relative.isEmpty ||
      p.isAbsolute(relative) ||
      p.posix.isAbsolute(relative) ||
      relative.contains('\x00') ||
      relative.contains('\\')) {
    throw CoreError('Unsafe remote path: $relative');
  }
  final segments = p.posix.split(relative);
  if (segments.isEmpty || segments.any((seg) => seg.isEmpty || seg == '.' || seg == '..')) {
    throw CoreError('Unsafe remote path: $relative');
  }
  final candidate = p.normalize(p.joinAll([destRoot, ...segments]));
  if (!p.isWithin(destRoot, candidate)) {
    throw CoreError('Unsafe remote path: $relative');
  }
  return candidate;
}
