// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:material_ui/material_ui.dart';

import 'package:synthyboy_skin_studio/core/plugin_export.dart';

const xlAvailable = false;
Future<String?> applyToXl(
  BuildContext context,
  Future<PluginExportPlan> Function() prepare,
  void Function() check,
) async => null;

final xlLinked = ValueNotifier<bool>(false);
Future<Map<String, dynamic>?> newFromXl(BuildContext context) async => null;
