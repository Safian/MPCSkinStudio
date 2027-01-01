// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:material_ui/material_ui.dart';

import '../core/bridge_types.dart';

typedef MpcDeviceEntry = ({
  String endpoint,
  String host,
  int port,
  String user,
  String displayTitle,
  String? name,
  String? model,
  bool connected,
});

Future<Json?> showMpcImportPicker(BuildContext context) async => null;

Future<bool> showAddMpcFlow(BuildContext context) async => false;

Future<int> savedMpcCount() async => 0;

Future<List<MpcDeviceEntry>> listMpcEntries() async => const [];

Future<bool> showEditMpcDialog(BuildContext context, MpcDeviceEntry entry) async => false;

Future<void> saveDiscoveredMpc({
  required String host,
  int port = 22,
  String user = 'root',
  String? model,
}) async {}

Future<void> deleteSavedMpcEntry(String endpoint) async {}

Future<bool> connectMpcEntry(BuildContext context, MpcDeviceEntry entry) async => false;
