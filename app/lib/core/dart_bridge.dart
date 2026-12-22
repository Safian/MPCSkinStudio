// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The ToolBridge that works inside the app: the standalone Dart core, no Python process, no server.
import 'skin_core.dart';

class DartToolBridge implements PlainAwareBridge {
  DartToolBridge(SkinStore store, SdkKit kit) : core = SkinCore(store, kit);
  final SkinCore core;

  /// The core always serves a skin of no known plugin.
  @override
  bool plainParameters = true;

  bool supports(String method) => core.supports(method);

  @override
  Future<dynamic> call(String method, [Json args = const {}]) async {
    try {
      return await core.call(method, args);
    } on BridgeException {
      rethrow;
    } on CoreError catch (error) {
      throw BridgeException(error.message);
    } catch (error) {
      throw BridgeException(error.toString());
    }
  }
}
