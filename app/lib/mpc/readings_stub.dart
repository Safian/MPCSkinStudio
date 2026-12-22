// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import '../core/bridge_types.dart';
import '../core/parameter_catalogue.dart';

class PluginFeed {
  void stop() {}
  void start(
    String skin,
    Json page,
    ParameterCatalogue catalogue,
    Future<void> Function(ParameterCatalogue) attach,
    void Function(Map<int, Json>) publish, {
    bool Function()? paused,
  }) {}
}

class MpcViewFollower {
  void stop() {}
  void start({
    required String statusFile,
    required void Function(String state, String view) onView,
  }) {}
}
