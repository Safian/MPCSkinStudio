// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import '../../core/lossless_json.dart' show CoreError;
import '../../mpc/mpc_remote_models.dart';

Future<int> transferBetweenMpcDevices({
  required String sourceEndpoint,
  required String targetEndpoint,
  required List<MpcFileEntry> entries,
  required String destinationDir,
  bool move = false,
  bool includeProjectData = true,
  void Function(String status)? onStatus,
}) async => throw const CoreError(
  'Cross-device MPC transfer requires the desktop or mobile app.',
);
