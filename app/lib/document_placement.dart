// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
part of 'document.dart';

/// Compare only current top-level occurrences. Their local rectangles match
/// setBounds coordinates even when the artboard origin is not (0, 0).
class _Placement {
  _Placement(this.doc);
  final StudioDocument doc;
  static const _controls = {
    'Knob',
    'Slider',
    'Button',
    'ComboBox',
    'GuiButton',
    'GuiKnob',
    'GuiComboBox',
    'EditNumberSlider',
    'XYPad',
    'Envelope',
  };

  late final roots = <Json>[
    for (final n in doc.nodes)
      if (n['topIndex'] is int && n['topIndex'] >= 0 && n['id'] == "root/${n['topIndex']}") n,
  ];
  late final blocked = <String>{
    for (final id in [...doc.lockedLayers, ...doc.hiddenLayers]) id.split('/').take(2).join('/'),
  };
  late final board = _board();

  Rect? _board() {
    final projection = doc.projection;
    if (doc.busy ||
        doc.livePreview ||
        doc._disposed ||
        doc.source == null ||
        doc.screen == null ||
        projection == null ||
        projection['editablePage'] != true ||
        projection['revision'] != doc.inspection?['revision']) {
      return null;
    }
    final r = projection['rect'];
    if (r is! List || r.length != 4 || !r.every((x) => x is num && x.isFinite)) return null;
    final area = Rect.fromLTWH(0, 0, (r[2] as num).toDouble(), (r[3] as num).toDouble());
    return area.isEmpty ? null : area;
  }

  bool _within(Rect outer, Rect inner) =>
      inner.left >= outer.left &&
      inner.top >= outer.top &&
      inner.right <= outer.right &&
      inner.bottom <= outer.bottom;

  Rect? _rect(Json node) {
    final r = node['localRect'] ?? node['rect'];
    if (r is! List || r.length != 4 || !r.every((x) => x is num && x.isFinite && x == x.round())) {
      return null;
    }
    final area = nodeRect(node);
    return area.isEmpty ? null : area;
  }

  bool _movable(Json n) {
    final bounds = n['bounds'];
    return n['editable'] == true &&
        !blocked.contains(n['id']) &&
        (bounds is! Map || bounds['boundsType'] == null || bounds['boundsType'] == 'Absolute');
  }

  bool _control(Json n) =>
      _movable(n) &&
      _controls.contains(n['type']) &&
      n['definition'] == null &&
      n['definitionOwner'] == null &&
      n['preview'] != 'group';

  Map<String, Rect>? _pair(Json a, Json b) {
    if (board == null ||
        a['id'] == b['id'] ||
        !_control(a) ||
        !_control(b) ||
        !listEquals(a['gates'] as List?, b['gates'] as List?)) {
      return null;
    }
    final first = _rect(a), second = _rect(b);
    if (first == null ||
        second == null ||
        first.overlaps(second) ||
        !_within(board!, first) ||
        !_within(board!, second) ||
        (a['type'] != b['type'] && first.size != second.size)) {
      return null;
    }
    final nextA = second.topLeft & first.size;
    final nextB = first.topLeft & second.size;
    if (!_within(board!, nextA) || !_within(board!, nextB) || nextA.overlaps(nextB)) return null;
    // A larger control cannot spill onto a third control in its new slot.
    if (first.size != second.size) {
      for (final other in roots) {
        if (identical(a, other) || identical(b, other) || !_controls.contains(other['type'])) {
          continue;
        }
        final r = _rect(other);
        if (r == null ||
            (nextA.overlaps(r) && !second.overlaps(r)) ||
            (nextB.overlaps(r) && !first.overlaps(r))) {
          return null;
        }
      }
    }
    return {a['id'] as String: nextA, b['id'] as String: nextB};
  }

  Map<String, Rect>? swap(Json a, Json b) {
    if (!roots.any((n) => identical(n, a)) || !roots.any((n) => identical(n, b))) return null;
    return _pair(a, b);
  }

  Json? target(Json source, Rect proposed) {
    if (board == null ||
        !_control(source) ||
        !roots.any((n) => identical(n, source)) ||
        !proposed.isFinite ||
        proposed.isEmpty) {
      return null;
    }
    final original = _rect(source);
    // Fractional pointer deltas at non-integer zoom can change the final
    // bits of right - left even when the gesture is a pure translation.
    if (original == null ||
        (original.width - proposed.width).abs() > 0.000001 ||
        (original.height - proposed.height).abs() > 0.000001) {
      return null;
    }
    Json? candidate;
    for (final n in roots) {
      if (identical(n, source) || !_control(n)) continue;
      final r = _rect(n);
      if (r == null || !r.contains(proposed.center) || _pair(source, n) == null) continue;
      // Do not guess which stacked control the pointer intended.
      if (candidate != null) return null;
      candidate = n;
    }
    return candidate;
  }

  List<Json> get peers {
    final n = doc.selected;
    if (board == null ||
        n == null ||
        doc.selectedIds.length != 1 ||
        !_control(n) ||
        !roots.any((item) => identical(item, n))) {
      return [];
    }
    final row = _rect(n);
    if (row == null) return [];
    // The inspector displays the active position as well as its alternatives.
    final result = <Json>[n];
    for (final item in roots) {
      if (identical(n, item) || !_control(item)) continue;
      final r = _rect(item);
      if (r == null ||
          (r.center.dy - row.center.dy).abs() >
              0.5 * (r.height < row.height ? r.height : row.height)) {
        continue;
      }
      if (_pair(n, item) != null) result.add(item);
    }
    return result..sort((a, b) => nodeRect(a).left.compareTo(nodeRect(b).left));
  }

  /// Window backgrounds created by insertWindows are ordinary Image nodes.
  /// Move everything wholly inside each panel, without editing group children
  /// separately. Refuse an ambiguous selection or a partially crossing layer.
  Map<String, Rect>? get containers {
    final area = board;
    if (area == null) return null;
    final explicit = doc.selectedIds.length == 2;
    final panels = <Rect>[];
    for (final n in roots) {
      if (explicit && !doc.selectedIds.contains(n['id'])) continue;
      if (n['type'] != 'Image' && n['preview'] != 'group' && n['definition'] == null) continue;
      final r = _rect(n);
      if (r == null || !_within(area, r)) continue;
      if (!explicit &&
          (r.width < area.width / 4 || r.height < area.height / 2 || r.width > area.width / 2)) {
        continue;
      }
      panels.add(r);
    }
    if (panels.length != 2 || doc.selectedIds.length > 2) return null;
    panels.sort((a, b) => a.left.compareTo(b.left));
    final left = panels.first, right = panels.last;
    if (left.right > right.left || left.top != right.top || left.height != right.height) {
      return null;
    }
    final moves = <String, Rect>{};
    for (final n in roots) {
      final r = _rect(n);
      if (r == null) return null;
      if (!left.overlaps(r) && !right.overlaps(r)) {
        // With unequal widths the middle gap moves too. Never cover a
        // stationary control in that gap.
        if (r.overlaps(left.translate(right.right - left.right, 0)) ||
            r.overlaps(right.translate(left.left - right.left, 0))) {
          return null;
        }
        continue;
      }
      if (_within(r, left) && _within(r, right)) continue; // Shared backdrop.
      if (!_movable(n)) return null;
      final double dx;
      if (_within(left, r)) {
        dx = right.right - left.right;
      } else if (_within(right, r)) {
        dx = left.left - right.left;
      } else {
        return null;
      }
      moves[n['id'] as String] = r.translate(dx, 0);
    }
    if (moves.length < 2 || !doc.selectedIds.every(moves.containsKey)) return null;
    return moves;
  }
}
