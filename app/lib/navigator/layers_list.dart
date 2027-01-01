// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async' show unawaited;

import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import '../display_names.dart';
import '../document.dart';
import '../tool_bridge.dart';

/// Device-protocol markers of a new skin are not layers the user works with.
bool isLayerShown(Json n) =>
    !RegExp(r'^Overlay (Marker|Instance|Background Sentinel)').hasMatch(n['name'].toString());

enum _LayerFilter {
  all('All'),
  controls('Controls'),
  labels('Labels'),
  images('Images'),
  hiddenOrLocked('Hidden/Locked');

  const _LayerFilter(this.label);
  final String label;
}

const _controlTypes = {
  'Knob',
  'Slider',
  'Button',
  'ComboBox',
  'Envelope',
  'XYPad',
  'GuiButton',
  'GuiComboBox',
  'GuiKnob',
  'EditNumberSlider',
};

/// Searchable, filterable, and drag-and-drop reorderable layer list for the navigator.
class LayersList extends StatefulWidget {
  const LayersList({
    super.key,
    required this.doc,
    this.compact = false,
    this.onPicked,
    this.onInspect,
    this.onLayerSelected,
  });

  final StudioDocument doc;
  final bool compact;
  final VoidCallback? onPicked;
  final VoidCallback? onInspect;
  final VoidCallback? onLayerSelected;

  @override
  State<LayersList> createState() => _LayersListState();
}

class _LayersListState extends State<LayersList> {
  final _searchController = TextEditingController();
  String _query = '';
  _LayerFilter _filter = _LayerFilter.all;

  @override
  void dispose() {
    _searchController.dispose();
    super.dispose();
  }

  void _clearSearch() {
    _searchController.clear();
    setState(() => _query = '');
  }

  void _clearAll() {
    _searchController.clear();
    setState(() {
      _query = '';
      _filter = _LayerFilter.all;
    });
  }

  bool _isRootLayer(Json node) =>
      node['topIndex'] is int && node['id'] == 'root/${node['topIndex']}';

  bool _isEditableRoot(Json node) => _isRootLayer(node) && node['editable'] == true;

  bool _matchesFilter(Json node, _LayerFilter filter) {
    final doc = widget.doc;
    final id = node['id'] as String;
    final type = node['type']?.toString() ?? '';
    return switch (filter) {
      _LayerFilter.all => true,
      _LayerFilter.controls =>
        type != 'Label' &&
            type != 'Image' &&
            (_controlTypes.contains(type) ||
                node['previewParameter'] != null ||
                node['definition'] != null),
      _LayerFilter.labels => type == 'Label',
      _LayerFilter.images => type == 'Image',
      _LayerFilter.hiddenOrLocked =>
        doc.hiddenLayers.contains(id) || doc.lockedLayers.contains(id),
    };
  }

  bool _matchesQuery(Json node, String query) {
    final trimmed = query.trim().toLowerCase();
    if (trimmed.isEmpty) return true;
    final rawName = (node['name'] ?? '').toString();
    final shownName = displayName(node['name'] ?? node['type']);
    final rawType = (node['type'] ?? '').toString();
    final shownType = displayName(node['type']);
    final param = node['previewParameter'];
    final paramText = param == null ? '' : '$param p$param';
    final haystack = '$shownName $rawName $rawType $shownType $paramText'.toLowerCase();
    return trimmed.split(RegExp(r'\s+')).every(haystack.contains);
  }

  void _handleReorder(List<Json> layers, int oldIndex, int newIndex) {
    if (oldIndex < 0 || oldIndex >= layers.length) return;
    final moved = layers[oldIndex];
    if (!_isEditableRoot(moved)) return;

    // onReorderItem already adjusts newIndex for removing oldIndex from the list.
    final targetIndex = newIndex.clamp(0, layers.length - 1);
    if (targetIndex == oldIndex) return;

    final fromTopIndex = moved['topIndex'] as int;
    var candidate = fromTopIndex;
    final step = targetIndex > oldIndex ? 1 : -1;

    // Advance only across contiguous editable root layers so protocol/non-editable layers are never crossed.
    for (var i = oldIndex + step; step > 0 ? i <= targetIndex : i >= targetIndex; i += step) {
      final item = layers[i];
      if (!_isRootLayer(item)) continue;
      if (item['editable'] != true) break;
      final nextTop = item['topIndex'] as int;
      if (nextTop != candidate + step) break;
      candidate = nextTop;
    }

    if (candidate != fromTopIndex) {
      unawaited(widget.doc.reorderLayer(fromTopIndex, candidate));
    }
  }

  IconData _iconForType(Object? type) => switch (type) {
    'Knob' => Icons.radio_button_checked,
    'Slider' => Icons.tune,
    'Button' => Icons.toggle_on_outlined,
    'Label' => Icons.title,
    'Image' => Icons.image_outlined,
    _ => Icons.layers_outlined,
  };

  Widget _buildRow(
    BuildContext context,
    Json node,
    int index, {
    required bool reorderable,
  }) {
    final doc = widget.doc;
    final colours = Theme.of(context).colorScheme;
    final id = node['id'] as String;
    final name = displayName(node['name'] ?? node['type']);
    final selected = doc.selectedIds.contains(id);
    final hidden = doc.hiddenLayers.contains(id);
    final locked = doc.lockedLayers.contains(id);
    final readOnly = node['editable'] != true && node['definitionEditable'] != true;
    final editableRoot = _isEditableRoot(node);

    final baseFg = selected ? colours.onPrimaryContainer : colours.onSurface;
    final subtleFg = (selected ? colours.onPrimaryContainer : colours.onSurfaceVariant).withValues(
      alpha: 0.45,
    );
    final activeFlagFg = selected ? colours.onPrimaryContainer : colours.primary;
    final btnHeight = widget.compact ? 44.0 : 34.0;
    final flagWidth = widget.compact ? 36.0 : 26.0;

    return Padding(
      key: ValueKey(id),
      padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 1),
      child: Material(
        color: selected ? colours.primaryContainer : Colors.transparent,
        borderRadius: BorderRadius.circular(8),
        child: Row(
          children: [
            if (reorderable)
              if (editableRoot)
                ReorderableDragStartListener(
                  index: index,
                  child: MouseRegion(
                    cursor: SystemMouseCursors.grab,
                    child: Tooltip(
                      message: 'Drag to reorder',
                      child: SizedBox(
                        width: widget.compact ? 28 : 20,
                        height: btnHeight,
                        child: Icon(Icons.drag_indicator, size: 15, color: subtleFg),
                      ),
                    ),
                  ),
                )
              else
                SizedBox(width: widget.compact ? 28 : 20)
            else if (!_isRootLayer(node))
              const SizedBox(width: 8),
            Expanded(
              child: InkWell(
                borderRadius: BorderRadius.circular(7),
                onTap: doc.busy
                    ? null
                    : () {
                        final shift = HardwareKeyboard.instance.isShiftPressed;
                        doc.selectNode(id, toggle: shift);
                        if (!shift) {
                          (widget.onLayerSelected ?? widget.onInspect ?? widget.onPicked)?.call();
                        }
                      },
                child: Row(
                  children: [
                    IconButton(
                      tooltip: selected ? 'Remove from selection' : 'Add to selection',
                      onPressed: doc.busy ? null : () => doc.selectNode(id, toggle: true),
                      padding: EdgeInsets.zero,
                      constraints: BoxConstraints.tightFor(
                        width: widget.compact ? 40 : 30,
                        height: btnHeight,
                      ),
                      icon: Icon(
                        selected ? Icons.check_circle_outline : _iconForType(node['type']),
                        size: 17,
                        color: baseFg.withValues(alpha: hidden ? 0.55 : 1.0),
                      ),
                    ),
                    Expanded(
                      child: Tooltip(
                        message:
                            '$name · ${displayName(node['type'])}${readOnly ? ' · Read only' : ''}',
                        child: Text(
                          name,
                          maxLines: 2,
                          overflow: TextOverflow.ellipsis,
                          style: TextStyle(
                            fontSize: 13,
                            color: baseFg.withValues(alpha: hidden ? 0.55 : 1.0),
                          ),
                        ),
                      ),
                    ),
                  ],
                ),
              ),
            ),
            IconButton(
              tooltip: hidden ? 'Show in editor' : 'Hide in editor',
              onPressed: doc.busy ? null : () => doc.toggleHidden(id),
              padding: EdgeInsets.zero,
              constraints: BoxConstraints.tightFor(width: flagWidth, height: btnHeight),
              icon: Icon(
                hidden ? Icons.visibility_off_outlined : Icons.visibility_outlined,
                size: 16,
                color: hidden ? activeFlagFg : subtleFg,
              ),
            ),
            IconButton(
              tooltip: locked
                  ? 'Unlock in editor'
                  : (readOnly ? 'Lock in editor (read-only)' : 'Lock in editor'),
              onPressed: doc.busy ? null : () => doc.toggleLocked(id),
              padding: EdgeInsets.zero,
              constraints: BoxConstraints.tightFor(width: flagWidth, height: btnHeight),
              icon: Icon(
                locked ? Icons.lock_outline : Icons.lock_open_outlined,
                size: 16,
                color: locked ? activeFlagFg : subtleFg,
              ),
            ),
          ],
        ),
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final doc = widget.doc;
    final colours = Theme.of(context).colorScheme;
    final allLayers = doc.nodes.where(isLayerShown).toList();
    if (allLayers.isEmpty) {
      return const Center(child: Text('No layers on this screen.'));
    }

    final showChips = allLayers.length > 4;
    final activeFilter = showChips ? _filter : _LayerFilter.all;
    final isUnfiltered = _query.trim().isEmpty && activeFilter == _LayerFilter.all;
    final canReorder =
        isUnfiltered && !doc.busy && !doc.livePreview && doc.projection?['editablePage'] == true;

    final filtered = isUnfiltered
        ? allLayers
        : [
            for (final node in allLayers)
              if (_matchesFilter(node, activeFilter) && _matchesQuery(node, _query)) node,
          ];

    final showMatchCount =
        !isUnfiltered || (!canReorder && !doc.busy);
    final layerNoun = allLayers.length == 1 ? 'layer' : 'layers';
    final countLabel = isUnfiltered
        ? '${allLayers.length} $layerNoun'
        : '${filtered.length} of ${allLayers.length} $layerNoun';

    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Padding(
          padding: const EdgeInsets.fromLTRB(8, 6, 8, 4),
          child: TextField(
            controller: _searchController,
            onChanged: (value) => setState(() => _query = value),
            style: const TextStyle(fontSize: 13),
            decoration: InputDecoration(
              hintText: 'Search layers…',
              isDense: true,
              contentPadding: const EdgeInsets.symmetric(horizontal: 8, vertical: 8),
              prefixIcon: const Icon(Icons.search, size: 16),
              prefixIconConstraints: const BoxConstraints(minWidth: 32, minHeight: 32),
              suffixIcon: _query.isEmpty
                  ? null
                  : IconButton(
                      tooltip: 'Clear search',
                      padding: EdgeInsets.zero,
                      constraints: const BoxConstraints.tightFor(width: 28, height: 28),
                      onPressed: _clearSearch,
                      icon: const Icon(Icons.close, size: 15),
                    ),
              suffixIconConstraints: const BoxConstraints(minWidth: 28, minHeight: 28),

            ),
          ),
        ),
        if (showChips)
          Padding(
            padding: const EdgeInsets.fromLTRB(8, 2, 8, 4),
            child: Wrap(
              spacing: 4,
              runSpacing: 4,
              children: [
                for (final option in _LayerFilter.values)
                  ChoiceChip(
                    label: Text(option.label),
                    labelStyle: const TextStyle(fontSize: 11),
                    labelPadding: const EdgeInsets.symmetric(horizontal: 6),
                    padding: EdgeInsets.zero,
                    showCheckmark: false,
                    visualDensity: VisualDensity.compact,
                    materialTapTargetSize: MaterialTapTargetSize.shrinkWrap,
                    shape: const StadiumBorder(),
                    side: BorderSide.none,
                    backgroundColor: colours.surfaceContainerHigh,
                    selected: activeFilter == option,
                    onSelected: (_) => setState(() => _filter = option),
                  ),
              ],
            ),
          ),
        if (showMatchCount)
          Padding(
            padding: const EdgeInsets.fromLTRB(10, 0, 10, 4),
            child: Row(
              children: [
                Expanded(
                  child: Text(
                    countLabel,
                    style: TextStyle(fontSize: 11, color: colours.onSurfaceVariant),
                  ),
                ),
                if (!isUnfiltered)
                  InkWell(
                    borderRadius: BorderRadius.circular(4),
                    onTap: _clearAll,
                    child: Padding(
                      padding: const EdgeInsets.symmetric(horizontal: 4, vertical: 2),
                      child: Text(
                        'Reset',
                        style: TextStyle(fontSize: 11, color: colours.primary),
                      ),
                    ),
                  ),
              ],
            ),
          ),
        Expanded(
          child: filtered.isEmpty
              ? Center(
                  child: Padding(
                    padding: const EdgeInsets.all(16),
                    child: Column(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        const Text('No matching layers.', textAlign: TextAlign.center),
                        const SizedBox(height: 8),
                        TextButton(
                          onPressed: _clearAll,
                          child: const Text('Clear filters'),
                        ),
                      ],
                    ),
                  ),
                )
              : canReorder
              ? ReorderableListView.builder(
                  key: const PageStorageKey('layers-list'),
                  buildDefaultDragHandles: false,
                  proxyDecorator: (child, _, _) => Material(
                    elevation: 4,
                    borderRadius: BorderRadius.circular(7),
                    color: Colors.transparent,
                    child: child,
                  ),
                  itemCount: filtered.length,
                  onReorderItem: (oldIndex, newIndex) => _handleReorder(filtered, oldIndex, newIndex),
                  itemBuilder: (context, i) =>
                      _buildRow(context, filtered[i], i, reorderable: true),
                )
              : ListView.builder(
                  key: const PageStorageKey('layers-list'),
                  itemCount: filtered.length,
                  itemBuilder: (context, i) =>
                      _buildRow(context, filtered[i], i, reorderable: false),
                ),
        ),
      ],
    );
  }
}
