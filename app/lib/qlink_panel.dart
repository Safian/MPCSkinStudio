// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

import 'display_names.dart';
import 'document.dart';
import 'inspector_panel.dart' show ParameterPicker, parameterName;
import 'qlink_selection.dart';
import 'studio_theme.dart';
import 'tool_bridge.dart';

extension PhysicalLinkAssignment on StudioDocument {
  /// Move a control to a new slot. If both slots are occupied, swap their
  /// assignments in one snapshot so undo restores the entire bank.
  Future<void> assignPhysicalLink(int slot, int parameter, Json expectedProjection) async {
    if (busy || livePreview || !identical(projection, expectedProjection)) return;
    final revision = expectedProjection['revision'];
    if (revision is! String || revision != inspection?['revision']) return;
    final links = expectedProjection['qlinks']?['Q-Links'] as Json?;
    if (links == null || slot < 1 || slot > 16 || parameter < 0) return;
    final displaced = links['Q-Link $slot'];
    if (displaced == parameter) return;
    final old = [
      for (var i = 1; i <= 16; i++)
        if (slotValue(links, i) == parameter) i,
    ];
    if (old.length > 1 || displaced is! int || displaced < -1) {
      reportError(const BridgeException('Use the Q-Link editor to resolve ambiguous assignments.'));
      return;
    }
    await editPalette([
      if (old.isNotEmpty) {'op': 'setQLink', 'slot': old.single, 'parameter': displaced},
      {'op': 'setQLink', 'slot': slot, 'parameter': parameter},
    ], revision);
  }
}

/// The page's physical assignments. The preview values belong to the document,
/// so a bank change never resets a dial or creates a new edit.
class QLinkStrip extends StatefulWidget {
  const QLinkStrip({super.key, required this.doc});
  final StudioDocument doc;

  @override
  State<QLinkStrip> createState() => _QLinkStripState();
}

class _QLinkStripState extends State<QLinkStrip> {
  int bank = 0;
  Object? lastScreen;
  Object? lastSelection;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: widget.doc,
    builder: (context, _) {
      final doc = widget.doc;
      final colours = Theme.of(context).colorScheme;
      final projection = doc.projection;
      final links = projection?['qlinks']?['Q-Links'] as Json?;
      if (projection == null || links == null) {
        return const Center(child: Text('No Q-Link assignments available on this screen.'));
      }
      final highlighted = doc.highlightedQLinkSlots;
      final targets = doc.qLinkTargets(links);
      final explicit = doc.selectedQLinkSlot;
      final primary = controlParameter(doc.selected);
      final first = explicit != null && highlighted.contains(explicit)
          ? explicit
          : highlighted.where((slot) => slotValue(links, slot) == primary).firstOrNull ??
                highlighted.firstOrNull;
      final selected = doc.livePreview
          ? doc.previewParameter
          : explicit == first && first != null
          ? slotValue(links, first)
          : primary;
      final used = [
        for (var i = 1; i <= 16; i++)
          if (slotValue(links, i) != null) i,
      ];
      final screen = (doc.screen?['tab'], doc.screen?['screen'], doc.screen?['name']);
      if (screen != lastScreen) {
        lastScreen = screen;
        bank = used.isNotEmpty && used.first > 8 ? 1 : 0;
        lastSelection = null;
      }
      final selection = (
        doc.screen?['tab'],
        doc.screen?['screen'],
        doc.selectedId,
        doc.livePreview,
        doc.previewParameter,
        first,
      );
      if (lastSelection != selection) {
        if (first != null) bank = (first - 1) ~/ 8;
        lastSelection = selection;
      }
      final current = doc.selectedIds.length == 1 && !doc.livePreview ? selected : null;
      final empty = !used.any((slot) => (slot - 1) ~/ 8 == bank);
      final hint = doc.livePreview
          ? 'No assignments in this bank.'
          : current == null
          ? 'Choose a slot to assign a parameter.'
          : '${first == null ? 'Assign' : 'Move'} ${parameterName(doc, current)} to a slot.';
      void editAll() => showDialog<void>(
        context: context,
        builder: (_) => QLinkEditor(doc: doc),
      );
      return DecoratedBox(
        decoration: BoxDecoration(
          color: colours.surface,
          border: Border(top: BorderSide(color: colours.outlineVariant)),
        ),
        child: Padding(
          padding: const EdgeInsets.fromLTRB(12, 4, 12, 10),
          child: Column(
            children: [
              SizedBox(
                height: 48,
                child: Row(
                  children: [
                    Icon(Icons.link, size: 20, color: colours.primary),
                    const SizedBox(width: 8),
                    Expanded(
                      child: LayoutBuilder(
                        builder: (_, bounds) => Row(
                          children: [
                            Flexible(
                              child: Text(
                                bounds.maxWidth < 175 ? 'Q-Links' : 'Q-Link assignments',
                                maxLines: 1,
                                overflow: TextOverflow.ellipsis,
                                style: TextStyle(
                                  color: colours.onSurface,
                                  fontSize: 16,
                                  fontWeight: FontWeight.w700,
                                ),
                              ),
                            ),
                            if (bounds.maxWidth > 230)
                              Padding(
                                padding: const EdgeInsets.only(left: 10),
                                child: Text(
                                  '${used.length}/16',
                                  style: TextStyle(color: colours.onSurfaceVariant, fontSize: 13),
                                ),
                              ),
                          ],
                        ),
                      ),
                    ),
                    for (var i = 0; i < 2; i++)
                      TextButton(
                        style: TextButton.styleFrom(
                          backgroundColor: bank == i
                              ? colours.primaryContainer
                              : Colors.transparent,
                          foregroundColor: bank == i ? colours.primary : colours.onSurfaceVariant,
                          minimumSize: const Size(54, 36),
                          padding: const EdgeInsets.symmetric(horizontal: 8),
                          shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(7)),
                        ),
                        onPressed: () => setState(() => bank = i),
                        child: Text(i == 0 ? '1 – 8' : '9 – 16'),
                      ),
                    if (!doc.livePreview)
                      TextButton.icon(
                        icon: const Icon(Icons.tune, size: 17),
                        label: const Text('Edit all'),
                        onPressed: doc.busy ? null : editAll,
                      ),
                  ],
                ),
              ),
              if (empty)
                Padding(
                  padding: const EdgeInsets.only(bottom: 6),
                  child: Align(
                    alignment: Alignment.centerLeft,
                    child: Text(
                      hint,
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                      style: TextStyle(color: colours.onSurfaceVariant, fontSize: 13),
                    ),
                  ),
                ),
              Expanded(
                child: LayoutBuilder(
                  builder: (context, constraints) {
                    final width = math.max(52.0, constraints.maxWidth / 8);
                    return ListView.builder(
                      key: ValueKey(bank),
                      scrollDirection: Axis.horizontal,
                      itemCount: 8,
                      itemExtent: width,
                      itemBuilder: (context, i) {
                        final slot = bank * 8 + i + 1;
                        final parameter = slotValue(links, slot);
                        final control = targets[parameter];
                        final name = parameter == null ? '' : parameterName(doc, parameter);
                        final settings = doc.preview.settings[parameter];
                        final value = doc.livePreview
                            ? doc.preview.value(parameter)
                            : (settings?.normalized ?? doc.preview.value(parameter));
                        final label =
                            settings == null && control != null && name == 'Parameter $parameter'
                            ? displayName(control['name'])
                            : name;
                        final active = highlighted.contains(slot);
                        final action = doc.livePreview
                            ? (parameter == null ? 'Unassigned' : 'Preview $name')
                            : parameter != null
                            ? '${control == null ? 'Edit' : 'Select'} $label · #$parameter'
                            : current == null
                            ? 'Choose a parameter'
                            : 'Assign ${parameterName(doc, current)}';
                        final enabled = !doc.busy && (!doc.livePreview || parameter != null);
                        return Padding(
                          padding: EdgeInsets.fromLTRB(3, 0, 3, empty ? 10 : 0),
                          child: Tooltip(
                            message: settings == null
                                ? 'Q-Link $slot · $action'
                                : 'Q-Link $slot · $action · ${settings.formatNormalized(value)}',
                            child: Material(
                              color: active
                                  ? colours.primaryContainer
                                  : parameter == null
                                  ? colours.surface
                                  : colours.surfaceContainerLow,
                              shape: RoundedRectangleBorder(
                                borderRadius: BorderRadius.circular(10),
                                side: BorderSide(
                                  color: active ? colours.primary : colours.outlineVariant,
                                ),
                              ),
                              child: InkWell(
                                borderRadius: BorderRadius.circular(10),
                                onTap: !enabled
                                    ? null
                                    : () async {
                                        if (parameter != null && doc.livePreview) {
                                          doc.selectPreviewParameter(parameter);
                                        } else if (control != null) {
                                          doc.selectQLinkControl(slot, control);
                                        } else if (parameter != null) {
                                          await _editLink(context, doc, projection, slot, name);
                                        } else if (current != null) {
                                          await doc.assignPhysicalLink(slot, current, projection);
                                        } else {
                                          await _pickLink(context, doc, projection, slot);
                                        }
                                      },
                                child: parameter == null
                                    ? Center(
                                        child: Text(
                                          slot.toString().padLeft(2, '0'),
                                          style: TextStyle(
                                            fontWeight: FontWeight.w600,
                                            fontSize: 14,
                                            color: current == null
                                                ? colours.onSurfaceVariant
                                                : colours.primary,
                                          ),
                                        ),
                                      )
                                    : Stack(
                                        children: [
                                          Positioned(
                                            top: 5,
                                            left: 7,
                                            child: Text(
                                              slot.toString().padLeft(2, '0'),
                                              style: TextStyle(
                                                color: active
                                                    ? colours.primary
                                                    : colours.onSurfaceVariant,
                                                fontSize: 11,
                                                fontWeight: FontWeight.w600,
                                              ),
                                            ),
                                          ),
                                          Positioned.fill(
                                            top: 14,
                                            bottom: 25,
                                            child: Center(
                                              child: CustomPaint(
                                                size: const Size.square(36),
                                                painter: _QDial(
                                                  value.clamp(0, 1).toDouble(),
                                                  active,
                                                  colours,
                                                ),
                                              ),
                                            ),
                                          ),
                                          if (control == null && !doc.livePreview)
                                            Positioned(
                                              top: 5,
                                              right: 6,
                                              child: Icon(
                                                Icons.edit_outlined,
                                                size: 14,
                                                color: colours.onSurfaceVariant,
                                              ),
                                            ),
                                          Positioned(
                                            left: 4,
                                            right: 4,
                                            bottom: 7,
                                            child: Text(
                                              label,
                                              maxLines: 1,
                                              textAlign: TextAlign.center,
                                              overflow: TextOverflow.ellipsis,
                                              style: TextStyle(
                                                fontSize: 12,
                                                fontWeight: FontWeight.w600,
                                                color: active ? colours.primary : colours.onSurface,
                                              ),
                                            ),
                                          ),
                                        ],
                                      ),
                              ),
                            ),
                          ),
                        );
                      },
                    );
                  },
                ),
              ),
            ],
          ),
        ),
      );
    },
  );
}

class _QDial extends CustomPainter {
  const _QDial(this.value, this.active, this.colours);
  final ColorScheme colours;
  final double value;
  final bool active;

  @override
  void paint(Canvas canvas, Size size) {
    final center = size.center(Offset.zero);
    final radius = size.shortestSide / 2 - 2;
    if (radius <= 0) return;
    final dial = Rect.fromCircle(center: center, radius: radius);
    final paint = Paint()..color = colours.surface;
    canvas.drawCircle(center, radius, paint);
    paint
      ..style = PaintingStyle.stroke
      ..strokeCap = StrokeCap.round
      ..strokeWidth = 3
      ..color = colours.outlineVariant;
    const start = 3 * math.pi / 4, sweep = 3 * math.pi / 2;
    canvas.drawArc(dial, start, sweep, false, paint);
    canvas.drawArc(
      dial,
      start,
      sweep * value,
      false,
      paint..color = active ? colours.primary : colours.onSurfaceVariant,
    );
    final direction = Offset.fromDirection(start + sweep * value, radius);
    canvas.drawLine(
      center + direction * .3,
      center + direction * .7,
      paint
        ..color = colours.onSurface
        ..strokeWidth = 2,
    );
  }

  @override
  bool shouldRepaint(_QDial oldDelegate) =>
      value != oldDelegate.value || active != oldDelegate.active || colours != oldDelegate.colours;
}

Future<void> _editLink(
  BuildContext context,
  StudioDocument doc,
  Json projection,
  int slot,
  String name,
) async {
  final change = await showDialog<bool>(
    context: context,
    builder: (c) => SimpleDialog(
      title: Text('Q-Link $slot · $name'),
      children: [
        const Padding(
          padding: EdgeInsets.fromLTRB(24, 0, 24, 12),
          child: Text('No visible control on this screen uses this parameter.'),
        ),
        SimpleDialogOption(
          onPressed: () => Navigator.pop(c, true),
          child: const Text('Change parameter'),
        ),
        SimpleDialogOption(
          onPressed: () => Navigator.pop(c, false),
          child: const Text('Clear assignment'),
        ),
        SimpleDialogOption(onPressed: () => Navigator.pop(c), child: const Text('Cancel')),
      ],
    ),
  );
  if (change == null ||
      !context.mounted ||
      doc.busy ||
      doc.livePreview ||
      !identical(projection, doc.projection)) {
    return;
  }
  if (change) {
    await _pickLink(context, doc, projection, slot);
  } else {
    await doc.setQLink(slot, -1, projection);
  }
}

Future<void> _pickLink(BuildContext context, StudioDocument doc, Json projection, int slot) async {
  final value = await showDialog<int>(
    context: context,
    builder: (_) => ParameterPicker(items: doc.parameters),
  );
  if (value != null && context.mounted && !doc.busy && !doc.livePreview) {
    await doc.setQLink(slot, value, projection);
  }
}

class QLinkEditor extends StatelessWidget {
  const QLinkEditor({super.key, required this.doc});
  final StudioDocument doc;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: doc,
    builder: (context, _) {
      final projection = doc.projection;
      final row = projection?['qlinks'] as Json?;
      final links = row?['Q-Links'] as Json?;
      if (projection == null || row == null || links == null) {
        return AlertDialog(
          title: const Text('No Q-Link row on this screen'),
          actions: [
            TextButton(onPressed: () => Navigator.pop(context), child: const Text('Close')),
          ],
        );
      }
      final targets = doc.qLinkTargets(links);
      final highlighted = doc.highlightedQLinkSlots;
      final directions = (projection['qlinkDirections'] as List? ?? []).cast<String>();
      return AlertDialog(
        insetPadding: const EdgeInsets.symmetric(horizontal: 12, vertical: 12),
        title: const Text('Q-Link editor'),
        content: SizedBox(
          width: 680,
          height: 480,
          child: ListView(
            children: [
              Text(projection['name'].toString(), style: Theme.of(context).textTheme.titleMedium),
              const SizedBox(height: 8),
              const Text('Bank direction'),
              DropdownButton<String>(
                isExpanded: true,
                value: directions.contains(row['Bank Direction'])
                    ? row['Bank Direction'] as String
                    : null,
                items: [for (final d in directions) DropdownMenuItem(value: d, child: Text(d))],
                onChanged: doc.busy
                    ? null
                    : (v) {
                        if (v != null) doc.setQLinkDirection(v, projection);
                      },
              ),
              const Text(
                'Choose a parameter for each slot. Use the unlink button to clear an assignment.',
              ),
              const SizedBox(height: 8),
              for (var i = 1; i <= 16; i++)
                _slot(
                  context,
                  projection,
                  i,
                  slotValue(links, i),
                  targets[slotValue(links, i)],
                  highlighted.contains(i),
                ),
            ],
          ),
        ),
        actions: [TextButton(onPressed: () => Navigator.pop(context), child: const Text('Close'))],
      );
    },
  );

  Widget _slot(
    BuildContext context,
    Json projection,
    int slot,
    int? index,
    Json? target,
    bool active,
  ) {
    final label = index == null ? 'Unassigned' : parameterName(doc, index);
    final colours = Theme.of(context).colorScheme;
    return ColoredBox(
      color: active ? colours.primaryContainer : Colors.transparent,
      child: Row(
        children: [
          IconButton(
            tooltip: 'Show Q-Link $slot on canvas',
            icon: const Icon(Icons.my_location, size: 18),
            onPressed: doc.busy || target == null
                ? null
                : () {
                    doc.selectQLinkControl(slot, target);
                    Navigator.pop(context);
                  },
          ),
          SizedBox(
            width: 36,
            child: Text('Q$slot', style: const TextStyle(fontWeight: FontWeight.bold)),
          ),
          Expanded(
            child: Tooltip(
              message: label,
              child: TextButton(
                style: TextButton.styleFrom(alignment: Alignment.centerLeft),
                onPressed: doc.busy ? null : () => _pickLink(context, doc, projection, slot),
                child: Text(label, maxLines: 2, overflow: TextOverflow.ellipsis),
              ),
            ),
          ),
          IconButton(
            tooltip: 'Clear Q-Link $slot',
            onPressed: doc.busy || index == null ? null : () => doc.setQLink(slot, -1, projection),
            icon: const Icon(Icons.link_off, size: 18),
          ),
        ],
      ),
    );
  }
}
