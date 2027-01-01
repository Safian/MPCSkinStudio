// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:io';

import 'package:path/path.dart' as p;

import '../../core/lossless_json.dart' show CoreError;

/// Deck Agent takes local paths from a model, which also reads file names from the MPC. Keys,
/// saved credentials, login items and the system must stay out of its reach whatever the plan
/// says. It may use folders below the home folder and on mounted volumes, except hidden ones and
/// the per-user library folders.
Future<void> requireAgentLocalPath(String path, {Map<String, String>? environment}) async {
  final env = environment ?? Platform.environment;
  final home = env['HOME'] ?? env['USERPROFILE'];
  final resolved = await _resolve(p.absolute(path));
  final denied = CoreError(
    'Deck Agent does not use "$path": it is a hidden, system or home folder. '
    'Use the file browser for it.',
  );
  // Only the part below the home folder counts, so that a hidden parent of the home folder
  // itself (a sandbox, a test) does not block everything.
  var relative = resolved;
  var inHome = false;
  // A home of "/" (some mobile systems) would make every system folder part of it.
  if (home != null && home.isNotEmpty && p.dirname(home) != home) {
    final root = await _resolve(home);
    if (p.equals(resolved, root) || p.isWithin(resolved, root)) throw denied;
    if (p.isWithin(root, resolved)) {
      inHome = true;
      relative = p.relative(resolved, from: root);
      final parts = p.split(relative);
      final first = parts.first.toLowerCase();
      // Cloud drives live inside the macOS library folder.
      final cloud =
          first == 'library' &&
          parts.length > 1 &&
          (parts[1] == 'Mobile Documents' || parts[1] == 'CloudStorage');
      if ((first == 'library' && !cloud) || first == 'appdata') throw denied;
    }
  }
  if (!inHome && !_onMountedVolume(resolved, env)) throw denied;
  if (p.split(relative).any((part) => part.length > 1 && part.startsWith('.'))) throw denied;
}

/// Removable and additional drives, where sample libraries live outside the home folder.
bool _onMountedVolume(String path, Map<String, String> env) {
  if (Platform.isWindows) {
    final root = p.rootPrefix(path).toLowerCase();
    final system = (env['SystemDrive'] ?? 'C:').toLowerCase();
    return RegExp(r'^[a-z]:').hasMatch(root) && !root.startsWith(system);
  }
  // /storage holds Android's shared storage and memory cards.
  return const ['/Volumes', '/media', '/mnt', '/run/media', '/storage'].any(
    (mounts) => p.isWithin(mounts, path),
  );
}

/// A link inside the destination must not carry a download out of the approved folder.
Future<void> requireInsideLocalFolder(String folder, String path) async {
  final root = await _resolve(p.absolute(folder));
  if (!p.isWithin(root, await _resolve(p.absolute(path)))) {
    throw CoreError('Deck Agent does not write to "$path": a link leads out of "$folder".');
  }
}

/// Follows links in the part of [path] that exists, so a link cannot lead around the rules.
Future<String> _resolve(String path) async {
  var existing = p.normalize(path);
  final missing = <String>[];
  // Not following links here, so that a link with a missing target counts as existing.
  while (await FileSystemEntity.type(existing, followLinks: false) ==
      FileSystemEntityType.notFound) {
    final parent = p.dirname(existing);
    if (parent == existing) break;
    missing.insert(0, p.basename(existing));
    existing = parent;
  }
  try {
    existing = await File(existing).resolveSymbolicLinks();
  } on FileSystemException {
    if (await FileSystemEntity.isLink(existing)) {
      throw CoreError('Deck Agent does not use "$existing": it is a link to a missing target.');
    }
  }
  return p.joinAll([existing, ...missing]);
}
