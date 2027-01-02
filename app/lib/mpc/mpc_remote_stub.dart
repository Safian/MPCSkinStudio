// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:material_ui/material_ui.dart';

import '../core/lossless_json.dart' show CoreError;
import '../core/wav_envelope.dart';
import '../core/wav_processor.dart';
import '../core/wav_summary.dart';
import 'mpc_remote_models.dart';

const bool remoteMpcSupported = false;

Widget buildMpcRemoteControlPage(
  String endpoint, {
  String? deviceName,
  List<Widget> headerActions = const [],
}) => const SizedBox.shrink();

Future<void> showRemoteScreen(BuildContext context) async {}

Future<void> disconnectMpcEndpoint(String endpoint) async {}

Future<bool> connectDiscoveredMpc(BuildContext context, String host, int port) async => false;

Future<List<MpcRemoteProject>> listMpcProjects(String endpoint) async => const [];

Future<List<MpcRemoteSample>> listProjectSamples(
  String endpoint,
  MpcRemoteProject project,
) async => const [];

Future<WavFormatInfo?> inspectMpcWavInfo(String endpoint, MpcRemoteSample sample) async => null;

Future<({WavFormatInfo info, WavAnalysisResult analysis, WavSamples? samples})?> analyzeMpcWav(
  String endpoint,
  MpcRemoteSample sample, {
  bool withSamples = false,
}) async => null;

Future<WavSummary?> readMpcSampleSummary(String endpoint, MpcRemoteSample sample) async => null;

Future<BatchRunProgress> batchProcessSamples({
  required String endpoint,
  required List<MpcRemoteSample> samples,
  required List<SampleProcessOp> ops,
  required BatchCancelToken cancelToken,
  bool keepOriginals = true,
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

const _unsupported = 'MPC Remote requires desktop or mobile.';

typedef MpcProgressCallback = void Function(MpcTransferProgress progress);

CoreError formatMpcRemoteError(Object error, {String? action, String? target, String? host}) =>
    CoreError(error.toString());

void validateMpcName(String name) {}

MpcTransportMode getMpcTransportMode(String endpoint) => MpcTransportMode.unknown;

Future<MpcTransportMode> probeMpcTransport(String endpoint) async => MpcTransportMode.unknown;

Future<List<MpcDrive>> listMpcDrives(String endpoint) async => const [];

Future<({String root, String dir})?> resolveMpcStartDir(String endpoint, List<MpcDrive> drives) async => null;

Future<List<MpcFileEntry>> listMpcDirectory(String endpoint, String directoryPath) async => const [];

Future<List<MpcFileEntry>> searchMpcDirectory(
  String endpoint,
  String directoryPath,
  String query, {
  String? extension,
  int? minBytes,
  bool includeHidden = false,
}) async => const [];

Future<MpcFileEntry?> statMpcEntry(String endpoint, String remotePath) async => null;

Future<Set<String>> checkMpcOpenFiles(String endpoint, List<String> paths) async => const {};

Future<void> createMpcDirectory(String endpoint, String parentDir, String folderName) async =>
    throw UnsupportedError(_unsupported);

Future<void> renameMpcEntry(
  String endpoint,
  String remotePath,
  String newName, {
  bool includeProjectData = false,
}) async => throw UnsupportedError(_unsupported);

Future<void> moveMpcEntries(
  String endpoint,
  List<MpcFileEntry> entries,
  String destinationDir, {
  bool includeProjectData = false,
}) async => throw UnsupportedError(_unsupported);

Future<void> copyMpcEntries(
  String endpoint,
  List<MpcFileEntry> entries,
  String destinationDir,
) async => throw UnsupportedError(_unsupported);

Future<void> deleteMpcEntries(
  String endpoint,
  List<MpcFileEntry> entries, {
  bool includeProjectData = false,
}) async => throw UnsupportedError(_unsupported);

Future<int> uploadLocalPathsToMpc({
  required String endpoint,
  required String targetDir,
  required List<String> localPaths,
  Future<void> Function(String source)? checkSource,
  MpcProgressCallback? onProgress,
  BatchCancelToken? cancelToken,
}) async => throw UnsupportedError(_unsupported);

Future<void> uploadLocalFileToMpc({
  required String endpoint,
  required String localPath,
  required String remotePath,
  MpcProgressCallback? onProgress,
  BatchCancelToken? cancelToken,
}) async => throw UnsupportedError(_unsupported);

Future<void> downloadMpcFileToLocal({
  required String endpoint,
  required MpcFileEntry entry,
  required String localPath,
  MpcProgressCallback? onProgress,
  BatchCancelToken? cancelToken,
}) async => throw UnsupportedError(_unsupported);

Future<int> downloadMpcEntriesToLocal({
  required String endpoint,
  required List<MpcFileEntry> entries,
  required String destinationDir,
  Future<void> Function(String target)? checkTarget,
  MpcProgressCallback? onProgress,
  BatchCancelToken? cancelToken,
  bool requireComplete = false,
}) async => throw UnsupportedError(_unsupported);

Future<int> downloadMpcEntriesForSharing({
  required String endpoint,
  required List<MpcFileEntry> entries,
  void Function(MpcTransferProgress progress)? onProgress,
  BatchCancelToken? cancelToken,
}) async => throw UnsupportedError(_unsupported);

Future<bool> saveMpcEntriesToFiles({
  required String endpoint,
  required List<MpcFileEntry> entries,
  void Function(MpcTransferProgress progress)? onProgress,
  BatchCancelToken? cancelToken,
}) async => throw UnsupportedError(_unsupported);

Future<String> prepareMpcPreviewFile({
  required String endpoint,
  required MpcFileEntry entry,
  void Function(MpcTransferProgress progress)? onProgress,
  BatchCancelToken? cancelToken,
}) async => throw UnsupportedError(_unsupported);
