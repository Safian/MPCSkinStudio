// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import '../core/bridge_types.dart';
import '../document.dart';

/// Web no-op stub for [LiveSkinControl].
class LiveSkinControl {
  void beginDrag(StudioDocument doc, Json node) {}
  void addDragDelta(double deltaArtY) {}
  void sendValue(StudioDocument doc, int parameter, double normalized) {}
  void endDrag() {}
  void sendTap(StudioDocument doc, Json node, {double? normalizedValue}) {}
  void sendDiscreteValue(StudioDocument doc, int parameter, double normalized) {}
  void dispose() {}
}
