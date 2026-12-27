// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:file_picker/file_picker.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import 'canvas.dart';
import 'component_background.dart';
import 'component_inspector.dart';
import 'control_replacement.dart';
import 'core/skin_structure.dart' show fontNames, fontStyles;
import 'display_names.dart';
import 'document.dart';
import 'geometry.dart';
import 'inspector/batch_inspector.dart';
import 'inspector/inspector_dialogs.dart';
import 'inspector_colour.dart';
import 'label_layout.dart' show nativeLabelPosition;
import 'metal_dial.dart';
import 'parameter_editor.dart';
import 'platform/platform_info.dart';
import 'qlink_panel.dart';
import 'qlink_selection.dart';
import 'studio_theme.dart';
import 'tool_bridge.dart';
import 'wave_strip.dart';
import 'widgets/studio_chrome.dart';

export 'inspector/inspector_dialogs.dart'
    show
        parameterName,
        parameterRange,
        BoundsEditor,
        ParameterPicker,
        TextPropertyDialog,
        ColourPicker,
        StateChoice,
        StateDialog;

part 'inspector/inspector_appearance.dart';

class Inspector extends StatelessWidget {
  const Inspector({
    super.key,
    required this.doc,
    this.compact = false,
    this.quick = false,
    this.onExpand,
    this.scrollController,
  });
  final StudioDocument doc;
  final bool compact, quick;
  final VoidCallback? onExpand;
  final ScrollController? scrollController;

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
            controlTitle(node),
            choices.isEmpty ? null : () => _pickType(context, node, choices),
          );
    final screenTitle = (doc.screen?['name'] ?? projection?['name'] ?? 'Screen').toString();
    final name = doc.selectedIds.length > 1
        ? '${doc.selectedIds.length} selected'
        : node == null
        ? (screenTitle.toLowerCase().endsWith('screen') ? screenTitle : '$screenTitle Screen')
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
    final canSwap = doc.canSwapContainers;
    final peers = node == null ? <Json>[] : doc.placementPeers;
    final position = peers.indexWhere((peer) => peer['id'] == node?['id']);
    return SingleChildScrollView(
      key: ValueKey((tab, page, node?['id'])),
      controller: scrollController,
      padding: EdgeInsets.fromLTRB(16, compact ? 4 : 10, 16, 20),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          if (node != null && !doc.generic && node['definitionOwner'] != null)
            ComponentParts(doc: doc, node: node, parentOnly: true),
          if (doc.selectedIds.length > 1) BatchInspector(doc: doc) else header,
          if (node == null && doc.selectedIds.length <= 1) const Divider(height: 16),
          if (node != null && node['type'] == 'ComboBox') ...[
            const SizedBox(height: 8),
            FilledButton.tonalIcon(
              onPressed: doc.toggleShowListPanel,
              icon: Icon(doc.showListPanel ? Icons.visibility_off : Icons.list_alt, size: 18),
              label: Text(
                doc.showListPanel ? 'Hide list' : 'Show list items',
              ),
            ),
          ],
          if (node != null &&
              node['definitionEditable'] == true &&
              node['editable'] != true &&
              (node['definitionInstances'] as int? ?? 1) > 1)
            Text('Editing all instances', style: TextStyle(color: colours.onSurfaceVariant))
          else if (node != null && !editable)
            Text('Read-only', style: TextStyle(color: colours.onSurfaceVariant)),
          if (doc.selectedIds.length <= 1 && (node == null || node['editable'] != true))
            const SizedBox(height: 8),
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
            ComponentLabelSizes(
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
          if (node != null && (assignments.isNotEmpty || qLink != null || type != null)) ...[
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
            if (doc.canBindControl(node)) BindControl(key: ObjectKey(node), doc: doc, node: node),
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
          if (doc.selectedIds.length <= 1 && node == null && projection != null && !doc.generic) ...[
            _artwork(context, null, background ?? {}),
            if (links != null) ...[
              const SizedBox(height: 12),
              _InlineScreenQLinks(doc: doc, projection: projection, links: links),
            ],
          ] else if (doc.selectedIds.length <= 1 && node == null && projection != null && doc.generic) ...[
            if (links != null) ...[
              const SizedBox(height: 12),
              _InlineScreenQLinks(doc: doc, projection: projection, links: links),
            ],
          ] else if (node != null) ...[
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

class _InlineScreenQLinks extends StatefulWidget {
  const _InlineScreenQLinks({
    required this.doc,
    required this.projection,
    required this.links,
  });

  final StudioDocument doc;
  final Json projection;
  final Json links;

  @override
  State<_InlineScreenQLinks> createState() => _InlineScreenQLinksState();
}

class _InlineScreenQLinksState extends State<_InlineScreenQLinks> {
  bool _expanded = false;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final doc = widget.doc;
    final links = widget.links;
    final assignedCount = [
      for (var i = 1; i <= 16; i++)
        if (links['Q-Link $i'] is int && (links['Q-Link $i'] as int) >= 0) i,
    ].length;

    return Container(
      decoration: BoxDecoration(
        color: tokens.surface2,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: tokens.borderSubtle),
      ),
      clipBehavior: Clip.antiAlias,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          InkWell(
            onTap: () => setState(() => _expanded = !_expanded),
            child: Padding(
              padding: EdgeInsets.symmetric(horizontal: tokens.spaceMd, vertical: 11),
              child: Row(
                children: [
                  Icon(Icons.link, size: 18, color: tokens.accent),
                  SizedBox(width: tokens.spaceSm),
                  Expanded(child: Text('Q-Link', style: tokens.bodyStrong)),
                  Text(
                    '$assignedCount/16',
                    style: tokens.caption.copyWith(color: tokens.textSecondary),
                  ),
                  const SizedBox(width: 6),
                  Icon(
                    _expanded ? Icons.expand_less : Icons.expand_more,
                    size: 19,
                    color: tokens.textSecondary,
                  ),
                ],
              ),
            ),
          ),
          if (_expanded) ...[
            Divider(height: 1, color: tokens.borderSubtle),
            for (var i = 1; i <= 16; i++) ...[
              if (i > 1) Divider(height: 1, color: tokens.borderSubtle),
              () {
                final raw = links['Q-Link $i'];
                final paramId = raw is int && raw >= 0 ? raw : null;
                final label = paramId == null ? 'Unassigned' : parameterName(doc, paramId);
                return InkWell(
                  onTap: doc.busy
                      ? null
                      : () async {
                          final chosen = await showDialog<int>(
                            context: context,
                            builder: (_) => ParameterPicker(items: doc.parameters),
                          );
                          if (chosen != null && identical(widget.projection, doc.projection)) {
                            await doc.setQLink(i, chosen, widget.projection);
                          }
                        },
                  child: Padding(
                    padding: EdgeInsets.symmetric(horizontal: tokens.spaceMd, vertical: 8),
                    child: Row(
                      children: [
                        SizedBox(
                          width: 68,
                          child: Text(
                            'Q-Link $i',
                            style: tokens.caption.copyWith(
                              color: tokens.textSecondary,
                              fontWeight: FontWeight.w600,
                            ),
                          ),
                        ),
                        Expanded(
                          child: Text(
                            label,
                            maxLines: 1,
                            overflow: TextOverflow.ellipsis,
                            style: paramId == null
                                ? tokens.caption.copyWith(color: tokens.textMuted)
                                : tokens.body,
                          ),
                        ),
                        if (paramId != null)
                          IconButton(
                            tooltip: 'Clear Q-Link $i',
                            visualDensity: VisualDensity.compact,
                            constraints: const BoxConstraints.tightFor(width: 28, height: 28),
                            icon: Icon(Icons.close, size: 15, color: tokens.textSecondary),
                            onPressed: doc.busy
                                ? null
                                : () => doc.setQLink(i, -1, widget.projection),
                          ),
                      ],
                    ),
                  ),
                );
              }(),
            ],
          ],
        ],
      ),
    );
  }
}
