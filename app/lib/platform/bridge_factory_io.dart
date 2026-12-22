// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import '../core/dart_bridge.dart';
import '../core/skin_core.dart';
import '../routing_bridge.dart';
import '../studio_runtime.dart';
import 'platform_info.dart';
import '../core/skin_store_io.dart';
import 'native_document_bridge.dart';

/// Desktop extends the shared Dart core with local reference data and rendering.
ToolBridge createBridge(SkinStore store, SdkKit kit) {
  final dart = store is IoSkinStore ? NativeDocumentBridge(store, kit) : DartToolBridge(store, kit);
  return isDesktop ? RoutingBridge(dart, StudioRuntime.discover()) : dart;
}
