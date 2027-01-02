// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

import '../canvas.dart' show skinColor;
import '../display_names.dart';
import '../document.dart';
import '../number_selection.dart';
import '../parameter_settings.dart';
import '../tool_bridge.dart' show Json;

String parameterName(StudioDocument doc, int index) {
  final custom = doc.preview.settings[index];
  if (custom != null) return custom.name;
  final row = doc.parameters.where((p) => p['index'] == index).firstOrNull;
  return parameterTitle(row, index);
}

String parameterTitle(Json? row, int index) {
  final name = row?['name']?.toString().trim() ?? '';
  if (name.isEmpty) return 'Parameter $index';
  // Keep the catalogue's spelling, including units and musical abbreviations.
  return name.contains('_') ? displayName(name) : name;
}

String controlTitle(Json node) {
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
          '${parameterTitle(found.first, index)} · ${meta['min']} to ${meta['max']}$unit'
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

/// Keep the scope choice while editing a shared definition on this screen.
class ComponentLabelSizes extends StatefulWidget {
  const ComponentLabelSizes({super.key, required this.doc, required this.instance});
  final StudioDocument doc;
  final Json instance;

  @override
  State<ComponentLabelSizes> createState() => _ComponentLabelSizesState();
}

class _ComponentLabelSizesState extends State<ComponentLabelSizes> {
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
        PropertyInput(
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

class PropertyInput extends StatefulWidget {
  const PropertyInput({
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
  State<PropertyInput> createState() => _PropertyInputState();
}

class _PropertyInputState extends State<PropertyInput> {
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
          padding: const EdgeInsets.only(top: 10, bottom: 10),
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
                          style: const TextStyle(fontSize: 14),
                          onChanged: (_) => setState(() {}),
                          keyboardType: const TextInputType.numberWithOptions(signed: true),
                          onSubmitted: (_) => apply(),
                          decoration: InputDecoration(
                            labelText: const ['X', 'Y', 'W', 'H'][i],
                            isDense: true,
                            contentPadding: const EdgeInsets.symmetric(horizontal: 8, vertical: 11),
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
                  title: Text(parameterTitle(p, index)),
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

class BindControl extends StatefulWidget {
  const BindControl({super.key, required this.doc, required this.node});
  final StudioDocument doc;
  final Json node;

  @override
  State<BindControl> createState() => _BindControlState();
}

class _BindControlState extends State<BindControl> {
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
