// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter/services.dart';

/// Cut-out photos of the hardware. See the README and SOURCES files in the folder.
const _photoFolder = 'assets/devices/photos/';

Set<String> _photos = const {};

/// Finds the photos that were bundled; without this call no model has a picture.
Future<void> loadMpcDevicePhotos([AssetBundle? bundle]) async {
  final manifest = await AssetManifest.loadFromAssetBundle(bundle ?? rootBundle);
  _photos = manifest.listAssets().where((asset) => asset.startsWith(_photoFolder)).toSet();
}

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

const _photoNames = {
  'MPC XL': 'mpc_xl',
  'MPC X': 'mpc_x',
  'MPC Key 61': 'mpc_key_61',
  'MPC Key 37': 'mpc_key_37',
  'MPC Live III': 'mpc_live_3',
  'MPC Live II': 'mpc_live_2',
  'MPC Live': 'mpc_live',
  'MPC One+': 'mpc_one_plus',
  'MPC One': 'mpc_one',
  'Akai Force': 'akai_force',
};

/// Returns the bundled top-down photo for a given MPC model or device title, or
/// `null` when the hardware model is unknown or there is no photo of it.
String? mpcDeviceImageAsset(String? modelOrTitle) {
  final model = mpcDeviceModel(modelOrTitle);
  if (model == null) return null;
  final photo = '$_photoFolder${_photoNames[model]}.png';
  return _photos.contains(photo) ? photo : null;
}

/// The one of [knownMpcModels] that a model or device title names, or `null`.
String? mpcDeviceModel(String? modelOrTitle) {
  if (modelOrTitle == null) return null;
  final s = modelOrTitle.trim().toLowerCase();
  if (s.isEmpty) return null;
  if (s.contains('xl') || s.contains('mpc-xl') || s.contains('az01')) return 'MPC XL';
  if (s.contains('key 61') || s.contains('key61') || s.contains('key-61')) return 'MPC Key 61';
  if (s.contains('key 37') || s.contains('key37') || s.contains('key-37')) return 'MPC Key 37';
  if (s.contains('live iii') || s.contains('live 3')) return 'MPC Live III';
  if (s.contains('live ii') || s.contains('live 2') || s.contains('live2')) return 'MPC Live II';
  if (s.contains('live')) return 'MPC Live';
  if (s.contains('one+') || s.contains('one plus') || s.contains('one-plus')) return 'MPC One+';
  if (s.contains('one')) return 'MPC One';
  if (s.contains('force')) return 'Akai Force';
  if (s.contains('mpc x') || s.contains('mpc-x') || s == 'x') return 'MPC X';
  return null;
}
