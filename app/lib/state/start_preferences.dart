// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter/foundation.dart' show ValueNotifier, debugPrint;

import '../features/shell/shell_sidebar.dart' show ShellTab;
import '../studio_vault.dart';

const _openOnKey = 'studio.openOnStart.v1';
const _connectKey = 'studio.connectLastMpc.v1';

/// What the app does when it starts.
class StartPreferences {
  const StartPreferences({this.openOn = ShellTab.devices, this.connectLastMpc = true});
  final ShellTab openOn;

  /// Also covers the reconnect when the app comes back to the front.
  final bool connectLastMpc;
}

final startPreferences = ValueNotifier(const StartPreferences());

Future<void> loadStartPreferences() async {
  try {
    final openOn = await StudioVault.read(_openOnKey);
    final connect = await StudioVault.read(_connectKey);
    startPreferences.value = StartPreferences(
      openOn: ShellTab.values.where((tab) => tab.name == openOn).firstOrNull ?? ShellTab.devices,
      connectLastMpc: connect != 'false',
    );
  } catch (error) {
    debugPrint('Could not read the start preferences: $error');
  }
}

Future<void> saveStartPreferences(StartPreferences next) async {
  startPreferences.value = next;
  try {
    await StudioVault.write(_openOnKey, next.openOn.name);
    await StudioVault.write(_connectKey, '${next.connectLastMpc}');
  } catch (error) {
    debugPrint('Could not save the start preferences: $error');
  }
}
