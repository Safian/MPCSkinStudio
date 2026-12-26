// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

import '../canvas.dart' show skinColor;
import '../component_inspector.dart' show CreateComponentButton;
import '../document.dart';
import '../geometry.dart';
import '../inspector_colour.dart';
import '../tool_bridge.dart' show Json;

class BatchInspector extends StatelessWidget {
  const BatchInspector({super.key, required this.doc});
  final StudioDocument doc;

  bool _isLocked(String id, [Json? node]) {
    if (doc.lockedLayers.contains(id)) return true;
    final topIndex = node?['topIndex'];
    return topIndex is int && doc.lockedLayers.contains('root/$topIndex');
  }

  Map<String, Rect>? _matchSizeEdits({
    required bool matchWidth,
    required bool matchHeight,
  }) {
    final projection = doc.projection;
    if (doc.busy ||
        doc.livePreview ||
        doc.selectedIds.length < 2 ||
        projection == null ||
        projection['editablePage'] != true ||
        projection['revision'] != doc.inspection?['revision']) {
      return null;
    }
    final board = projection['rect'];
    if (board is! List ||
        board.length != 4 ||
        !board.every((v) => v is num && v.isFinite)) {
      return null;
    }
    final boardW = (board[2] as num).toDouble();
    final boardH = (board[3] as num).toDouble();
    if (boardW < 1 || boardH < 1) return null;

    final byId = {for (final n in doc.selectedNodes) n['id']: n};
    final first = byId[doc.selectedIds.first];
    if (first == null ||
        first['type'] == null ||
        first['definitionOwner'] != null) {
      return null;
    }
    final firstBox = first['localRect'] ?? first['rect'];
    if (firstBox is! List ||
        firstBox.length != 4 ||
        !firstBox.every((v) => v is num && v.isFinite)) {
      return null;
    }
    final target = nodeRect(first).size;
    if (target.isEmpty) return null;

    final changes = <String, Rect>{};
    for (final id in doc.selectedIds) {
      final node = byId[id];
      if (node == null ||
          node['editable'] != true ||
          _isLocked(id, node) ||
          node['topIndex'] is! int ||
          (node['topIndex'] as int) < 0 ||
          id != 'root/${node['topIndex']}' ||
          node['type'] != first['type'] ||
          node['definitionOwner'] != null) {
        continue;
      }
      final bounds = node['bounds'];
      if (bounds is Map &&
          bounds['boundsType'] != null &&
          bounds['boundsType'] != 'Absolute') {
        continue;
      }
      final box = node['localRect'] ?? node['rect'];
      if (box is! List ||
          box.length != 4 ||
          !box.every((v) => v is num && v.isFinite)) {
        continue;
      }
      final original = nodeRect(node);
      if (original.isEmpty) continue;
      final nextW = (matchWidth ? target.width : original.width)
          .clamp(1.0, boardW)
          .toDouble();
      final nextH = (matchHeight ? target.height : original.height)
          .clamp(1.0, boardH)
          .toDouble();
      final nextLeft = original.left
          .clamp(0.0, math.max(0.0, boardW - nextW))
          .toDouble();
      final nextTop = original.top
          .clamp(0.0, math.max(0.0, boardH - nextH))
          .toDouble();
      final next = Rect.fromLTWH(nextLeft, nextTop, nextW, nextH);
      if (next != original) changes[id] = next;
    }
    return changes.isEmpty ? null : changes;
  }

  Widget _sectionTitle(BuildContext context, String text) => Padding(
    padding: const EdgeInsets.only(top: 12, bottom: 6),
    child: Text(text, style: Theme.of(context).textTheme.titleSmall),
  );

  @override
  Widget build(BuildContext context) {
    final colours = Theme.of(context).colorScheme;
    final selectedIds = doc.selectedIds;
    final selectedNodes = doc.selectedNodes;
    final allHidden = selectedIds.every(doc.hiddenLayers.contains);
    final byId = {for (final n in selectedNodes) n['id']: n};
    final allLocked = selectedIds.every((id) => _isLocked(id, byId[id]));

    final matchW = _matchSizeEdits(matchWidth: true, matchHeight: false);
    final matchH = _matchSizeEdits(matchWidth: false, matchHeight: true);
    final matchBoth = _matchSizeEdits(matchWidth: true, matchHeight: true);

    final canAlignDistribute =
        !doc.busy &&
        !doc.livePreview &&
        doc.allSelectedEditable &&
        !selectedIds.any((id) => _isLocked(id, byId[id]));

    final seenLabelIndices = <int>{};
    final editableLabels = [
      for (final n in selectedNodes)
        if (n['editable'] == true &&
            n['type'] == 'Label' &&
            n['topIndex'] is int &&
            seenLabelIndices.add(n['topIndex'] as int))
          n,
    ];
    final unlockedLabels = [
      for (final n in editableLabels)
        if (!_isLocked(n['id'] as String, n)) n,
    ];
    final canEditLabels =
        !doc.busy && !doc.livePreview && unlockedLabels.isNotEmpty;
    final sizeSource = unlockedLabels.isNotEmpty
        ? unlockedLabels
        : editableLabels;
    final fontSizes = [
      for (final n in sizeSource)
        if (((n['data'] as Json?)?['textStyle'] as Json?)?['font']?['height']
            case final num h)
          h.round(),
    ];
    final baseFontSize = fontSizes.firstOrNull ?? 12;
    final sameFontSize = fontSizes.toSet().length <= 1;
    final initialLabelColour = sizeSource
        .map((n) => ((n['data'] as Json?)?['textStyle'] as Json?)?['colour'])
        .where((c) => c != null)
        .firstOrNull;

    final removableIndices = {
      for (final n in selectedNodes)
        if (n['editable'] == true && n['topIndex'] is int) n['topIndex'] as int,
    };
    final anyLocked = selectedIds.any((id) => _isLocked(id, byId[id]));
    final canRemove =
        !doc.busy &&
        !doc.livePreview &&
        !anyLocked &&
        removableIndices.isNotEmpty;

    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Row(
          children: [
            Expanded(
              child: Text(
                '${selectedIds.length} layers selected',
                maxLines: 2,
                overflow: TextOverflow.ellipsis,
                style: TextStyle(
                  color: colours.onSurface,
                  fontSize: 17,
                  fontWeight: FontWeight.w600,
                ),
              ),
            ),
            IconButton(
              tooltip: allHidden ? 'Show all' : 'Hide all',
              onPressed: () => doc.setLayersHidden(selectedIds, !allHidden),
              icon: Icon(
                allHidden
                    ? Icons.visibility_outlined
                    : Icons.visibility_off_outlined,
                size: 20,
              ),
            ),
            IconButton(
              tooltip: allLocked ? 'Unlock all' : 'Lock all',
              onPressed: () => doc.setLayersLocked(selectedIds, !allLocked),
              icon: Icon(
                allLocked ? Icons.lock_open_outlined : Icons.lock_outline,
                size: 20,
              ),
            ),
          ],
        ),
        _sectionTitle(context, 'Match size'),
        Row(
          children: [
            Expanded(
              child: Tooltip(
                message: 'Match width of first selected control',
                child: OutlinedButton(
                  style: OutlinedButton.styleFrom(
                    padding: const EdgeInsets.symmetric(horizontal: 6),
                    minimumSize: const Size(0, 38),
                  ),
                  onPressed: matchW == null
                      ? null
                      : () {
                          final edits = _matchSizeEdits(
                            matchWidth: true,
                            matchHeight: false,
                          );
                          if (edits != null) {
                            doc.editGeometry(edits, label: 'Match width');
                          }
                        },
                  child: const FittedBox(
                    fit: BoxFit.scaleDown,
                    child: Text('Match W'),
                  ),
                ),
              ),
            ),
            const SizedBox(width: 6),
            Expanded(
              child: Tooltip(
                message: 'Match height of first selected control',
                child: OutlinedButton(
                  style: OutlinedButton.styleFrom(
                    padding: const EdgeInsets.symmetric(horizontal: 6),
                    minimumSize: const Size(0, 38),
                  ),
                  onPressed: matchH == null
                      ? null
                      : () {
                          final edits = _matchSizeEdits(
                            matchWidth: false,
                            matchHeight: true,
                          );
                          if (edits != null) {
                            doc.editGeometry(edits, label: 'Match height');
                          }
                        },
                  child: const FittedBox(
                    fit: BoxFit.scaleDown,
                    child: Text('Match H'),
                  ),
                ),
              ),
            ),
            const SizedBox(width: 6),
            Expanded(
              child: Tooltip(
                message: 'Match width and height of first selected control',
                child: OutlinedButton(
                  style: OutlinedButton.styleFrom(
                    padding: const EdgeInsets.symmetric(horizontal: 6),
                    minimumSize: const Size(0, 38),
                  ),
                  onPressed: matchBoth == null
                      ? null
                      : () {
                          final edits = _matchSizeEdits(
                            matchWidth: true,
                            matchHeight: true,
                          );
                          if (edits != null) {
                            doc.editGeometry(edits, label: 'Match size');
                          }
                        },
                  child: const FittedBox(
                    fit: BoxFit.scaleDown,
                    child: Text('Match both'),
                  ),
                ),
              ),
            ),
          ],
        ),
        _sectionTitle(context, 'Align'),
        Row(
          mainAxisAlignment: MainAxisAlignment.spaceBetween,
          children: [
            for (final edge in AlignEdge.values)
              IconButton(
                tooltip: switch (edge) {
                  AlignEdge.left => 'Align left',
                  AlignEdge.right => 'Align right',
                  AlignEdge.top => 'Align top',
                  AlignEdge.bottom => 'Align bottom',
                  AlignEdge.horizontalCenter => 'Align horizontal center',
                  AlignEdge.verticalCenter => 'Align vertical center',
                },
                visualDensity: VisualDensity.compact,
                padding: EdgeInsets.zero,
                constraints: const BoxConstraints.tightFor(
                  width: 36,
                  height: 36,
                ),
                onPressed: canAlignDistribute ? () => doc.align(edge) : null,
                icon: Icon(switch (edge) {
                  AlignEdge.left => Icons.align_horizontal_left,
                  AlignEdge.right => Icons.align_horizontal_right,
                  AlignEdge.top => Icons.align_vertical_top,
                  AlignEdge.bottom => Icons.align_vertical_bottom,
                  AlignEdge.horizontalCenter => Icons.align_horizontal_center,
                  AlignEdge.verticalCenter => Icons.align_vertical_center,
                }, size: 20),
              ),
          ],
        ),
        _sectionTitle(context, 'Distribute'),
        Row(
          children: [
            Expanded(
              child: OutlinedButton.icon(
                style: OutlinedButton.styleFrom(
                  padding: const EdgeInsets.symmetric(horizontal: 8),
                  minimumSize: const Size(0, 38),
                ),
                onPressed: canAlignDistribute && selectedIds.length >= 3
                    ? () => doc.distribute(horizontal: true)
                    : null,
                icon: const Icon(Icons.horizontal_distribute, size: 17),
                label: const FittedBox(
                  fit: BoxFit.scaleDown,
                  child: Text('Space horizontally'),
                ),
              ),
            ),
            const SizedBox(width: 6),
            Expanded(
              child: OutlinedButton.icon(
                style: OutlinedButton.styleFrom(
                  padding: const EdgeInsets.symmetric(horizontal: 8),
                  minimumSize: const Size(0, 38),
                ),
                onPressed: canAlignDistribute && selectedIds.length >= 3
                    ? () => doc.distribute(horizontal: false)
                    : null,
                icon: const Icon(Icons.vertical_distribute, size: 17),
                label: const FittedBox(
                  fit: BoxFit.scaleDown,
                  child: Text('Space vertically'),
                ),
              ),
            ),
          ],
        ),
        if (editableLabels.length >= 2) ...[
          _sectionTitle(context, 'Batch label style'),
          Row(
            children: [
              Expanded(
                child: Text(
                  'Font size',
                  style: TextStyle(
                    color: colours.onSurfaceVariant,
                    fontSize: 13,
                  ),
                ),
              ),
              IconButton(
                tooltip: 'Decrease font size',
                visualDensity: VisualDensity.compact,
                onPressed: canEditLabels && baseFontSize > 1
                    ? () => doc.batchEditLabels(
                        fontSize: (baseFontSize - 1).clamp(1, 256),
                      )
                    : null,
                icon: const Icon(Icons.remove, size: 18),
              ),
              Padding(
                padding: const EdgeInsets.symmetric(horizontal: 4),
                child: Text(
                  sameFontSize ? '$baseFontSize' : '~$baseFontSize',
                  style: const TextStyle(fontWeight: FontWeight.w500),
                ),
              ),
              IconButton(
                tooltip: 'Increase font size',
                visualDensity: VisualDensity.compact,
                onPressed: canEditLabels && baseFontSize < 256
                    ? () => doc.batchEditLabels(
                        fontSize: (baseFontSize + 1).clamp(1, 256),
                      )
                    : null,
                icon: const Icon(Icons.add, size: 18),
              ),
            ],
          ),
          const SizedBox(height: 6),
          OutlinedButton.icon(
            onPressed: !canEditLabels
                ? null
                : () async {
                    final current = doc.projection;
                    final value = await showDialog<String>(
                      context: context,
                      builder: (_) => InspectorColour(
                        title: 'Text colour',
                        initial: initialLabelColour ?? 'FFFFFFFF',
                      ),
                    );
                    if (value != null &&
                        context.mounted &&
                        current == doc.projection) {
                      await doc.batchEditLabels(colour: value);
                    }
                  },
            icon: Container(
              width: 16,
              height: 16,
              decoration: BoxDecoration(
                color: skinColor(
                  (initialLabelColour ?? 'FFFFFFFF').toString(),
                ),
                border: Border.all(color: colours.outlineVariant),
                borderRadius: BorderRadius.circular(4),
              ),
            ),
            label: const Text('Text colour'),
          ),
        ],
        _sectionTitle(context, 'Actions'),
        if (!doc.generic) ...[
          CreateComponentButton(doc: doc),
          const SizedBox(height: 8),
        ],
        OutlinedButton.icon(
          onPressed: !canRemove
              ? null
              : () async {
                  final revision = doc.inspection?['revision'];
                  final count = removableIndices.length;
                  final approved = await showDialog<bool>(
                    context: context,
                    builder: (c) => AlertDialog(
                      title: Text(
                        count == 1
                            ? 'Remove 1 selected layer?'
                            : 'Remove $count selected layers?',
                      ),
                      content: const Text(
                        'This removes the selected editable layers from this screen.',
                      ),
                      actions: [
                        TextButton(
                          onPressed: () => Navigator.pop(c, false),
                          child: const Text('Cancel'),
                        ),
                        FilledButton(
                          onPressed: () => Navigator.pop(c, true),
                          child: const Text('Remove'),
                        ),
                      ],
                    ),
                  );
                  if (approved == true &&
                      context.mounted &&
                      revision == doc.inspection?['revision']) {
                    await doc.removeSelected();
                  }
                },
          icon: const Icon(Icons.delete_outline, size: 18),
          label: const Text('Remove selected'),
        ),
      ],
    );
  }
}
