// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async' show unawaited;
import 'dart:math' as math;

import 'package:file_picker/file_picker.dart';
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import 'artwork_repair.dart';
import 'asset_manager.dart';
import 'canvas.dart';
import 'component_background.dart';
import 'component_inspector.dart';
import 'control_replacement.dart';
import 'core/skin_structure.dart' show fontNames, fontStyles;
import 'display_names.dart';
import 'document.dart';
import 'generic_inspector.dart';
import 'geometry.dart';
import 'inspector_colour.dart';
import 'label_layout.dart' show nativeLabelPosition;
import 'metal_dial.dart';
import 'number_selection.dart';
import 'palette_editor.dart';
import 'parameter_editor.dart';
import 'parameter_settings.dart';
import 'platform/platform_info.dart';
import 'qlink_panel.dart';
import 'qlink_selection.dart';
import 'studio_theme.dart';
import 'tool_bridge.dart';
import 'wave_strip.dart';

String parameterName(StudioDocument doc, int index) {
  final custom = doc.preview.settings[index];
  if (custom != null) return custom.name;
  final row = doc.parameters.where((p) => p['index'] == index).firstOrNull;
  return _parameterTitle(row, index);
}

String _parameterTitle(Json? row, int index) {
  final name = row?['name']?.toString().trim() ?? '';
  if (name.isEmpty) return 'Parameter $index';
  // Keep the catalogue's spelling, including units and musical abbreviations.
  return name.contains('_') ? displayName(name) : name;
}

String _controlTitle(Json node) {
  final data = node['data'] as Json?;
  return switch (node['type']) {
    'Label' when data?['type'] == 'Name' => 'Parameter name',
    'Label' when data?['type'] == 'Value' => 'Parameter value',
    'Label' when data?['type'] == 'Text' => 'Text',
    'Knob' when data?['knobType'] == 'ValueSlider' => 'Value field',
    'Knob' when data?['knobType'] == 'GenericNoLabel' => 'Unlabelled knob',
    'Knob' when data?['polarity'] == 'BiPolar' => 'Bipolar knob',
    'Slider' when data?['sliderType'] == 'ColourBar' =>
      data?['isBipolar'] == true
          ? 'Bipolar bar'
          : data?['direction'] == 'Vertical'
          ? 'Vertical bar'
          : 'Horizontal bar',
    'ComboBox' => 'Drop-down',
    'HaloDisplay' => 'Value arc',
    'XYPad' => 'XY pad',
    _ => displayName(node['type']),
  };
}

class Inspector extends StatelessWidget {
  const Inspector({
    super.key,
    required this.doc,
    this.compact = false,
    this.quick = false,
    this.onExpand,
  });
  final StudioDocument doc;
  final bool compact, quick;
  final VoidCallback? onExpand;

  @override
  Widget build(BuildContext context) {
    final colours = Theme.of(context).colorScheme;
    const field = OutlineInputBorder(borderRadius: BorderRadius.all(Radius.circular(6)));
    return Material(
      color: colours.surface,
      child: InputDecorationTheme(
        filled: true,
        fillColor: colours.surfaceContainerLow,
        border: field,
        enabledBorder: field.copyWith(borderSide: BorderSide(color: colours.outlineVariant)),
        focusedBorder: field.copyWith(borderSide: BorderSide(color: colours.primary, width: 1.5)),
        contentPadding: const EdgeInsets.symmetric(horizontal: 10, vertical: 13),
        child: Builder(builder: _panel),
      ),
    );
  }

  Widget _section(BuildContext context, String text) => Padding(
    padding: const EdgeInsets.only(top: 8, bottom: 8),
    child: Text(text, style: Theme.of(context).textTheme.titleSmall),
  );

  Widget _field(BuildContext context, String label, String value, VoidCallback? action) {
    final colours = Theme.of(context).colorScheme;
    final enabled = action != null && !doc.busy;
    final title = Text(
      label,
      maxLines: 1,
      overflow: TextOverflow.ellipsis,
      style: TextStyle(color: colours.onSurfaceVariant, fontSize: 13),
    );
    final content = Text(
      value,
      maxLines: quick ? 1 : 2,
      overflow: TextOverflow.ellipsis,
      style: TextStyle(color: colours.onSurface, fontWeight: FontWeight.w500, fontSize: 14),
    );
    return Tooltip(
      message: '$label · $value',
      child: InkWell(
        onTap: enabled ? action : null,
        child: ConstrainedBox(
          constraints: const BoxConstraints(minHeight: 44),
          child: Row(
            children: [
              if (quick) ...[
                Expanded(child: content),
              ] else ...[
                Expanded(flex: 4, child: title),
                const SizedBox(width: 8),
                Expanded(
                  flex: 5,
                  child: Align(alignment: Alignment.centerRight, child: content),
                ),
              ],
              if (action != null) ...[
                const SizedBox(width: 4),
                Icon(Icons.expand_more, color: colours.onSurfaceVariant, size: 18),
              ],
            ],
          ),
        ),
      ),
    );
  }

  Widget _duplicate(Json node) => IconButton(
    tooltip: 'Duplicate layer',
    onPressed: doc.busy || doc.livePreview || doc.inspection?['revision'] is! String
        ? null
        : () => doc.duplicate(
            node,
            nodeRect(node).shift(const Offset(8, 8)),
            doc.inspection!['revision'] as String,
          ),
    icon: const Icon(Icons.copy, size: 20),
  );

  Widget _reorder(int direction) => IconButton(
    tooltip: direction < 0 ? 'Move layer backward' : 'Move layer forward',
    onPressed: !doc.livePreview && doc.canReorder(direction)
        ? () => doc.reorderSelected(direction)
        : null,
    icon: Icon(direction < 0 ? Icons.flip_to_back : Icons.flip_to_front, size: 20),
  );

  Widget _quickPanel(
    BuildContext context,
    Json? node,
    Widget header,
    int? parameter,
    List<Widget> assignments,
    Widget? qLink,
    Widget? type,
  ) {
    final editable = node?['editable'] == true;
    final preview = parameter != null && parameter >= 0 && parameter < 4096 && !doc.livePreview;
    final first = assignments.firstOrNull ?? type;
    final colours = Theme.of(context).colorScheme;
    return Padding(
      padding: const EdgeInsets.symmetric(horizontal: 12),
      child: Column(
        children: [
          Expanded(
            child: Row(
              children: [
                Expanded(child: header),
                if (preview)
                  ConstrainedBox(
                    constraints: const BoxConstraints(maxWidth: 116),
                    child: TextButton(
                      onPressed: doc.busy || onExpand == null
                          ? null
                          : () {
                              onExpand!();
                              editParameter(context, doc, parameter, focusValue: true);
                            },
                      child: Text(
                        doc.parameterSettings(parameter).formattedValue,
                        maxLines: 1,
                        overflow: TextOverflow.ellipsis,
                      ),
                    ),
                  ),
              ],
            ),
          ),
          Expanded(
            child: Row(
              children: [
                if (first != null)
                  Expanded(flex: 3, child: first)
                else
                  Expanded(
                    flex: 3,
                    child: TextButton(
                      onPressed: onExpand,
                      child: Text(
                        node != null
                            ? 'More properties'
                            : doc.selectedIds.length > 1
                            ? 'Align and distribute'
                            : 'Screen settings',
                      ),
                    ),
                  ),
                if (qLink != null) ...[
                  if (first != null)
                    VerticalDivider(indent: 10, endIndent: 10, color: colours.outlineVariant),
                  Expanded(flex: 2, child: qLink),
                ],
                if (node != null && editable) ...[_duplicate(node), _reorder(-1)],
              ],
            ),
          ),
        ],
      ),
    );
  }

  Future<void> _pickParameter(BuildContext context, Json node, Json? binding) async {
    var items = doc.parameters;
    if (binding != null && !doc.generic && doc.binding.rows.isEmpty) {
      final old = bindingIndex(binding['value']);
      final row = items.where((p) => p['index'] == old).firstOrNull;
      if (row == null) return;
      items = items.where((p) => p['block'] == row['block']).toList();
    }
    final chosen = await showDialog<int>(
      context: context,
      builder: (_) => ParameterPicker(items: items),
    );
    if (chosen != null) {
      await doc.editProperty(node, {
        'op': binding == null ? 'setDirectBinding' : 'setBinding',
        if (binding != null) 'alias': binding['alias'],
        'parameter': chosen,
      });
    }
  }

  Future<void> _pickType(BuildContext context, Json node, List<Json> choices) async {
    final selected = await showDialog<Json>(
      context: context,
      builder: (c) => SimpleDialog(
        title: const Text('Control type'),
        children: [
          for (final item in choices)
            SimpleDialogOption(
              onPressed: () => Navigator.pop(c, item),
              child: Text(displayName(item['title'])),
            ),
        ],
      ),
    );
    if (selected != null && identical(node, doc.selected) && doc.canReplaceControl(selected)) {
      await doc.replaceControl(selected);
    }
  }

  Future<void> _chooseLink(
    BuildContext context,
    Json projection,
    Json links,
    int? parameter,
    List<int> slots,
  ) async {
    if (parameter == null || slots.length > 1) {
      await showDialog<void>(
        context: context,
        builder: (_) => QLinkEditor(doc: doc),
      );
      return;
    }
    final slot = await showDialog<int>(
      context: context,
      builder: (c) => SimpleDialog(
        title: Text('Physical Q-Link · ${parameterName(doc, parameter)}'),
        children: [
          ListTile(
            title: const Text('Unassigned'),
            selected: slots.isEmpty,
            onTap: () => Navigator.pop(c, 0),
          ),
          for (var i = 1; i <= 16; i++)
            Builder(
              builder: (_) {
                final current = links['Q-Link $i'];
                final occupied = current is int && current >= 0 && current != parameter;
                return ListTile(
                  title: Text('Q-Link $i'),
                  selected: slots.contains(i),
                  subtitle: occupied
                      ? Text(
                          '${slots.isEmpty ? 'Replace' : 'Swap with'} ${parameterName(doc, current)}',
                        )
                      : null,
                  onTap: () => Navigator.pop(c, i),
                );
              },
            ),
        ],
      ),
    );
    if (slot == null ||
        !identical(projection, doc.projection) ||
        doc.busy ||
        slots.contains(slot)) {
      return;
    }
    if (slot == 0) {
      if (slots.isNotEmpty) await doc.setQLink(slots.single, -1, projection);
    } else {
      await doc.assignPhysicalLink(slot, parameter, projection);
    }
  }

  Widget _accents(BuildContext context, Json node) {
    final colours = Theme.of(context).colorScheme;
    final image = node['type'] == 'Image';
    final data = node['data'] as Json?;
    final current = image ? (data?['colour']) : (data?['textStyle'] as Json?)?['colour'];
    const swatches = ['ffff9852', 'ff62decd', 'ffe1cc7d', 'ffab9aff', 'ffff7b99', 'ff84bdf9'];
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text('Accent colour', style: TextStyle(color: colours.onSurfaceVariant, fontSize: 14)),
        Wrap(
          children: [
            for (final colour in swatches)
              IconButton(
                tooltip: '#${colour.substring(2).toUpperCase()}',
                constraints: const BoxConstraints.tightFor(width: 40, height: 44),
                padding: const EdgeInsets.all(3),
                onPressed: doc.busy
                    ? null
                    : () => doc.editProperty(node, {
                        'op': image ? 'setElementColour' : 'setLabelColourValue',
                        'colour': colour,
                      }),
                icon: Container(
                  width: 32,
                  height: 32,
                  padding: const EdgeInsets.all(2),
                  decoration: BoxDecoration(
                    shape: BoxShape.circle,
                    border: Border.all(
                      color: current?.toString().toLowerCase() == colour
                          ? colours.onSurface
                          : Colors.transparent,
                      width: 2,
                    ),
                  ),
                  child: DecoratedBox(
                    decoration: BoxDecoration(shape: BoxShape.circle, color: skinColor(colour)),
                  ),
                ),
              ),
          ],
        ),
      ],
    );
  }

  /// Match the first selected control without moving any top-left corner.
  /// Reject the whole edit when a layer cannot safely take the new size.
  Map<String, Rect>? _matchedSizes() {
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
    if (board is! List || board.length != 4 || !board.every((v) => v is num && v.isFinite)) {
      return null;
    }
    final selected = {for (final n in doc.selectedNodes) n['id']: n};
    final first = selected[doc.selectedIds.first];
    if (first == null || first['type'] == null) return null;
    final blocked = {
      for (final id in [...doc.lockedLayers, ...doc.hiddenLayers]) id.split('/').take(2).join('/'),
    };
    final changes = <String, Rect>{};
    Size? target;
    for (final id in doc.selectedIds) {
      final n = selected[id];
      if (n == null ||
          n['editable'] != true ||
          blocked.contains(id) ||
          n['topIndex'] is! int ||
          n['topIndex'] < 0 ||
          id != 'root/${n['topIndex']}' ||
          n['type'] != first['type'] ||
          n['definition'] != first['definition'] ||
          n['definitionOwner'] != null) {
        return null;
      }
      final bounds = n['bounds'];
      if (bounds is Map && bounds['boundsType'] != null && bounds['boundsType'] != 'Absolute') {
        return null;
      }
      final box = n['localRect'] ?? n['rect'];
      if (box is! List ||
          box.length != 4 ||
          !box.every((v) => v is num && v.isFinite && v == v.round())) {
        return null;
      }
      final original = nodeRect(n);
      if (original.isEmpty) return null;
      target ??= original.size;
      final next = original.topLeft & target;
      if (next.left < 0 || next.top < 0 || next.right > board[2] || next.bottom > board[3]) {
        return null;
      }
      if (next != original) changes[id] = next;
    }
    return changes.isEmpty ? null : changes;
  }

  Widget _input(
    String label,
    String initial,
    ValueChanged<String> save, {
    String? Function(String)? validate,
    Widget? prefix,
    bool numeric = false,
  }) => Padding(
    padding: const EdgeInsets.symmetric(vertical: 6),
    child: _PropertyInput(
      key: ValueKey((label, initial, doc.inspection?['revision'])),
      label: label,
      initial: initial,
      save: save,
      validate: validate,
      prefix: prefix,
      numeric: numeric,
      enabled: !doc.busy && !doc.livePreview,
    ),
  );

  Widget _colour(BuildContext context, String label, Object? current, ValueChanged<String> save) {
    final initial = current == '0' ? '00000000' : current?.toString().toUpperCase() ?? '00000000';
    return _input(
      '$label (ARGB)',
      initial,
      (value) {
        final hex = value.replaceFirst('#', '');
        save(hex.length == 6 ? 'ff$hex' : hex);
      },
      validate: (v) => RegExp(r'^#?[0-9a-fA-F]{6}([0-9a-fA-F]{2})?$').hasMatch(v)
          ? null
          : 'Enter 6 or 8 hex digits',
      prefix: IconButton(
        tooltip: 'Choose colour and opacity',
        icon: Container(
          width: 24,
          height: 24,
          decoration: BoxDecoration(
            color: skinColor(initial),
            border: Border.all(color: Theme.of(context).colorScheme.outlineVariant),
            borderRadius: BorderRadius.circular(5),
          ),
        ),
        onPressed: doc.busy || doc.livePreview
            ? null
            : () async {
                final current = doc.projection;
                final value = await showDialog<String>(
                  context: context,
                  builder: (_) => InspectorColour(title: label, initial: initial),
                );
                if (value != null && context.mounted && current == doc.projection) save(value);
              },
      ),
    );
  }

  Widget _artwork(BuildContext context, Json? node, Json data, {String? property}) {
    final image = data[property ?? 'image']?.toString() ?? '';
    final projection = doc.projection;
    final enabled =
        !doc.busy && !doc.livePreview && (node != null || projection?['editablePage'] == true);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        _section(
          context,
          property != null
              ? displayName(property)
              : node == null
              ? 'Screen background'
              : 'Picture and background',
        ),
        if (property == null && (node != null || projection?['editablePage'] == true))
          _colour(
            context,
            'Colour',
            data['colour'],
            (colour) => node == null
                ? doc.setScreenBackground(colour: colour)
                : doc.editProperty(node, {'op': 'setElementColour', 'colour': colour}),
          ),
        if (image.isNotEmpty) ...[
          SizedBox(height: 80, child: assetImage(projection!['assetRoot'] as String, image)),
          Text(p.basename(image), maxLines: 1, overflow: TextOverflow.ellipsis),
        ],
        Row(
          children: [
            Expanded(
              child: OutlinedButton.icon(
                icon: const Icon(Icons.image_outlined, size: 18),
                label: Text(image.isEmpty ? 'Add PNG' : 'Replace PNG'),
                onPressed: !enabled
                    ? null
                    : () async {
                        try {
                          final picked = await FilePicker.platform.pickFiles(
                            type: FileType.custom,
                            allowedExtensions: ['png'],
                            withData: true,
                          );
                          final file = picked?.files.single;
                          if (file == null || !context.mounted || doc.projection != projection) {
                            return;
                          }
                          final path = isDesktop ? file.path : null;
                          if (path == null && file.bytes == null) {
                            throw const BridgeException('Unable to read this PNG.');
                          }
                          if (node == null) {
                            await doc.setScreenBackground(
                              imagePath: path,
                              imageBytes: path == null ? file.bytes : null,
                            );
                          } else {
                            await doc.editProperty(node, {
                              'op': 'setElementImage',
                              if (property != null) 'property': property,
                              if (path != null) 'path': path else 'bytes': file.bytes,
                            });
                          }
                        } catch (error) {
                          if (context.mounted) doc.reportError(error);
                        }
                      },
              ),
            ),
            if (image.isNotEmpty && !doc.binding.reference && !doc.generic)
              IconButton(
                tooltip: 'Remove picture',
                icon: const Icon(Icons.close),
                onPressed: !enabled
                    ? null
                    : () => node == null
                          ? doc.setScreenBackground(clearImage: true)
                          : doc.editProperty(node, {
                              'op': 'setElementImage',
                              if (property != null) 'property': property,
                              'clear': true,
                            }),
              ),
          ],
        ),
      ],
    );
  }

  List<Widget> _nativeAppearance(BuildContext context, Json node) {
    final data = node['data'] as Json?;
    if (data == null || doc.generic || doc.binding.reference || node['type'] == 'Image') return [];
    return [
      for (final key in nativeColourKeys)
        if (data[key] is String)
          _colour(
            context,
            displayName(key),
            data[key],
            (value) => doc.editProperty(node, {
              'op': 'setElementColour',
              'property': key,
              'colour': value,
            }),
          ),
      for (final key in nativeImageKeys)
        if (data[key] is String) _artwork(context, node, data, property: key),
    ];
  }

  Widget _textPosition(Json node, Object? justification) {
    final (horizontal, vertical) = nativeLabelPosition(justification);
    final enabled =
        !doc.busy &&
        !doc.livePreview &&
        !doc.lockedLayers.contains(node['id']) &&
        !doc.lockedLayers.contains("root/${node['topIndex']}");
    void change(String x, String y) {
      doc.editProperty(node, {'op': 'setLabelAlignment', 'justification': '$x $y'});
    }

    Widget axis(
      String label,
      String selected,
      List<(String, String, IconData)> options,
      ValueChanged<String> apply,
    ) => Row(
      children: [
        Expanded(child: Text(label)),
        for (final (name, value, icon) in options)
          IconButton(
            tooltip: name,
            icon: Icon(icon, size: 19),
            isSelected: value == selected,
            onPressed: enabled
                ? () {
                    if (value != selected) apply(value);
                  }
                : null,
          ),
      ],
    );

    return Column(
      children: [
        axis('Horizontal align', horizontal, const [
          ('Left', 'left', Icons.format_align_left),
          ('Centre horizontally', 'horizontallyCentred', Icons.format_align_center),
          ('Right', 'right', Icons.format_align_right),
        ], (value) => change(value, vertical)),
        axis('Vertical align', vertical, const [
          ('Top', 'top', Icons.vertical_align_top),
          ('Centre vertically', 'verticallyCentred', Icons.vertical_align_center),
          ('Bottom', 'bottom', Icons.vertical_align_bottom),
        ], (value) => change(horizontal, value)),
      ],
    );
  }

  Widget _typography(BuildContext context, Json node, Json data) {
    final style = data['textStyle'] as Json?;
    final font = style?['font'] as Json?;
    void change({String? name, String? weight, double? height}) {
      doc.editProperty(node, {
        'op': 'setLabelFont',
        'name': name ?? font?['name'],
        'style': weight ?? font?['style'],
        'height': height ?? font?['height'],
        'heightIsDouble': true,
      });
    }

    Widget menu(String label, String value, List<String> options, ValueChanged<String> apply) =>
        InputDecorator(
          decoration: InputDecoration(labelText: label, isDense: true),
          child: DropdownButtonHideUnderline(
            child: DropdownButton<String>(
              value: value,
              isExpanded: true,
              isDense: true,
              items: [
                for (final item in {value, ...options})
                  DropdownMenuItem(
                    value: item,
                    child: Text(item, overflow: TextOverflow.ellipsis),
                  ),
              ],
              onChanged: doc.busy || doc.livePreview
                  ? null
                  : (v) {
                      if (v != null) apply(v);
                    },
            ),
          ),
        );
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (node['type'] == 'Label' && data.containsKey('text') && data['type'] == 'Text')
          _input(
            'Text',
            data['text'].toString(),
            (v) => doc.editProperty(node, {'op': 'setLabelText', 'text': v}),
            validate: (v) => v.length <= 256 ? null : 'Maximum 256 characters',
          ),
        if (font != null &&
            font['name'] is String &&
            font['style'] is String &&
            font['height'] is num) ...[
          const SizedBox(height: 8),
          menu('Font', font['name'] as String, fontNames, (v) => change(name: v)),
          const SizedBox(height: 8),
          Row(
            children: [
              Expanded(
                flex: 3,
                child: menu('Style', font['style'] as String, fontStyles, (v) => change(weight: v)),
              ),
              const SizedBox(width: 10),
              Expanded(
                flex: 2,
                child: _input(
                  'Font size',
                  font['height'].toString(),
                  (v) => change(height: double.parse(v)),
                  numeric: true,
                  validate: (v) {
                    final n = double.tryParse(v);
                    return n != null && n >= 1 && n <= 256 ? null : '1–256';
                  },
                ),
              ),
            ],
          ),
        ],
        if (node['type'] == 'Label' && style?['justification'] is String)
          _textPosition(node, style!['justification']),
        if (style != null)
          _colour(
            context,
            'Text colour',
            style['colour'],
            (v) => doc.editProperty(node, {'op': 'setLabelColourValue', 'colour': v}),
          ),
        if (node['type'] == 'Label' && (doc.binding.reference || doc.activeProject != null))
          OutlinedButton(
            onPressed: doc.busy || doc.livePreview
                ? null
                : () async {
                    final project = doc.activeProject;
                    final current = doc.projection;
                    try {
                      final roles = doc.binding.reference
                          ? doc.activeRoles
                          : (await doc.bridge.call('projectThemeGet', {'skin': project!['path']})
                                    as Json)['colors']
                                as Json;
                      if (!context.mounted || current != doc.projection) return;
                      if (roles.isEmpty) {
                        final colour = await showDialog<String>(
                          context: context,
                          builder: (_) => InspectorColour(
                            title: 'Text colour',
                            initial: style?['colour']?.toString() ?? 'FF000000',
                          ),
                        );
                        if (colour == null ||
                            !context.mounted ||
                            current != doc.projection ||
                            project != doc.activeProject) {
                          return;
                        }
                        await doc.editProperty(node, {
                          'op': 'setLabelColourValue',
                          'colour': colour,
                        });
                        return;
                      }
                      final role = await showDialog<String>(
                        context: context,
                        builder: (_) => ColourPicker(roles: roles),
                      );
                      if (role == null ||
                          current != doc.projection ||
                          project != doc.activeProject) {
                        return;
                      }
                      await doc.editProperty(
                        node,
                        doc.binding.reference
                            ? {'op': 'setLabelColour', 'role': role}
                            : {
                                'op': 'setLabelColourValue',
                                'colour': 'ff${(roles[role] as String).substring(1)}',
                              },
                      );
                    } catch (e) {
                      if (context.mounted) doc.reportError(e);
                    }
                  },
            child: Text(doc.binding.reference ? 'Set colour role' : 'Apply theme colour'),
          ),
      ],
    );
  }

  Widget _panel(BuildContext context) {
    final colours = Theme.of(context).colorScheme;
    final node = doc.selectedIds.length == 1 ? doc.selected : null;
    final bindings = (node?['bindings'] as List? ?? []).cast<Json>();
    // Fixed labels can have a factory Data → Parameter 0 placeholder.
    // It does not feed their displayed text.
    final fixedText = node?['type'] == 'Label' && node?['data']?['type'] == 'Text';
    final assigned = bindings.where((binding) {
      if (fixedText && binding['alias'] == 'Data' && binding['value'] == 'Parameter 0') {
        return false;
      }
      final id = bindingIndex(binding['value']);
      if (id == null) return false;
      // The caption commonly mirrors the data binding on an MPC component.
      return binding['editable'] == true ||
          binding['alias'] != 'Caption' ||
          !bindings.any((b) => b['alias'] == 'Data' && bindingIndex(b['value']) == id);
    }).toList();
    final direct = bindingIndex(node?['handle']) ?? node?['previewParameter'] as int?;
    final hasDirect =
        !(fixedText && direct == 0) &&
        direct != null &&
        !assigned.any((b) => bindingIndex(b['value']) == direct);
    final ranges = node == null ? <Widget>[] : parameterRange(doc, node);
    final screen = doc.projection?['background'] as Json?;
    final background = screen?['unfocussed'] as Json?;
    final simulated = ((doc.projection?['qlinks'] as Json?)?['Q-Links'] as Json? ?? {}).entries
        .where((e) => e.value is int && (e.value as int) >= 0);
    final projection = doc.projection;
    final parameter = fixedText && direct == 0 ? null : controlParameter(node);
    final links = (projection?['qlinks'] as Json?)?['Q-Links'] as Json?;
    final slots = [
      if (parameter != null)
        for (var i = 1; i <= 16; i++)
          if (links?['Q-Link $i'] == parameter) i,
    ];
    final choices = <Json>[
      if (node != null && !doc.busy)
        for (final group in doc.kitGroups)
          for (final item in (group['items'] as List).cast<Json>())
            if (doc.canReplaceControl(item)) item,
    ];
    final editableParameters = <int>{
      if (parameter != null) parameter,
      for (final binding in assigned) bindingIndex(binding['value'])!,
      if (node?['previewMeterPeak'] case final int peak) peak,
      if (node?['previewMeterRms'] case final int rms) rms,
      if (!quick && node != null && node['definition'] != null)
        for (final part in doc.nodes)
          if (part['id'].toString().startsWith("${node['id']}/")) ...[
            if (controlParameter(part) case final id?) id,
            if (part['previewMeterPeak'] case final int peak) peak,
            if (part['previewMeterRms'] case final int rms) rms,
          ],
    }..removeWhere((id) => id < 0 || id >= 4096);
    final assignments = <Widget>[
      if (node != null) ...[
        if (hasDirect || node['directBindingEditable'] == true)
          _field(
            context,
            'Plugin parameter',
            direct == null ? 'Choose parameter' : parameterName(doc, direct),
            node['directBindingEditable'] == true
                ? () => _pickParameter(context, node, null)
                : null,
          ),
        for (final binding in assigned)
          _field(
            context,
            assigned.length == 1 ? 'Plugin parameter' : displayName(binding['alias']),
            parameterName(doc, bindingIndex(binding['value'])!),
            binding['editable'] == true ? () => _pickParameter(context, node, binding) : null,
          ),
      ],
    ];
    final qLink = links == null || projection == null
        ? null
        : _field(
            context,
            'Q-Link',
            parameter == null
                ? (quick ? 'Q-Links' : 'All assignments')
                : slots.isEmpty
                ? (quick ? 'Q-Link' : 'Unassigned')
                : 'Q-Link ${slots.join(', ')}',
            () => _chooseLink(context, projection, links, parameter, slots),
          );
    final type = node == null
        ? null
        : _field(
            context,
            'Control type',
            _controlTitle(node),
            choices.isEmpty ? null : () => _pickType(context, node, choices),
          );
    final name = doc.selectedIds.length > 1
        ? '${doc.selectedIds.length} selected'
        : node == null
        ? (doc.screen?['name'] ?? projection?['name'] ?? 'Screen').toString()
        : displayName(node['name']);
    final tab = doc.screen?['tab'] ?? projection?['tab'];
    final page = doc.screen?['screen'] ?? projection?['screen'];
    final header = Align(
      alignment: Alignment.centerLeft,
      child: Tooltip(
        message: name,
        child: Text(
          name,
          maxLines: quick ? 1 : 2,
          overflow: TextOverflow.ellipsis,
          style: TextStyle(
            color: colours.onSurface,
            fontSize: quick ? 15 : 17,
            fontWeight: FontWeight.w600,
          ),
        ),
      ),
    );
    if (quick) return _quickPanel(context, node, header, parameter, assignments, qLink, type);
    final editable =
        node != null && (node['editable'] == true || node['definitionEditable'] == true);
    final native = !doc.generic && !doc.binding.reference;
    final appearance = <Widget>[
      if (editable) ...[
        if (node['type'] == 'Knob' &&
            const {'GenericNoLabel', 'FilmStrip'}.contains(node['data']?['knobType']))
          MetalDialPanel(doc: doc, node: node),
        ..._nativeAppearance(context, node),
      ],
    ];
    final fit = node == null || doc.selectedIds.length != 1 ? null : doc.fittedLabelRect(node);
    final match = _matchedSizes();
    final canSwap = doc.canSwapContainers;
    final peers = node == null ? <Json>[] : doc.placementPeers;
    final position = peers.indexWhere((peer) => peer['id'] == node?['id']);
    return SingleChildScrollView(
      key: ValueKey((tab, page, node?['id'])),
      padding: EdgeInsets.fromLTRB(16, compact ? 4 : 10, 16, 20),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          if (node != null && !doc.generic && node['definitionOwner'] != null)
            ComponentParts(doc: doc, node: node, parentOnly: true),
          header,
          if (node != null &&
              node['definitionEditable'] == true &&
              node['editable'] != true &&
              (node['definitionInstances'] as int? ?? 1) > 1)
            Text('Editing all instances', style: TextStyle(color: colours.onSurfaceVariant))
          else if (node != null && !editable)
            Text('Read-only', style: TextStyle(color: colours.onSurfaceVariant)),
          if (node == null || node['editable'] != true) const SizedBox(height: 8),
          if (node != null && node['editable'] == true)
            for (final binding in bindings)
              if (binding['alias'] == 'Caption' &&
                  (bindingIndex(binding['value']) != null ||
                      binding['value'].toString().endsWith(']/Data')))
                _input(
                  'Caption',
                  RegExp(r'^WithName\[(.*)\]/').firstMatch(binding['value'].toString())?.group(1) ??
                      '',
                  (value) => doc.editProperty(node, {'op': 'setCaption', 'text': value}),
                  validate: (v) => v.isEmpty || v.length > 40 || v.contains(RegExp(r'[\[\]/]'))
                      ? 'Use 1–40 characters without [ ] /'
                      : null,
                ),
          if (node != null && node['editable'] == true && node['definition'] != null)
            _ComponentLabelSizes(
              key: ValueKey((tab, page, node['id'], node['definition'])),
              doc: doc,
              instance: node,
            ),
          if (editable) ...[
            if (node['type'] == 'Label' ||
                (native &&
                    const {'Knob', 'ComboBox'}.contains(node['type']) &&
                    node['data']?['textStyle'] is Json))
              _typography(context, node, node['data'] as Json),
            if (node['type'] == 'Image' && (node['editable'] == true || native))
              _artwork(context, node, node['data'] as Json),
          ],
          if (node != null) ...[
            BoundsEditor(
              key: ValueKey((doc.inspection?['revision'], node['id'])),
              doc: doc,
              node: node,
            ),
            if (fit != null && fit != nodeRect(node))
              TextButton.icon(
                onPressed: doc.busy ? null : doc.fitSelectedLabel,
                icon: const Icon(Icons.fit_screen, size: 18),
                label: const Text('Fit to text'),
              ),
            if (node['editable'] == true)
              Wrap(
                children: [
                  _duplicate(node),
                  _reorder(1),
                  _reorder(-1),
                  IconButton(
                    tooltip: 'Choose when this layer is visible',
                    onPressed: doc.busy
                        ? null
                        : () async {
                            final result = await showDialog<StateChoice>(
                              context: context,
                              builder: (_) => const StateDialog(),
                            );
                            if (result != null && identical(node, doc.selected)) {
                              await doc.assignState(result.group, result.count, result.state);
                            }
                          },
                    icon: const Icon(Icons.visibility_outlined, size: 20),
                  ),
                  IconButton(
                    tooltip: 'Remove layer',
                    onPressed: doc.busy
                        ? null
                        : () async {
                            final revision = doc.inspection?['revision'];
                            final approved = await showDialog<bool>(
                              context: context,
                              builder: (c) => AlertDialog(
                                title: const Text('Remove this layer?'),
                                content: Text(displayName(node['name'])),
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
                                revision == doc.inspection?['revision'] &&
                                identical(node, doc.selected)) {
                              await doc.removeSelected();
                            }
                          },
                    icon: const Icon(Icons.delete_outline, size: 20),
                  ),
                ],
              ),
            if (!doc.generic && node['definition'] != null) ComponentParts(doc: doc, node: node),
            if (appearance.isNotEmpty ||
                (editable && node['type'] == 'Label') ||
                (node['editable'] == true && node['type'] == 'Image'))
              InspectorSection(
                'Appearance',
                children: [
                  ...appearance,
                  if (node['type'] == 'Label' ||
                      (node['editable'] == true && node['type'] == 'Image'))
                    _accents(context, node),
                ],
              ),
            ComponentBackground(doc: doc, node: node),
          ],
          if (assignments.isNotEmpty || qLink != null || type != null) ...[
            const Divider(height: 12),
            if (type != null) type,
            ...assignments,
            if (qLink != null) qLink,
            if (links != null && parameter != null)
              Align(
                alignment: Alignment.centerRight,
                child: TextButton(
                  onPressed: doc.busy
                      ? null
                      : () => showDialog<void>(
                          context: context,
                          builder: (_) => QLinkEditor(doc: doc),
                        ),
                  child: const Text('Edit Q-Links'),
                ),
              ),
          ],
          if (node != null) ...[
            WaveStripPanel(doc: doc, node: node),
            if (doc.canBindControl(node)) _BindControl(key: ObjectKey(node), doc: doc, node: node),
            ...ranges,
          ],
          if (!doc.livePreview && editableParameters.isNotEmpty)
            ParameterPanel(
              key: ValueKey((doc, node?['id'])),
              doc: doc,
              ids: editableParameters,
              title: (id) => parameterName(doc, id),
            ),
          if ((node != null && position >= 0 && peers.length > 1) || canSwap) ...[
            InspectorSection(
              'Swap position',
              children: [
                if (node != null && position >= 0 && peers.length > 1) ...[
                  Wrap(
                    spacing: 0,
                    runSpacing: 4,
                    children: [
                      for (var i = 0; i < peers.length; i++)
                        Padding(
                          padding: const EdgeInsets.only(right: 6),
                          child: Tooltip(
                            message: displayName(peers[i]['name']),
                            child: OutlinedButton(
                              style: OutlinedButton.styleFrom(
                                minimumSize: const Size(46, 44),
                                padding: const EdgeInsets.symmetric(horizontal: 8),
                                backgroundColor: i == position
                                    ? colours.primaryContainer
                                    : colours.surfaceContainerLow,
                                side: BorderSide(
                                  color: i == position ? colours.primary : colours.outlineVariant,
                                ),
                              ),
                              onPressed: doc.busy || i == position
                                  ? null
                                  : () => doc.swapControls(node, peers[i]),
                              child: Text(
                                '${i + 1}',
                                style: TextStyle(
                                  color: i == position ? colours.primary : colours.onSurfaceVariant,
                                ),
                              ),
                            ),
                          ),
                        ),
                    ],
                  ),
                  const SizedBox(height: 8),
                ],
                if (canSwap)
                  OutlinedButton.icon(
                    onPressed: doc.busy ? null : () => doc.swapContainers(),
                    icon: const Icon(Icons.swap_horiz),
                    label: const Text('Swap containers'),
                  ),
              ],
            ),
          ],
          if (doc.selectedIds.length > 1) ...[
            if (!doc.generic) CreateComponentButton(doc: doc),
            Tooltip(
              message: 'Use the size of the first selected control. Choose unlocked controls of the same type that fit on the screen.',
              child: OutlinedButton.icon(
                icon: const Icon(Icons.aspect_ratio),
                label: const Text('Match sizes'),
                onPressed: match == null
                    ? null
                    : () {
                        final current = _matchedSizes();
                        if (current != null) doc.editGeometry(current);
                      },
              ),
            ),
            const Text('Align / distribute'),
            Wrap(
              spacing: 4,
              children: [
                for (final edge in AlignEdge.values)
                  OutlinedButton(
                    onPressed: doc.busy || !doc.allSelectedEditable ? null : () => doc.align(edge),
                    child: Text(displayName(edge.name)),
                  ),
                OutlinedButton(
                  onPressed: doc.busy || !doc.allSelectedEditable || doc.selectedIds.length < 3
                      ? null
                      : () => doc.distribute(horizontal: true),
                  child: const Text('Space horizontally'),
                ),
                OutlinedButton(
                  onPressed: doc.busy || !doc.allSelectedEditable || doc.selectedIds.length < 3
                      ? null
                      : () => doc.distribute(horizontal: false),
                  child: const Text('Space vertically'),
                ),
              ],
            ),
          ] else if (node == null && projection != null && !doc.generic)
            _artwork(context, null, background ?? {})
          else if (node != null) ...[
            if (node['editable'] == true && !doc.generic)
              InspectorSection(
                'Component tools',
                children: [
                  CreateComponentButton(doc: doc),
                  if (node['definition'] != null) ...[
                    TextButton.icon(
                      onPressed: doc.busy ? null : doc.makeUniqueSelected,
                      icon: const Icon(Icons.fork_right, size: 18),
                      label: const Text('Make an independent copy'),
                    ),
                    TextButton.icon(
                      onPressed: doc.busy ? null : doc.detachSelected,
                      icon: const Icon(Icons.call_split, size: 18),
                      label: const Text('Separate into controls'),
                    ),
                  ],
                ],
              ),
          ],
          if (doc.generic && doc.projection != null)
            OutlinedButton(
              onPressed: doc.busy
                  ? null
                  : () async {
                      final background = doc.projection?['background'] as Json?;
                      final focused = background?['focussed'] as Json?;
                      final value = await showDialog<String>(
                        context: context,
                        builder: (_) =>
                            InspectorColour(title: 'Screen colour', initial: focused?['colour']),
                      );
                      if (value != null) await doc.editBackgroundColour(value);
                    },
              child: const Text('Screen colour…'),
            ),
          if (doc.livePreview && doc.projection != null) ...[
            OutlinedButton(
              onPressed: () async {
                final value = await showDialog<int>(
                  context: context,
                  builder: (_) => ParameterPicker(items: doc.parameters),
                );
                if (value != null) doc.selectPreviewParameter(value);
              },
              child: const Text('Select simulated parameter'),
            ),
            if (simulated.isNotEmpty) const Text('Simulated Q-Link values'),
            for (final item in simulated) ...[
              Text('${item.key} · ${parameterName(doc, item.value as int)}'),
              Slider(
                value: doc.preview.value(item.value as int),
                onChanged: (v) => doc.setPreviewValue(item.value as int, v),
              ),
            ],
          ],
        ],
      ),
    );
  }
}

/// Keep the scope choice while editing a shared definition on this screen.
class _ComponentLabelSizes extends StatefulWidget {
  const _ComponentLabelSizes({super.key, required this.doc, required this.instance});
  final StudioDocument doc;
  final Json instance;

  @override
  State<_ComponentLabelSizes> createState() => _ComponentLabelSizesState();
}

class _ComponentLabelSizesState extends State<_ComponentLabelSizes> {
  late bool shared =
      (widget.instance['bindings'] as List? ?? const []).any((b) => b['alias'] == 'Data') &&
      widget.instance['definition'].toString().startsWith('StudioGroup_');

  @override
  Widget build(BuildContext context) {
    final doc = widget.doc;
    final instance = widget.instance;
    final sizes = <(Json, String, num)>[];
    for (final part in doc.componentParts(instance)) {
      final data = part['data'] as Json?;
      final role = switch (data?['type']) {
        'Name' || 'Text' => 'Caption',
        'Value' => 'Value',
        _ => null,
      };
      final height = (data?['textStyle'] as Json?)?['font']?['height'];
      if (part['type'] == 'Label' &&
          part['definitionEditable'] == true &&
          role != null &&
          height is num) {
        sizes.add((part, role, height));
      }
    }
    if (sizes.isEmpty) return const SizedBox.shrink();
    final count = instance['definitionReferences'] as int? ?? 1;
    final enabled = !doc.busy && !doc.livePreview && !doc.lockedLayers.contains(instance['id']);
    final fields = [
      for (final (part, role, height) in sizes)
        _PropertyInput(
          key: ValueKey((part['id'], height, doc.inspection?['revision'])),
          label: sizes.where((entry) => entry.$2 == role).length == 1
              ? '$role font size'
              : '$role font size · ${displayName(part['name'])}',
          initial: height.toString().replaceFirst(RegExp(r'\.0$'), ''),
          numeric: true,
          prefix: null,
          enabled: enabled && !doc.lockedLayers.contains(part['id']),
          validate: (value) {
            final size = double.tryParse(value);
            return size != null && size >= 1 && size <= 256 ? null : 'Use 1–256';
          },
          save: (value) =>
              doc.editComponentLabelSize(instance, part, double.parse(value), shared: shared),
        ),
    ];
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (instance['matchingDials'] case final List indices)
          OutlinedButton.icon(
            icon: const Icon(Icons.link),
            label: const Text('Link matching dials'),
            onPressed:
                enabled &&
                    !indices.any(
                      (i) => doc.lockedLayers.any(
                        (id) => id == 'root/$i' || id.startsWith('root/$i/'),
                      ),
                    )
                ? () => doc.editProperty(instance, {'op': 'linkDials'})
                : null,
          ),
        if (count > 1)
          Row(
            children: [
              Expanded(child: Text('Font sizes', style: Theme.of(context).textTheme.titleSmall)),
              Flexible(
                flex: 2,
                child: DropdownButtonHideUnderline(
                  child: DropdownButton<bool>(
                    value: shared,
                    isExpanded: true,
                    items: const [
                      DropdownMenuItem(
                        value: false,
                        child: Text('This instance', overflow: TextOverflow.ellipsis),
                      ),
                      DropdownMenuItem(
                        value: true,
                        child: Text('All instances', overflow: TextOverflow.ellipsis),
                      ),
                    ],
                    onChanged: enabled
                        ? (value) {
                            if (value != null) setState(() => shared = value);
                          }
                        : null,
                  ),
                ),
              ),
            ],
          ),
        const SizedBox(height: 6),
        LayoutBuilder(
          builder: (context, box) {
            final pair =
                fields.length == 2 &&
                sizes.first.$2 != sizes.last.$2 &&
                box.maxWidth >= MediaQuery.textScalerOf(context).scale(264);
            if (!pair) {
              return Column(
                children: [
                  for (final field in fields)
                    Padding(padding: const EdgeInsets.only(bottom: 12), child: field),
                ],
              );
            }
            return Row(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Expanded(child: fields.first),
                const SizedBox(width: 8),
                Expanded(child: fields.last),
              ],
            );
          },
        ),
      ],
    );
  }
}

class _PropertyInput extends StatefulWidget {
  const _PropertyInput({
    super.key,
    required this.label,
    required this.initial,
    required this.save,
    required this.validate,
    required this.prefix,
    required this.enabled,
    required this.numeric,
  });
  final String label, initial;
  final ValueChanged<String> save;
  final String? Function(String)? validate;
  final Widget? prefix;
  final bool enabled, numeric;

  @override
  State<_PropertyInput> createState() => _PropertyInputState();
}

class _PropertyInputState extends State<_PropertyInput> {
  late String draft = widget.initial;
  late final controller = TextEditingController(text: widget.initial);

  @override
  void dispose() {
    controller.dispose();
    super.dispose();
  }

  void commit(String value) {
    if (widget.enabled && value != widget.initial && widget.validate?.call(value) == null) {
      widget.save(value);
    }
  }

  @override
  Widget build(BuildContext context) {
    final changed = draft != widget.initial;
    final error = changed ? widget.validate?.call(draft) : null;
    return NumberSelection(
      controller: controller,
      enabled: widget.numeric,
      child: TextFormField(
        controller: controller,
        enabled: widget.enabled,
        selectAllOnFocus: true,
        keyboardType: widget.numeric
            ? const TextInputType.numberWithOptions(decimal: true)
            : TextInputType.text,
        onChanged: (value) => setState(() => draft = value),
        onFieldSubmitted: commit,
        decoration: InputDecoration(
          labelText: widget.label,
          isDense: true,
          prefixIcon: widget.prefix,
          errorText: error,
          errorMaxLines: 2,
          suffixIcon: changed && error == null
              ? IconButton(
                  tooltip: 'Apply',
                  onPressed: widget.enabled ? () => commit(draft) : null,
                  icon: const Icon(Icons.check, size: 18),
                )
              : null,
        ),
      ),
    );
  }
}

class BoundsEditor extends StatefulWidget {
  const BoundsEditor({super.key, required this.doc, required this.node});
  final StudioDocument doc;
  final Json node;
  @override
  State<BoundsEditor> createState() => _BoundsEditorState();
}

class _BoundsEditorState extends State<BoundsEditor> {
  late final List<TextEditingController> controllers;
  late final List<String> initial;
  @override
  void initState() {
    super.initState();
    controllers = ((widget.node['localRect'] ?? widget.node['rect']) as List)
        .map((v) => TextEditingController(text: v.toString()))
        .toList();
    for (final c in controllers) {
      final value = double.tryParse(c.text);
      if (value != null && value == value.roundToDouble()) c.text = value.toInt().toString();
    }
    initial = [for (final c in controllers) c.text];
  }

  @override
  void dispose() {
    for (final c in controllers) {
      c.dispose();
    }
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final values = controllers.map((c) => int.tryParse(c.text)).toList();
    final doc = widget.doc;
    final enabled =
        (widget.node['editable'] == true || widget.node['definitionEditable'] == true) &&
        !doc.busy &&
        !doc.livePreview &&
        !doc.lockedLayers.contains(widget.node['id']) &&
        !doc.lockedLayers.contains("root/${widget.node['topIndex']}");
    final valid = values.every((v) => v != null) && (values[2] ?? 0) > 0 && (values[3] ?? 0) > 0;
    final dirty = controllers.indexed.any((entry) => entry.$2.text != initial[entry.$1]);
    void apply() {
      if (enabled && valid && dirty && identical(widget.node, doc.selected)) {
        doc.editBounds(values.cast<int>());
      }
    }

    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Padding(
          padding: const EdgeInsets.only(top: 10, bottom: 4),
          child: Text('Frame', style: Theme.of(context).textTheme.titleSmall),
        ),
        LayoutBuilder(
          builder: (context, box) {
            final minimum = MediaQuery.textScalerOf(context).scale(56);
            final columns = box.maxWidth >= minimum * 4 + 24
                ? 4
                : box.maxWidth >= minimum * 2 + 8
                ? 2
                : 1;
            return Wrap(
              spacing: 8,
              runSpacing: 6,
              children: [
                for (var i = 0; i < 4; i++)
                  SizedBox(
                    width: (box.maxWidth - 8 * (columns - 1)) / columns,
                    child: Semantics(
                      label: const ['Left', 'Top', 'Width', 'Height'][i],
                      child: NumberSelection(
                        controller: controllers[i],
                        child: TextField(
                          controller: controllers[i],
                          enabled: enabled,
                          selectAllOnFocus: true,
                          style: const TextStyle(fontSize: 16),
                          onChanged: (_) => setState(() {}),
                          keyboardType: const TextInputType.numberWithOptions(signed: true),
                          onSubmitted: (_) => apply(),
                          decoration: InputDecoration(
                            labelText: const ['X', 'Y', 'W', 'H'][i],
                            isDense: true,
                            contentPadding: const EdgeInsets.symmetric(vertical: 6),
                          ),
                        ),
                      ),
                    ),
                  ),
              ],
            );
          },
        ),
        if (dirty)
          Row(
            mainAxisAlignment: MainAxisAlignment.end,
            children: [
              TextButton(
                onPressed: enabled
                    ? () => setState(() {
                        for (final (i, c) in controllers.indexed) {
                          c.text = initial[i];
                        }
                      })
                    : null,
                child: const Text('Revert'),
              ),
              FilledButton(onPressed: enabled && valid ? apply : null, child: const Text('Apply')),
            ],
          ),
      ],
    );
  }
}

class ParameterPicker extends StatefulWidget {
  const ParameterPicker({super.key, required this.items});
  final List<Json> items;
  @override
  State<ParameterPicker> createState() => _ParameterPickerState();
}

class _ParameterPickerState extends State<ParameterPicker> {
  String query = '';
  @override
  Widget build(BuildContext context) {
    final search = query.trim().replaceAll('_', ' ').toLowerCase();
    final rows = search.isEmpty
        ? widget.items
        : widget.items
              .where(
                (p) => ('${p['name']} ${p['symbol']} ${p['index']}')
                    .replaceAll('_', ' ')
                    .toLowerCase()
                    .contains(search),
              )
              .toList();
    return Dialog(
      insetPadding: const EdgeInsets.symmetric(horizontal: 16, vertical: 8),
      child: SizedBox(
        width: 480,
        height: 420,
        child: CustomScrollView(
          keyboardDismissBehavior: ScrollViewKeyboardDismissBehavior.onDrag,
          slivers: [
            SliverToBoxAdapter(
              child: Padding(
                padding: const EdgeInsets.fromLTRB(16, 12, 4, 8),
                child: Row(
                  children: [
                    Expanded(
                      child: TextField(
                        autofocus: MediaQuery.sizeOf(context).height > 500,
                        decoration: const InputDecoration(
                          labelText: 'Search parameters',
                          prefixIcon: Icon(Icons.search),
                        ),
                        onChanged: (v) => setState(() => query = v),
                        onSubmitted: (_) {
                          if (rows.isNotEmpty) Navigator.pop(context, rows.first['index'] as int);
                        },
                      ),
                    ),
                    IconButton(
                      tooltip: 'Cancel',
                      onPressed: () => Navigator.pop(context),
                      icon: const Icon(Icons.close),
                    ),
                  ],
                ),
              ),
            ),
            if (rows.isEmpty)
              const SliverToBoxAdapter(
                child: Padding(padding: EdgeInsets.all(16), child: Text('No matching parameters')),
              ),
            SliverList.builder(
              itemCount: rows.length,
              itemBuilder: (_, i) {
                final p = rows[i];
                final index = p['index'] as int;
                return ListTile(
                  title: Text(_parameterTitle(p, index)),
                  selected: i == 0 && search.isNotEmpty,
                  trailing: p['name'] == 'Parameter $index' ? null : Text('#$index'),
                  onTap: () => Navigator.pop(context, index),
                );
              },
            ),
          ],
        ),
      ),
    );
  }
}

class TextPropertyDialog extends StatefulWidget {
  const TextPropertyDialog({super.key, required this.initial, this.title = 'Screen name'});
  final String title;
  final String initial;
  @override
  State<TextPropertyDialog> createState() => _TextPropertyDialogState();
}

class _TextPropertyDialogState extends State<TextPropertyDialog> {
  late final controller = TextEditingController(text: widget.initial)
    ..selection = TextSelection(baseOffset: 0, extentOffset: widget.initial.length);
  @override
  void dispose() {
    controller.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => AlertDialog(
    title: Text(widget.title),
    content: TextField(
      controller: controller,
      maxLength: 256,
      autofocus: true,
      onSubmitted: (value) => Navigator.pop(context, value),
    ),
    actions: [
      TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
      FilledButton(
        onPressed: () => Navigator.pop(context, controller.text),
        child: const Text('Apply'),
      ),
    ],
  );
}

class ColourPicker extends StatelessWidget {
  const ColourPicker({super.key, required this.roles});
  final Json roles;
  @override
  Widget build(BuildContext context) => AlertDialog(
    title: const Text('Choose a theme colour'),
    content: SizedBox(
      width: 400,
      height: 400,
      child: ListView(
        children: [
          for (final role in roles.entries)
            ListTile(
              title: Text(role.key),
              subtitle: Text(role.value.toString()),
              leading: Container(
                width: 22,
                height: 22,
                color: skinColor('ff${role.value.toString().replaceFirst('#', '')}'),
              ),
              onTap: () => Navigator.pop(context, role.key),
            ),
        ],
      ),
    ),
  );
}

class StateChoice {
  const StateChoice(this.group, this.count, this.state);
  final String group;
  final int count;
  final int? state;
}

class StateDialog extends StatefulWidget {
  const StateDialog({super.key});
  @override
  State<StateDialog> createState() => _StateDialogState();
}

class _StateDialogState extends State<StateDialog> {
  final group = TextEditingController(text: 'mode');
  final count = TextEditingController(text: '2');
  final state = TextEditingController(text: '1');
  bool all = false;

  @override
  void dispose() {
    group.dispose();
    count.dispose();
    state.dispose();
    super.dispose();
  }

  void _apply() {
    final result = choice;
    if (result != null) Navigator.pop(context, result);
  }

  StateChoice? get choice {
    final n = int.tryParse(count.text);
    final i = int.tryParse(state.text);
    if (!RegExp(r'^[A-Za-z0-9_]{1,24}$').hasMatch(group.text) || n == null || n < 2 || n > 16) {
      return null;
    }
    if (all) return StateChoice(group.text, n, null);
    if (i == null || i < 1 || i > n) return null;
    return StateChoice(group.text, n, i - 1);
  }

  @override
  Widget build(BuildContext context) => AlertDialog(
    title: const Text('Layer visibility'),
    scrollable: true,
    content: Column(
      mainAxisSize: MainAxisSize.min,
      children: [
        TextField(
          controller: group,
          autofocus: true,
          onSubmitted: (_) => _apply(),
          decoration: const InputDecoration(labelText: 'State group (letters, digits, _)'),
          onChanged: (_) => setState(() {}),
        ),
        TextField(
          controller: count,
          onSubmitted: (_) => _apply(),
          keyboardType: TextInputType.number,
          decoration: const InputDecoration(labelText: 'Number of states (2-16)'),
          onChanged: (_) => setState(() {}),
        ),
        CheckboxListTile(
          value: all,
          title: const Text('Show in all states'),
          onChanged: (v) => setState(() => all = v ?? false),
        ),
        if (!all)
          TextField(
            controller: state,
            onSubmitted: (_) => _apply(),
            keyboardType: TextInputType.number,
            decoration: const InputDecoration(labelText: 'Show only in state (from 1)'),
            onChanged: (_) => setState(() {}),
          ),
      ],
    ),
    actions: [
      TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
      FilledButton(onPressed: choice == null ? null : _apply, child: const Text('Apply')),
    ],
  );
}

/// What values the control's parameter takes. A widget has no range of its own (SDK ui-reference 6: it edits the bound
/// host parameter, normalized 0..1); the range, unit, steps and choice names belong to the plugin's parameter.
List<Widget> parameterRange(StudioDocument doc, Json node) {
  final indices = <int>{
    if (node['previewParameter'] is int) node['previewParameter'] as int,
    for (final b in (node['bindings'] as List? ?? []).cast<Json>())
      if (RegExp(r'^Parameter (\d+)$').firstMatch(b['value'].toString()) case final m?)
        int.parse(m.group(1)!),
  };
  final rows = <Widget>[];
  for (final index in indices) {
    final found = doc.parameters.where((p) => p['index'] == index);
    final meta = found.isEmpty ? null : found.first['metadata'] as Json?;
    if (found.isEmpty) continue;
    if (!doc.livePreview && node['type'] != 'Button') continue;
    if (meta == null || meta['min'] == null || meta['max'] == null) continue;
    final choices = meta['choices'] as List?;
    final interval = (meta['interval'] as num?) ?? 0;
    final steps =
        choices?.length ??
        (interval > 0
            ? (((meta['max'] as num) - (meta['min'] as num)) / interval).round() + 1
            : null);
    if (doc.livePreview) {
      final unit = meta['unit'] == null || meta['unit'] == 'none' ? '' : ' ${meta['unit']}';
      rows.add(
        Text(
          '${_parameterTitle(found.first, index)} · ${meta['min']} to ${meta['max']}$unit'
          '${meta['default'] == null ? '' : ', default ${meta['default']}$unit'}'
          '${steps == null ? ', continuous' : ', $steps steps'}',
          style: const TextStyle(fontSize: 11),
        ),
      );
      if (choices != null) {
        rows.add(Text('Choices: ${choices.join(', ')}', style: const TextStyle(fontSize: 11)));
      }
    }
    if (steps != null &&
        node['type'] == 'Button' &&
        (node['data'] as Json?)?['numButtonsInGroup'] is int &&
        math.max(2, (node['data'] as Json)['numButtonsInGroup'] as int) != steps) {
      rows.add(
        Text(
          'This button group has ${(node['data'] as Json)['numButtonsInGroup']} buttons, the parameter has $steps steps.',
          style: const TextStyle(fontSize: 11, color: Colors.orangeAccent),
        ),
      );
    }
  }
  return rows;
}

class _BindControl extends StatefulWidget {
  const _BindControl({super.key, required this.doc, required this.node});
  final StudioDocument doc;
  final Json node;

  @override
  State<_BindControl> createState() => _BindControlState();
}

class _BindControlState extends State<_BindControl> {
  final parameter = TextEditingController();
  final choices = TextEditingController();
  final focus = FocusNode();
  bool get picture => widget.node['type'] == 'Image';
  late String sdk = picture ? 'button-toggle' : 'combobox';
  bool expanded = false;
  String? issue;

  @override
  void dispose() {
    parameter.dispose();
    choices.dispose();
    focus.dispose();
    super.dispose();
  }

  void submit() {
    final id = int.tryParse(parameter.text.trim());
    if (id == null || id < 0 || id >= 4096) {
      setState(() => issue = 'Enter a parameter number from 0 to 4095.');
      return;
    }
    final existing = widget.doc.preview.settings[id];
    if (sdk == 'combobox' && existing != null && existing.choices.isEmpty) {
      setState(
        () => issue = 'Choose a parameter with choices, or add choices in its preview settings.',
      );
      return;
    }
    final options = switch (sdk) {
      'button-toggle' when existing == null => const ['Off', 'On'],
      'combobox' when existing == null =>
        choices.text.split(',').map((item) => item.trim()).toList(),
      _ => const <String>[],
    };
    if (sdk == 'combobox' &&
        existing == null &&
        (options.length < 2 || options.any((item) => item.isEmpty))) {
      setState(() => issue = 'Use at least two comma-separated choices.');
      return;
    }
    setState(() => issue = null);
    ParameterSettings? numeric;
    var prefix = '';
    if (sdk == 'knob-value') {
      final label = widget.node['data']['text'] as String;
      final match = RegExp(r'^\s*(.*?)\s*([+-]?\d+(?:\.\d+)?)\s*([^\d]*)$').firstMatch(label);
      prefix = match?[1]?.trim() ?? '';
      if (existing == null) {
        try {
          final parts = choices.text.trim().split(RegExp(r'[ ,]+'));
          if (parts.length != 3) throw const FormatException();
          final start = double.parse(match?[2] ?? parts.first);
          numeric = ParameterSettings(
            name: prefix.isEmpty ? label : prefix,
            unit: match?[3]?.trim() ?? '',
            min: double.parse(parts[0]),
            max: double.parse(parts[1]),
            step: double.parse(parts[2]),
            value: start,
            defaultValue: start,
            choices: const [],
          ).checked();
        } catch (_) {
          setState(
            () =>
                issue = 'Enter minimum, maximum and step. Include the current value in the range.',
          );
          return;
        }
      }
    }
    widget.doc.bindControl(widget.node, sdk, id, options, numeric: numeric, prefix: prefix);
  }

  @override
  Widget build(BuildContext context) {
    final disabled = widget.doc.busy;
    if (!expanded) {
      return OutlinedButton.icon(
        icon: const Icon(Icons.link),
        label: const Text('Bind control'),
        onPressed: disabled
            ? null
            : () {
                setState(() => expanded = true);
                focus.requestFocus();
              },
      );
    }
    final existing = widget.doc.preview.settings[int.tryParse(parameter.text.trim())];
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (!picture)
          Wrap(
            spacing: 4,
            children: [
              for (final (kind, title) in const [
                ('combobox', 'Menu'),
                ('button-toggle', 'Toggle'),
                ('label-value', 'Value'),
                ('knob-value', 'Drag value'),
              ])
                ChoiceChip(
                  label: Text(title),
                  selected: sdk == kind,
                  showCheckmark: false,
                  onSelected: disabled
                      ? null
                      : (_) => setState(() {
                          sdk = kind;
                          issue = null;
                        }),
                ),
            ],
          )
        else
          const Text(
            'Use this picture as the on state of a toggle. Set an off image in Appearance.',
          ),
        TextField(
          controller: parameter,
          focusNode: focus,
          keyboardType: TextInputType.number,
          enabled: !disabled,
          decoration: const InputDecoration(labelText: 'Parameter number'),
          onChanged: (_) => setState(() => issue = null),
          onSubmitted: (_) => submit(),
        ),
        if (existing != null) Text(existing.name),
        if (sdk == 'knob-value' && existing == null)
          TextField(
            controller: choices,
            enabled: !disabled,
            onSubmitted: (_) => submit(),
            decoration: const InputDecoration(
              labelText: 'Min, max, step',
              hintText: '-12, 12, 1',
              helperText: 'Keeps the caption and unit from the text.',
              helperMaxLines: 2,
            ),
          ),
        if (sdk == 'combobox' && existing == null) ...[
          TextField(
            controller: choices,
            enabled: !disabled,
            decoration: const InputDecoration(
              labelText: 'Preview choices',
              hintText: 'Sine, Saw, Square',
            ),
            onChanged: (_) {
              if (issue != null) setState(() => issue = null);
            },
            onSubmitted: (_) => submit(),
          ),
          const Text('Separate choices with commas. The MPC uses the plugin’s list.'),
        ],
        if (issue != null)
          Text(issue!, style: TextStyle(color: Theme.of(context).colorScheme.error)),
        Wrap(
          alignment: WrapAlignment.end,
          spacing: 6,
          children: [
            TextButton(
              onPressed: disabled ? null : () => setState(() => expanded = false),
              child: const Text('Cancel'),
            ),
            FilledButton(onPressed: disabled ? null : submit, child: const Text('Bind')),
          ],
        ),
      ],
    );
  }
}
