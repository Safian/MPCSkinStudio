// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

/// Changing the files of an installed plug-in while the MPC application runs crashes it, so the
/// file transport stops the application first, and only with the user's consent.
library;

import 'package:path/path.dart' as p;

/// Asks the user to let TUISkinDeck stop the MPC application, change [folders] and start it again.
typedef MpcStopConsent = Future<bool> Function(String endpoint, List<String> folders);

/// Set by the app shell. Without it every change to an installed plug-in is refused.
MpcStopConsent? mpcStopConsent;

/// MPC drives are exFAT, so these names match in any case.
const _pluginRoots = {'vst2 plugins', 'synths'};

/// The plug-in entries that changing [paths] would touch: the item directly below a plug-in
/// folder, or the plug-in folder itself. The ones that do not exist yet are new installations.
List<String> pluginEntries(Iterable<String> paths) {
  final entries = <String>{};
  for (final path in paths) {
    final parts = p.posix.split(p.posix.normalize(path));
    final root = parts.indexWhere((part) => _pluginRoots.contains(part.toLowerCase()));
    if (root < 0) continue;
    entries.add(p.posix.joinAll(parts.take(root + 2)));
  }
  return entries.toList();
}
