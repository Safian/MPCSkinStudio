// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'plugin_export_layout.dart';
import 'skin_store.dart';

Future<bool> writeLayout(
  SkinStore store,
  String output,
  PluginFiles data,
  Future<void> Function() verify,
) async => false;
Future<String?> exportFolder(
  SkinStore store,
  String skin,
  String output,
  String? plugin,
  String relative,
  Future<void> Function(String) checkSource,
  Future<void> Function() verify,
  Future<PluginFiles> Function() asModular,
) async => null;
