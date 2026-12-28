// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:material_ui/material_ui.dart';

import '../core/wav_processor.dart';
import 'mpc_remote_models.dart';

const bool remoteMpcSupported = false;

Widget buildMpcRemoteControlPage(String endpoint) => const SizedBox.shrink();

Future<void> disconnectMpcEndpoint(String endpoint) async {}

Future<bool> connectDiscoveredMpc(BuildContext context, String host, int port) async => false;

Future<List<MpcRemoteProject>> listMpcProjects(String endpoint) async => const [];

Future<List<MpcRemoteSample>> listProjectSamples(
  String endpoint,
  MpcRemoteProject project,
) async => const [];

Future<BatchRunProgress> batchProcessSamples({
  required String endpoint,
  required List<MpcRemoteSample> samples,
  required List<SampleProcessOp> ops,
  required BatchCancelToken cancelToken,
  void Function(BatchRunProgress)? onProgress,
}) async => throw UnsupportedError('MPC Remote requires desktop or mobile.');

Future<BatchRunProgress> exportProjectSamples({
  required String endpoint,
  required MpcRemoteProject project,
  required List<MpcRemoteSample> samples,
  String? destinationDir,
  required BatchCancelToken cancelToken,
  void Function(BatchRunProgress)? onProgress,
}) async => throw UnsupportedError('MPC Remote requires desktop or mobile.');
