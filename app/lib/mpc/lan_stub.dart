// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:material_ui/material_ui.dart';

import '../core/bridge_types.dart';
import '../core/plugin_export.dart';
import '../document.dart';

const lanAvailable = false;
const xlCutoffAvailable = false;
final lanStatus = ValueNotifier<({String? model, String endpoint})?>(null);
bool get lanLinked => lanStatus.value != null;

({String? touchBinary, String? midiPort}) activeMpcCapabilities() =>
    (touchBinary: null, midiPort: null);
Future<String?> detectActiveMpcMidiPort() async => null;
void setActiveMpcCustomMidiPort(String? port) {}

Future<void> reconcileMpcProject(BuildContext context, StudioDocument doc) async {}
Future<void> reconnectLastMpc() async {}

Future<Json?> newFromMpcLan(
  BuildContext context, {
  bool startAdding = false,
  Object? prefill,
}) async => null;

Future<void> showMpcLan(
  BuildContext context,
  Future<PluginExportPlan> Function() prepare,
  void Function() check,
  StudioDocument document,
) async {}

Future<Widget?> armXlFilterTouch(
  BuildContext context,
  Future<PluginExportPlan> Function() prepare,
  void Function() check,
  (int, int) anchor,
) async => null;
