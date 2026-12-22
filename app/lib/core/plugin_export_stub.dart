// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'skin_store.dart';
import 'plugin_export_layout.dart';

Future<String> resolvedPath(SkinStore store, String path) async => storePath(path);

Future<void> checkFolders(SkinStore store, String source, String? project, String? target) async {}

Future<bool> publishOnDisk(
  SkinStore store,
  String target,
  PluginFiles output,
  Set<String> obsolete,
  bool modular,
  Future<void> Function() verify,
) async => false;
