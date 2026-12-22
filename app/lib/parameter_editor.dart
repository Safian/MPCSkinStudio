// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'number_selection.dart';

import 'package:material_ui/material_ui.dart';

import 'component_inspector.dart' show InspectorSection;
import 'document.dart';
import 'parameter_settings.dart';

import 'dart:math' show Random;

// A canvas double-click reveals the same control used for single selections.
// Wait until the inspector (possibly a mobile sheet) has rebuilt.
final _panels = Expando<_ParameterPanelState>();

Future<void> editParameter(
  BuildContext context,
  StudioDocument doc,
  int id, {
  bool focusValue = false,
}) async {
  if (doc.busy || doc.livePreview || id < 0) return;
  await WidgetsBinding.instance.endOfFrame;
  if (context.mounted) _panels[doc]?.reveal(id, focusValue);
}

class ParameterPanel extends StatefulWidget {
  const ParameterPanel({super.key, required this.doc, required this.ids, required this.title});
  final StudioDocument doc;
  final Set<int> ids;
  final String Function(int) title;

  @override
  State<ParameterPanel> createState() => _ParameterPanelState();
}

class _ParameterPanelState extends State<ParameterPanel> {
  int? chosen;
  int revision = 0;
  final section = ExpansibleController();
  final nameFocus = FocusNode();
  final valueFocus = FocusNode();

  @override
  void initState() {
    super.initState();
    _panels[widget.doc] = this;
  }

  @override
  void dispose() {
    if (_panels[widget.doc] == this) _panels[widget.doc] = null;
    section.dispose();
    nameFocus.dispose();
    valueFocus.dispose();
    super.dispose();
  }

  Future<void> reveal(int id, bool focusValue) async {
    if (!widget.ids.contains(id)) return;
    setState(() => chosen = id);
    section.expand();
    await WidgetsBinding.instance.endOfFrame;
    if (!mounted || chosen != id) return;
    final focus = focusValue ? valueFocus : nameFocus;
    focus.requestFocus();
    final target = focus.context;
    if (target != null && target.mounted) Scrollable.ensureVisible(target, alignment: .3);
  }

  @override
  Widget build(BuildContext context) {
    final doc = widget.doc;
    final id = widget.ids.contains(chosen) ? chosen! : widget.ids.first;
    final settings = doc.parameterSettings(id);
    return InspectorSection(
      widget.doc.activeProject == null ? 'Dummy values · session' : 'Dummy values · project',
      detail: doc.preview.reading(id) == null
          ? settings.formattedValue
          : 'MPC · ${doc.preview.reading(id)!['display']}',
      controller: section,
      children: [
        if (widget.ids.length > 1)
          DropdownButton<int>(
            isExpanded: true,
            value: id,
            items: [
              for (final option in widget.ids)
                DropdownMenuItem(
                  value: option,
                  child: Text(widget.title(option), overflow: TextOverflow.ellipsis),
                ),
            ],
            onChanged: (v) => setState(() => chosen = v),
          ),
        Wrap(
          children: [
            TextButton.icon(
              onPressed: doc.busy
                  ? null
                  : () => doc.setParameterSettings(id, settings.randomMock(Random())),
              icon: const Icon(Icons.casino_outlined),
              label: const Text('Rand'),
            ),
            if (doc.preview.mockMode)
              TextButton(onPressed: doc.followPlugin, child: const Text('Follow MPC')),
          ],
        ),
        _ParameterEditor(
          key: ValueKey((id, doc.preview.settings[id], doc.preview.values[id], revision)),
          initial: settings,
          nameFocus: nameFocus,
          valueFocus: valueFocus,
          persistent: doc.activeProject != null,
          onApply: (settings) => doc.setParameterSettings(id, settings),
          onRevert: () => setState(() => revision++),
        ),
      ],
    );
  }
}

class _ParameterEditor extends StatefulWidget {
  const _ParameterEditor({
    super.key,
    required this.initial,
    required this.nameFocus,
    required this.valueFocus,
    required this.persistent,
    required this.onApply,
    required this.onRevert,
  });

  final ParameterSettings initial;
  final FocusNode nameFocus, valueFocus;
  final bool persistent;
  final ValueChanged<ParameterSettings> onApply;
  final VoidCallback onRevert;

  @override
  State<_ParameterEditor> createState() => _ParameterEditorState();
}

class _ParameterEditorState extends State<_ParameterEditor> {
  late final initial = widget.initial;
  late final name = TextEditingController(text: initial.name);
  late final unit = TextEditingController(text: initial.unit);
  late final minimum = _number(initial.min);
  late final maximum = _number(initial.max);
  late final step = _number(initial.step);
  late final value = _number(initial.value);
  late final standard = _number(initial.defaultValue);
  late final separator = initial.choices.any((s) => s.contains(',')) ? '|' : ',';
  late final labels = TextEditingController(text: initial.choices.join('$separator '));
  late bool discrete = initial.choices.isNotEmpty;
  late int currentIndex = initial.choices.isNotEmpty ? initial.value.round() : 0;
  late int defaultIndex = initial.choices.isNotEmpty ? initial.defaultValue.round() : 0;
  String? error;

  TextEditingController _number(double n) =>
      TextEditingController(text: n.toString().replaceFirst(RegExp(r'\.0$'), ''));

  @override
  void dispose() {
    for (final c in [name, unit, minimum, maximum, step, value, standard, labels]) {
      c.dispose();
    }
    super.dispose();
  }

  List<String> get choices =>
      labels.text.split(separator).map((s) => s.trim()).where((s) => s.isNotEmpty).toList();

  double? _read(TextEditingController c) {
    final n = double.tryParse(c.text.trim().replaceAll(',', '.'));
    return n != null && n.isFinite ? n : null;
  }

  bool dirty = false;

  void _edit(VoidCallback change) => setState(() {
    dirty = true;
    error = null;
    change();
  });

  void _report(String message) => setState(() => error = message);

  void _apply() {
    if (!dirty) return;
    final title = name.text.trim();
    if (title.isEmpty) return _report('Enter a parameter name.');
    final items = discrete ? choices : <String>[];
    if (discrete && items.length < 2) return _report('Enter at least two choices.');
    final lo = discrete ? 0.0 : _read(minimum);
    final hi = discrete ? items.length - 1.0 : _read(maximum);
    final interval = discrete ? 1.0 : _read(step);
    final now = discrete ? currentIndex.toDouble() : _read(value);
    final reset = discrete ? defaultIndex.toDouble() : _read(standard);
    if (lo == null || hi == null || hi <= lo || !(hi - lo).isFinite) {
      return _report('Maximum must be greater than minimum.');
    }
    if (interval == null ||
        interval <= 0 ||
        interval > hi - lo ||
        !((hi - lo) / interval).isFinite) {
      return _report('Step must be positive and fit within the range.');
    }
    if (now == null || now < lo || now > hi || reset == null || reset < lo || reset > hi) {
      return _report('Value and default must be within the range.');
    }
    widget.onApply(
      ParameterSettings(
        name: title,
        unit: discrete ? '' : unit.text.trim(),
        min: lo,
        max: hi,
        step: interval,
        value: now,
        defaultValue: reset,
        choices: items,
      ),
    );
  }

  Widget _field(
    String label,
    TextEditingController c, {
    bool numeric = false,
    FocusNode? focus,
    String? hint,
    ValueChanged<String>? changed,
  }) => NumberSelection(
    controller: c,
    enabled: numeric,
    child: TextField(
      controller: c,
      focusNode: focus,
      selectAllOnFocus: true,
      textInputAction: TextInputAction.done,
      keyboardType: numeric
          ? const TextInputType.numberWithOptions(decimal: true, signed: true)
          : TextInputType.text,
      decoration: InputDecoration(labelText: label, hintText: hint, isDense: true),
      onSubmitted: (_) => _apply(),
      onChanged: (v) => _edit(() => changed?.call(v)),
    ),
  );

  Widget _pair(Widget a, Widget b) => LayoutBuilder(
    builder: (context, constraints) {
      if (constraints.maxWidth < MediaQuery.textScalerOf(context).scale(212)) {
        return Column(children: [a, const SizedBox(height: 12), b]);
      }
      return Row(
        children: [
          Expanded(child: a),
          const SizedBox(width: 10),
          Expanded(child: b),
        ],
      );
    },
  );

  Widget _choice(String title, List<String> items, int index, ValueChanged<int> update) => Column(
    crossAxisAlignment: CrossAxisAlignment.start,
    children: [
      Text(title, style: Theme.of(context).textTheme.labelMedium),
      DropdownButton<int>(
        isExpanded: true,
        value: index < items.length ? index : null,
        focusNode: title == 'Value' ? widget.valueFocus : null,
        items: [
          for (var i = 0; i < items.length; i++)
            DropdownMenuItem(
              value: i,
              child: Text(items[i], overflow: TextOverflow.ellipsis),
            ),
        ],
        onChanged: (v) {
          if (v != null) _edit(() => update(v));
        },
      ),
    ],
  );

  @override
  Widget build(BuildContext context) {
    final items = choices;
    return Column(
      mainAxisSize: MainAxisSize.min,
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (!widget.persistent)
          Padding(
            padding: const EdgeInsets.only(bottom: 8),
            child: Text('This session only', style: Theme.of(context).textTheme.bodySmall),
          ),
        _field('Name', name, focus: widget.nameFocus),
        const SizedBox(height: 8),
        SegmentedButton<bool>(
          segments: const [
            ButtonSegment(value: false, label: Text('Range')),
            ButtonSegment(value: true, label: Text('Choices')),
          ],
          showSelectedIcon: false,
          selected: {discrete},
          onSelectionChanged: (v) => _edit(() {
            discrete = v.single;
            error = null;
          }),
        ),
        const SizedBox(height: 10),
        if (discrete) ...[
          _field(
            'Choices (separate with $separator)',
            labels,
            hint: 'Off$separator On',
            changed: (_) {
              final count = choices.length;
              if (currentIndex >= count) currentIndex = 0;
              if (defaultIndex >= count) defaultIndex = 0;
            },
          ),
          const SizedBox(height: 16),
          _pair(
            _choice('Value', items, currentIndex, (v) => currentIndex = v),
            _choice('Default', items, defaultIndex, (v) => defaultIndex = v),
          ),
        ] else ...[
          _pair(
            _field('Value', value, numeric: true, focus: widget.valueFocus),
            _field('Default', standard, numeric: true),
          ),
          const SizedBox(height: 12),
          _pair(
            _field('Minimum', minimum, numeric: true),
            _field('Maximum', maximum, numeric: true),
          ),
          const SizedBox(height: 12),
          _pair(_field('Step', step, numeric: true), _field('Unit', unit, hint: 'dB, Hz, %')),
        ],
        if (error != null)
          Padding(
            padding: const EdgeInsets.only(top: 12),
            child: Text(error!, style: TextStyle(color: Theme.of(context).colorScheme.error)),
          ),
        if (dirty)
          Padding(
            padding: const EdgeInsets.only(top: 8),
            child: Wrap(
              alignment: WrapAlignment.end,
              spacing: 6,
              children: [
                TextButton(onPressed: widget.onRevert, child: const Text('Revert')),
                FilledButton(onPressed: _apply, child: const Text('Apply dummy value')),
              ],
            ),
          ),
        const SizedBox(height: 12),
      ],
    );
  }
}
