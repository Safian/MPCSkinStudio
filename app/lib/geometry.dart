// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:ui';
import 'dart:math' as math;

import 'tool_bridge.dart';

Rect nodeRect(Json node, {bool local = true}) {
  final values = ((local ? node['localRect'] : null) ?? node['rect']) as List;
  final r = values.map((v) => (v as num).toDouble()).toList();
  return Rect.fromLTWH(r[0], r[1], r[2], r[3]);
}

List<int> integerRect(Rect rect) => [
  rect.left.round(),
  rect.top.round(),
  math.max(1, rect.width.round()),
  math.max(1, rect.height.round()),
];

/// Find the first whole-pixel position that fits the board. A free position
/// can always slide up to the board or an obstacle's bottom edge.
Offset? freePlacement(Size board, Size footprint, Iterable<Rect> occupied) {
  Offset? find(double gap) {
    final obstacles =
        occupied.where((rect) => !rect.isEmpty).map((rect) => rect.inflate(gap)).toList()
          ..sort((a, b) => a.left.compareTo(b.left));
    final rows = <int>{
      gap.ceil(),
      for (final rect in obstacles)
        if (rect.bottom > gap && rect.bottom + footprint.height <= board.height) rect.bottom.ceil(),
    }.toList()..sort();
    for (final y in rows) {
      if (y + footprint.height > board.height) break;
      var x = gap.ceil();
      for (final rect in obstacles) {
        if (rect.left >= x + footprint.width) break;
        if (rect.bottom > y && rect.top < y + footprint.height && rect.right > x) {
          x = rect.right.ceil();
        }
      }
      if (x + footprint.width <= board.width) return Offset(x.toDouble(), y.toDouble());
    }
    return null;
  }

  return find(16) ?? find(0);
}

/// Keep overlapping insertions visually distinct by preferring a visible
/// offset from the latest element and avoiding identical rectangles.
Offset staggeredPlacement(Size board, Size footprint, List<Rect> occupied) {
  final maxX = (board.width - footprint.width).floor();
  final maxY = (board.height - footprint.height).floor();
  final matching = occupied.where((rect) => rect.size == footprint).toList();
  final used = matching.map((rect) => rect.topLeft).toSet();
  final anchor = matching.lastOrNull?.topLeft ?? Offset.zero;
  const step = 24.0;
  for (final delta in const [
    Offset(step, step),
    Offset(-step, step),
    Offset(step, -step),
    Offset(-step, -step),
    Offset(step, 0),
    Offset(-step, 0),
    Offset(0, step),
    Offset(0, -step),
  ]) {
    final point = anchor + delta;
    final clamped = Offset(
      point.dx.round().clamp(0, maxX).toDouble(),
      point.dy.round().clamp(0, maxY).toDouble(),
    );
    if (clamped != anchor && !used.contains(clamped)) return clamped;
  }
  for (var y = 0; y <= maxY; y++) {
    for (var x = 0; x <= maxX; x++) {
      final point = Offset(x.toDouble(), y.toDouble());
      if (!used.contains(point)) return point;
    }
  }
  // An exact fit or a saturated pixel grid leaves no distinct origin.
  return Offset(
    anchor.dx.round().clamp(0, maxX).toDouble(),
    anchor.dy.round().clamp(0, maxY).toDouble(),
  );
}

Map<String, Rect> moveRects(Map<String, Rect> original, Offset delta) =>
    original.map((id, rect) => MapEntry(id, rect.shift(delta)));

Rect resizeRect(Rect original, Offset delta) => Rect.fromLTRB(
  original.left,
  original.top,
  math.max(original.left + 1, original.right + delta.dx),
  math.max(original.top + 1, original.bottom + delta.dy),
);

enum AlignEdge { left, right, top, bottom, horizontalCenter, verticalCenter }

Map<String, Rect> alignRects(Map<String, Rect> rects, AlignEdge edge) {
  if (rects.length < 2) return rects;
  final area = rects.values.reduce((a, b) => a.expandToInclude(b));
  return rects.map((id, r) {
    final offset = switch (edge) {
      AlignEdge.left => Offset(area.left - r.left, 0),
      AlignEdge.right => Offset(area.right - r.right, 0),
      AlignEdge.top => Offset(0, area.top - r.top),
      AlignEdge.bottom => Offset(0, area.bottom - r.bottom),
      AlignEdge.horizontalCenter => Offset(area.center.dx - r.center.dx, 0),
      AlignEdge.verticalCenter => Offset(0, area.center.dy - r.center.dy),
    };
    return MapEntry(id, r.shift(offset));
  });
}

Map<String, Rect> distributeRects(Map<String, Rect> rects, {required bool horizontal}) {
  if (rects.length < 3) return rects;
  final sorted = rects.entries.toList()
    ..sort(
      (a, b) => (horizontal ? a.value.left : a.value.top).compareTo(
        horizontal ? b.value.left : b.value.top,
      ),
    );
  final start = horizontal ? sorted.first.value.left : sorted.first.value.top;
  final end = horizontal ? sorted.last.value.right : sorted.last.value.bottom;
  final total = sorted.fold<double>(
    0,
    (sum, e) => sum + (horizontal ? e.value.width : e.value.height),
  );
  final gap = (end - start - total) / (sorted.length - 1);
  var position = start;
  return {
    for (final e in sorted)
      e.key: (() {
        final r = e.value;
        final next = horizontal
            ? r.shift(Offset(position - r.left, 0))
            : r.shift(Offset(0, position - r.top));
        position += (horizontal ? r.width : r.height) + gap;
        return next;
      })(),
  };
}

/// Preview a permitted GPU move/resize inside the runtime-declared envelope.
/// The bridge remains authoritative at transaction commit.
Rect gpuDragRect(Json view, Offset delta, {required bool resize}) {
  final original = nodeRect(view);
  final placement = view['placement'] as Json;
  final bounds = nodeRect({'rect': placement['bounds']});
  final minSize = (placement['minSize'] as List).cast<num>();
  if (resize) {
    if (placement['resize'] != true) return original;
    return Rect.fromLTWH(
      original.left,
      original.top,
      (original.width + delta.dx).clamp(minSize[0].toDouble(), bounds.right - original.left),
      (original.height + delta.dy).clamp(minSize[1].toDouble(), bounds.bottom - original.top),
    );
  }
  if (placement['move'] != true) return original;
  return Rect.fromLTWH(
    (original.left + delta.dx).clamp(bounds.left, bounds.right - original.width),
    (original.top + delta.dy).clamp(bounds.top, bounds.bottom - original.height),
    original.width,
    original.height,
  );
}
