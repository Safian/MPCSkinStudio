// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

const List<String> knownMpcModels = [
  'MPC XL',
  'MPC X',
  'MPC Key 61',
  'MPC Key 37',
  'MPC Live III',
  'MPC Live II',
  'MPC Live',
  'MPC One+',
  'MPC One',
  'Akai Force',
];

/// Returns the bundled top-down hardware asset path for a given MPC model or
/// device title, or `null` when the hardware model is unknown.
String? mpcDeviceImageAsset(String? modelOrTitle) {
  if (modelOrTitle == null) return null;
  final s = modelOrTitle.trim().toLowerCase();
  if (s.isEmpty) return null;
  if (s.contains('xl') || s.contains('mpc-xl') || s.contains('az01')) {
    return 'assets/devices/mpc_xl.png';
  }
  if (s.contains('key 61') || s.contains('key61') || s.contains('key-61')) {
    return 'assets/devices/mpc_key_61.png';
  }
  if (s.contains('key 37') || s.contains('key37') || s.contains('key-37')) {
    return 'assets/devices/mpc_key_37.png';
  }
  if (s.contains('live iii') || s.contains('live 3') || s.contains('live ii') || s.contains('live 2') || s.contains('live2')) {
    return 'assets/devices/mpc_live_2.png';
  }
  if (s.contains('live')) {
    return 'assets/devices/mpc_live.png';
  }
  if (s.contains('one+') || s.contains('one plus') || s.contains('one-plus')) {
    return 'assets/devices/mpc_one_plus.png';
  }
  if (s.contains('one')) {
    return 'assets/devices/mpc_one.png';
  }
  if (s.contains('force')) {
    return 'assets/devices/akai_force.png';
  }
  if (s.contains('mpc x') || s.contains('mpc-x') || s == 'x') {
    return 'assets/devices/mpc_x.png';
  }
  return null;
}
