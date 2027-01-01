// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import '../mpc/mpc_remote_models.dart';

const bool localFsSupported = false;

Future<List<({String label, String path})>> localQuickFolders() async => const [];

Future<List<MpcFileEntry>> listLocalDirectory(
  String path, {
  bool includeHidden = false,
}) async => const [];

Future<List<MpcFileEntry>> searchLocalDirectory(
  String path,
  String query, {
  String? extension,
  int? minBytes,
  bool includeHidden = false,
}) async => const [];

Future<void> createLocalDirectory(String parent, String name) async {}

Future<void> renameLocalEntry(String path, String newName) async {}

Future<void> deleteLocalEntries(List<MpcFileEntry> entries) async {}
