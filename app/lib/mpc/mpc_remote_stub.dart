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

Future<List<MpcDrive>> listMpcDrives(String endpoint) async => const [];

Future<List<MpcFileEntry>> listMpcDirectory(String endpoint, String directoryPath) async =>
    const [];

Future<void> createMpcDirectory(
  String endpoint,
  String parentDir,
  String folderName,
) async => throw UnsupportedError('MPC Remote requires desktop or mobile.');

Future<void> renameMpcEntry(
  String endpoint,
  String remotePath,
  String newName,
) async => throw UnsupportedError('MPC Remote requires desktop or mobile.');

Future<void> deleteMpcEntry(
  String endpoint,
  MpcFileEntry entry,
) async => throw UnsupportedError('MPC Remote requires desktop or mobile.');

Future<int> uploadMpcFiles({
  required String endpoint,
  required String targetDir,
  required List<({String name, String localPath})> files,
  void Function(int done, int total, String current)? onProgress,
}) async => throw UnsupportedError('MPC Remote requires desktop or mobile.');

Future<int> downloadMpcFiles({
  required String endpoint,
  required List<MpcFileEntry> files,
  String? destinationDir,
  void Function(int done, int total, String current)? onProgress,
}) async => throw UnsupportedError('MPC Remote requires desktop or mobile.');
