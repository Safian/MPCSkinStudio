// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;

import 'package:flutter/widgets.dart' as fw show Draggable, pointerDragAnchorStrategy;
import 'package:material_ui/material_ui.dart';

import 'canvas.dart';
import 'component_library.dart';
import 'control_replacement.dart';
import 'document.dart';
import 'tool_bridge.dart';

/// The Library tab: every element that can be placed, drawn as it looks on the device. The MPC's own widgets
/// (SDK widget catalogue) only: nothing from a plugin's skin. Tap for automatic placement or drag onto the board.
class CataloguePanel extends StatefulWidget {
  const CataloguePanel({
    super.key,
    required this.doc,
    this.compact = false,
    this.onPicked,
    this.onInspect,
    this.onChoose,
    this.allowedItems,
  });
  final bool compact;
  final VoidCallback? onPicked;
  final VoidCallback? onInspect;
  final ValueChanged<Json>? onChoose;
  final Set<String>? allowedItems;
  final StudioDocument doc;
  @override
  State<CataloguePanel> createState() => _CataloguePanelState();
}

class _CataloguePanelState extends State<CataloguePanel> {
  final search = TextEditingController();
  Json? replacementTarget;

  Future<void> _pick(Json item, {bool replacing = false}) async {
    final doc = widget.doc;
    if (doc.busy || doc.livePreview) return;
    if (widget.onChoose case final ValueChanged<Json> select) {
      select(item);
      return;
    }
    if (replacing) {
      if (!identical(doc.selected, replacementTarget) || !doc.canReplaceControl(item)) return;
      await doc.replaceControl(item);
    } else {
      await doc.insertCatalogue(item);
    }
    if (mounted && doc.error == null) widget.onPicked?.call();
  }

  String query = '';
  static const labels = {
    'sdk:slider-generic': 'Fader',
    'sdk:knob-bipolar': 'Bipolar knob',
    'sdk:knob-nolabel': 'Knob without text',
    'sdk:halo': 'Value arc',
    'sdk:slider-bar-h': 'Horizontal bar',
    'sdk:slider-bar-v': 'Vertical bar',
    'sdk:slider-bar-bipolar': 'Bipolar bar',
    'sdk:button-radio': 'Choice buttons',
    'sdk:indicator': 'Indicator light',
    'sdk:separator-h': 'Horizontal line',
    'sdk:separator-v': 'Vertical line',
    'sdk:image': 'Image or fill',
    'sdk:plotter': 'Value graph',
  };

  @override
  void dispose() {
    search.dispose();
    super.dispose();
  }

  String _title(Json item) => labels[item['id']] ?? item['title'].toString();
  String _description(Json item) => switch (item['id']) {
    'sdk:combobox' => 'Choose an option from a list. A plain parameter leaves this list empty.',
    'sdk:slider-generic' => 'Show the parameter name and value with a slider.',
    'sdk:knob-nolabel' => 'Use a separate label for the name or value.',
    'sdk:knob-value' => 'Drag the value to adjust it.',
    'sdk:button-toggle' => 'Switch between two images for on and off.',
    'sdk:indicator' => 'Light up at a specific value. This is a display only.',
    'sdk:meter' => 'Show the level reported by the plugin.',
    'sdk:focus' => 'Highlight the control selected on the MPC.',
    'sdk:envelope-adsr' => 'Adjust attack, decay, sustain and release.',
    'sdk:path' => 'Draw a custom outline.',
    _ => item['note']?.toString() ?? '',
  };
  final Set<String> closed = {};
  static const thumb = Size(126, 76);
  static const board = Color(0xff1e1d1e);

  bool _matches(String group, Json item) {
    if (query.isEmpty) return true;
    final text =
        '$group ${_title(item)} ${_description(item)} ${item['title']} ${item['note']} ${item['type']}';
    return query.split(RegExp(r'\s+')).every(text.toLowerCase().contains);
  }

  Widget _thumbnail(Json item) {
    final doc = widget.doc;
    final size = (item['size'] as List).cast<num>();
    final repeat = (item['radio'] as num?)?.toInt() ?? 1;
    final footprint = catalogueFootprint(item);
    final w = footprint.width, h = footprint.height;
    // Small parts are enlarged up to 2x so a 6 px lamp is still visible; large panels shrink to fit.
    final scale = math.min(2.0, math.min((thumb.width - 8) / w, (thumb.height - 8) / h));
    final nodes = (item['nodes'] as List).cast<Json>();
    return Container(
      width: thumb.width,
      height: thumb.height,
      color: board,
      alignment: Alignment.center,
      child: SizedBox(
        width: w * scale,
        height: h * scale,
        child: Stack(
          clipBehavior: Clip.hardEdge,
          children: [
            for (var copy = 0; copy < repeat; copy++)
              for (final node in nodes)
                if (((node['rect'] as List)[2] as num) > 0 &&
                    ((node['rect'] as List)[3] as num) > 0)
                  Positioned(
                    left: (((node['rect'] as List)[0] as num) + copy * (size[0] + 8)) * scale,
                    top: ((node['rect'] as List)[1] as num) * scale,
                    width: ((node['rect'] as List)[2] as num) * scale,
                    height: ((node['rect'] as List)[3] as num) * scale,
                    child: ClipRect(
                      child: nodeFace(
                        doc,
                        repeat > 1 ? {...node, 'name': '${copy + 1}'} : node,
                        [for (final v in node['rect'] as List) (v as num).toDouble()],
                        scale,
                        '',
                      ),
                    ),
                  ),
          ],
        ),
      ),
    );
  }

  Widget _tile(Json item, bool replacing) {
    final doc = widget.doc;
    final enabled = !doc.busy && !doc.livePreview && doc.projection?['editablePage'] == true;
    final tile = Tooltip(
      message:
          '${widget.onChoose != null
              ? 'Choose'
              : replacing
              ? 'Replace with'
              : 'Add'} ${_title(item)}\n${_description(item)}',
      waitDuration: const Duration(milliseconds: 500),
      child: InkWell(
        onTap: enabled ? () => _pick(item, replacing: replacing) : null,
        child: Opacity(
          opacity: enabled ? 1 : 0.55,
          child: Padding(
            padding: const EdgeInsets.all(4),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.center,
              children: [
                FittedBox(fit: BoxFit.scaleDown, child: _thumbnail(item)),
                const SizedBox(height: 5),
                SizedBox(
                  width: thumb.width,
                  child: Text(
                    _title(item),
                    maxLines: 2,
                    overflow: TextOverflow.ellipsis,
                    textAlign: TextAlign.center,
                    style: const TextStyle(fontSize: 13, fontWeight: FontWeight.w500),
                  ),
                ),
              ],
            ),
          ),
        ),
      ),
    );
    if (!enabled || replacing || widget.onChoose != null) return tile;
    return fw.Draggable<CatalogueDrag>(
      data: CatalogueDrag(item, doc.projection!),
      // Let the vertical list win scroll gestures. Anchor drops at the pointer,
      // independent of where the user grabbed the thumbnail.
      affinity: Axis.horizontal,
      dragAnchorStrategy: fw.pointerDragAnchorStrategy,
      maxSimultaneousDrags: 1,
      feedback: Opacity(opacity: 0.8, child: _thumbnail(item)),
      child: tile,
    );
  }

  @override
  Widget build(BuildContext context) {
    final doc = widget.doc;
    if (doc.generic) {
      return const Center(
        child: Padding(
          padding: EdgeInsets.all(16),
          child: Text('Use the Dashboard in the editor menu to reuse controls from this plugin.'),
        ),
      );
    }
    final canReplace =
        widget.onChoose == null &&
        doc.kitGroups.any(
          (group) => (group['items'] as List).cast<Json>().any(doc.canReplaceControl),
        );
    // Adding an element selects it. Keep Add active until the user explicitly
    // requests a replacement for this particular selection.
    if (!identical(replacementTarget, doc.selected) || doc.selectedIds.length != 1) {
      replacementTarget = null;
    }
    final replacing = canReplace && replacementTarget != null;
    return Column(
      children: [
        if (canReplace)
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 8),
            child: SegmentedButton<bool>(
              segments: const [
                ButtonSegment(value: false, label: Text('Add')),
                ButtonSegment(value: true, label: Text('Replace')),
              ],
              selected: {replacing},
              onSelectionChanged: (mode) => setState(() {
                replacementTarget = mode.first ? doc.selected : null;
                search.clear();
                query = '';
              }),
            ),
          ),
        Expanded(
          child: doc.kitGroups.isEmpty
              ? const Center(child: CircularProgressIndicator())
              : LayoutBuilder(
                  builder: (_, bounds) => _elements(
                    doc,
                    bounds.maxWidth < 230
                        ? 1
                        : widget.compact
                        ? math.max(2, (bounds.maxWidth / 140).floor())
                        : 2,
                    replacing,
                  ),
                ),
        ),
      ],
    );
  }

  Widget _elements(StudioDocument doc, int columns, bool replacing) {
    final matches = <Json>[];
    final rows = <Widget Function()>[];
    for (final group in doc.kitGroups) {
      final title = group['title'] as String;
      final items = (group['items'] as List)
          .cast<Json>()
          .where(
            (item) =>
                (widget.allowedItems?.contains(item['id']) ?? true) &&
                (!replacing || doc.canReplaceControl(item)) &&
                _matches(title, item),
          )
          .toList();
      if (items.isEmpty) continue;
      if (query.isNotEmpty) matches.addAll(items);
      final groupKey = '$replacing:$title';
      final open = query.isNotEmpty || !closed.contains(groupKey);
      rows.add(
        () => InkWell(
          onTap: query.isNotEmpty
              ? null
              : () => setState(
                  () => closed.contains(groupKey) ? closed.remove(groupKey) : closed.add(groupKey),
                ),
          child: Container(
            constraints: const BoxConstraints(minHeight: 48),
            padding: const EdgeInsets.symmetric(horizontal: 12),
            child: Row(
              children: [
                Expanded(
                  child: Text(
                    '$title (${items.length})',
                    style: const TextStyle(fontWeight: FontWeight.bold),
                  ),
                ),
                if (query.isEmpty) Icon(open ? Icons.expand_less : Icons.expand_more, size: 18),
              ],
            ),
          ),
        ),
      );
      if (!open) continue;
      for (var i = 0; i < items.length; i += columns) {
        final slice = items.sublist(i, math.min(i + columns, items.length));
        rows.add(
          () => Padding(
            padding: const EdgeInsets.symmetric(horizontal: 8),
            child: Row(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                for (final item in slice) Expanded(child: Center(child: _tile(item, replacing))),
                if (slice.length < columns) Spacer(flex: columns - slice.length),
              ],
            ),
          ),
        );
      }
    }
    if (rows.isEmpty) {
      rows.add(
        () => const Padding(
          padding: EdgeInsets.all(16),
          child: Text('No matching elements. Try another name.'),
        ),
      );
    }
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Padding(
          padding: const EdgeInsets.fromLTRB(12, 8, 12, 4),
          child: TextField(
            controller: search,
            decoration: InputDecoration(
              prefixIcon: const Icon(Icons.search, size: 20),
              hintText: 'Search elements',
              suffixIcon: search.text.isEmpty
                  ? null
                  : IconButton(
                      tooltip: 'Clear search',
                      icon: const Icon(Icons.clear, size: 20),
                      onPressed: () => setState(() {
                        search.clear();
                        query = '';
                      }),
                    ),
            ),
            onSubmitted: (value) {
              if (query.isEmpty ||
                  value.trim().toLowerCase() != query ||
                  doc.projection?['editablePage'] != true) {
                return;
              }
              final exact = matches.where((item) => _title(item).toLowerCase() == query);
              final item = matches.length == 1 ? matches.single : exact.singleOrNull;
              if (item != null) _pick(item, replacing: replacing);
            },
            onChanged: (v) => setState(() => query = v.trim().toLowerCase()),
          ),
        ),
        if (replacing)
          const Padding(
            padding: EdgeInsets.fromLTRB(12, 6, 12, 4),
            child: Text(
              'Choose a new type. The position, parameter and Q-Link stay the same.',
              style: TextStyle(fontSize: 13),
            ),
          )
        else if (query.isEmpty && widget.onChoose == null)
          SizedBox(
            height: 48,
            child: TextButton.icon(
              onPressed: doc.busy || doc.source == null
                  ? null
                  : () => showComponentLibrary(
                      context,
                      doc,
                      onPicked: widget.onPicked,
                      onInspect: widget.onInspect,
                    ),
              icon: const Icon(Icons.widgets_outlined, size: 20),
              label: const Text('Shared components'),
            ),
          ),
        if (doc.projection?['editablePage'] != true)
          const Padding(
            padding: EdgeInsets.fromLTRB(12, 4, 12, 4),
            child: Text('Open an editable screen to add elements.', style: TextStyle(fontSize: 13)),
          ),
        Expanded(
          child: ListView.builder(
            key: ValueKey(replacing),
            itemCount: rows.length,
            itemBuilder: (_, i) => rows[i](),
          ),
        ),
      ],
    );
  }
}
