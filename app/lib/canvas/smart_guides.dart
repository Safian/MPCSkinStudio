// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

class SmartGuideLine {
  const SmartGuideLine({
    required this.vertical,
    required this.position,
    required this.start,
    required this.end,
    this.distanceLabel,
    this.isArtboard = false,
  });

  final bool vertical;
  final double position;
  final double start;
  final double end;
  final String? distanceLabel;
  final bool isArtboard;
}

class _AxisCandidate {
  const _AxisCandidate(this.movingVal, this.targetVal, this.rect, this.isArtboard);

  final double movingVal;
  final double targetVal;
  final Rect rect;
  final bool isArtboard;
}

({Map<String, Rect> snapped, List<SmartGuideLine> guides}) computeSmartGuides({
  required Map<String, Rect> proposed,
  required List<Rect> peerRects,
  required Rect artboard,
  double threshold = 6.0,
  bool snapEnabled = true,
}) {
  if (proposed.isEmpty || !snapEnabled) {
    return (snapped: Map<String, Rect>.of(proposed), guides: const <SmartGuideLine>[]);
  }

  var union = proposed.values.first;
  for (final rect in proposed.values.skip(1)) {
    union = union.expandToInclude(rect);
  }

  final movingXs = [union.left, union.center.dx, union.right];
  final movingYs = [union.top, union.center.dy, union.bottom];

  _AxisCandidate? bestX;
  var bestXDist = double.infinity;
  _AxisCandidate? bestY;
  var bestYDist = double.infinity;

  void checkTarget(Rect target, {required bool isArtboard}) {
    final targetXs = [target.left, target.center.dx, target.right];
    for (final mx in movingXs) {
      for (final tx in targetXs) {
        final dist = (tx - mx).abs();
        if (dist <= threshold && dist < bestXDist) {
          bestXDist = dist;
          bestX = _AxisCandidate(mx, tx, target, isArtboard);
        }
      }
    }

    final targetYs = [target.top, target.center.dy, target.bottom];
    for (final my in movingYs) {
      for (final ty in targetYs) {
        final dist = (ty - my).abs();
        if (dist <= threshold && dist < bestYDist) {
          bestYDist = dist;
          bestY = _AxisCandidate(my, ty, target, isArtboard);
        }
      }
    }
  }

  for (final peer in peerRects) {
    if (!peer.isEmpty) checkTarget(peer, isArtboard: false);
  }
  if (!artboard.isEmpty) checkTarget(artboard, isArtboard: true);

  final dx = bestX == null
      ? 0.0
      : (union.left + (bestX!.targetVal - bestX!.movingVal)).roundToDouble() - union.left;
  final dy = bestY == null
      ? 0.0
      : (union.top + (bestY!.targetVal - bestY!.movingVal)).roundToDouble() - union.top;

  final snapped = dx == 0.0 && dy == 0.0
      ? Map<String, Rect>.of(proposed)
      : proposed.map((id, rect) => MapEntry(id, rect.shift(Offset(dx, dy))));
  final snappedUnion = union.shift(Offset(dx, dy));

  final guides = <SmartGuideLine>[];

  if (bestX case final match?) {
    final pos = match.targetVal;
    var start = snappedUnion.top;
    var end = snappedUnion.bottom;
    var hasArtboard = false;
    double? minGap;

    bool matchesX(Rect r) =>
        (r.left - pos).abs() < 0.01 ||
        (r.center.dx - pos).abs() < 0.01 ||
        (r.right - pos).abs() < 0.01;

    if (!artboard.isEmpty && matchesX(artboard)) {
      hasArtboard = true;
      start = math.min(start, artboard.top);
      end = math.max(end, artboard.bottom);
    }
    for (final peer in peerRects) {
      if (peer.isEmpty || !matchesX(peer)) continue;
      start = math.min(start, peer.top);
      end = math.max(end, peer.bottom);
      final gap = snappedUnion.bottom < peer.top
          ? peer.top - snappedUnion.bottom
          : peer.bottom < snappedUnion.top
          ? snappedUnion.top - peer.bottom
          : 0.0;
      if (gap > 0.5 && (minGap == null || gap < minGap)) {
        minGap = gap;
      }
    }

    guides.add(
      SmartGuideLine(
        vertical: true,
        position: pos,
        start: start,
        end: end,
        distanceLabel: minGap == null ? null : '${minGap.round()}px',
        isArtboard: hasArtboard,
      ),
    );
  }

  if (bestY case final match?) {
    final pos = match.targetVal;
    var start = snappedUnion.left;
    var end = snappedUnion.right;
    var hasArtboard = false;
    double? minGap;

    bool matchesY(Rect r) =>
        (r.top - pos).abs() < 0.01 ||
        (r.center.dy - pos).abs() < 0.01 ||
        (r.bottom - pos).abs() < 0.01;

    if (!artboard.isEmpty && matchesY(artboard)) {
      hasArtboard = true;
      start = math.min(start, artboard.left);
      end = math.max(end, artboard.right);
    }
    for (final peer in peerRects) {
      if (peer.isEmpty || !matchesY(peer)) continue;
      start = math.min(start, peer.left);
      end = math.max(end, peer.right);
      final gap = snappedUnion.right < peer.left
          ? peer.left - snappedUnion.right
          : peer.right < snappedUnion.left
          ? snappedUnion.left - peer.right
          : 0.0;
      if (gap > 0.5 && (minGap == null || gap < minGap)) {
        minGap = gap;
      }
    }

    guides.add(
      SmartGuideLine(
        vertical: false,
        position: pos,
        start: start,
        end: end,
        distanceLabel: minGap == null ? null : '${minGap.round()}px',
        isArtboard: hasArtboard,
      ),
    );
  }

  return (snapped: snapped, guides: guides);
}

class SmartGuidesPainter extends CustomPainter {
  const SmartGuidesPainter({required this.guides, this.scale = 1.0});

  static const Color peerColor = Color(0xFFFF4081);
  static const Color artboardColor = Color(0xFF00E5FF);

  final List<SmartGuideLine> guides;
  final double scale;

  @override
  void paint(Canvas canvas, Size size) {
    for (final guide in guides) {
      final color = guide.isArtboard ? artboardColor : peerColor;
      final paint = Paint()
        ..color = color
        ..strokeWidth = 1.0
        ..style = PaintingStyle.stroke;

      final pos = guide.position * scale;
      final start = guide.start * scale;
      final end = guide.end * scale;

      if (guide.vertical) {
        canvas.drawLine(Offset(pos, start), Offset(pos, end), paint);
      } else {
        canvas.drawLine(Offset(start, pos), Offset(end, pos), paint);
      }

      if (guide.distanceLabel case final label?) {
        _paintLabel(canvas, size, guide, pos, start, end, label, color);
      }
    }
  }

  void _paintLabel(
    Canvas canvas,
    Size size,
    SmartGuideLine guide,
    double pos,
    double start,
    double end,
    String label,
    Color color,
  ) {
    final painter = TextPainter(
      text: TextSpan(
        text: label,
        style: const TextStyle(
          color: Colors.white,
          fontSize: 10,
          fontWeight: FontWeight.w600,
          height: 1.0,
        ),
      ),
      textDirection: TextDirection.ltr,
    )..layout();

    const padX = 4.0;
    const padY = 2.0;
    final pillW = painter.width + padX * 2;
    final pillH = painter.height + padY * 2;
    final mid = (start + end) / 2;

    var left = guide.vertical ? pos + 4 : mid - pillW / 2;
    var top = guide.vertical ? mid - pillH / 2 : pos - pillH - 4;
    if (size.width > pillW) left = left.clamp(0.0, size.width - pillW);
    if (size.height > pillH) top = top.clamp(0.0, size.height - pillH);

    final rect = Rect.fromLTWH(left, top, pillW, pillH);
    final rrect = RRect.fromRectAndRadius(rect, const Radius.circular(3));
    canvas.drawRRect(rrect, Paint()..color = const Color(0xD911141B));
    canvas.drawRRect(
      rrect,
      Paint()
        ..color = color
        ..strokeWidth = 1.0
        ..style = PaintingStyle.stroke,
    );
    painter.paint(canvas, Offset(left + padX, top + padY));
  }

  @override
  bool shouldRepaint(covariant SmartGuidesPainter oldDelegate) =>
      oldDelegate.guides != guides || oldDelegate.scale != scale;
}
