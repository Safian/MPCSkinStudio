// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import '../core/dart_bridge.dart';
import '../core/skin_core.dart';

/// The browser has no Python: the Dart core does everything.
ToolBridge createBridge(SkinStore store, SdkKit kit) => DartToolBridge(store, kit);
