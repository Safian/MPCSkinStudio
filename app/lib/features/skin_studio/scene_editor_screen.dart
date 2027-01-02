// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The editor of a scene project: ask the agent for changes on the left, adjust and play on the skin, properties
// on the right. Every change is a version of the scene; the MPC files are rewritten when they are needed.

import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;

import 'package:flutter/gestures.dart' show PointerDeviceKind;
import 'package:flutter/services.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../../ai_provider.dart';
import '../../core/parameter_catalogue.dart';
import '../../core/scene/scene.dart';
import '../../core/scene/scene_insert.dart';
import '../../document.dart';
import '../../parameter_settings.dart';
import '../../platform/platform_info.dart';
import '../../project_export_dialog.dart';
import '../../scene/scene_agent_provider.dart';
import '../../scene/scene_layers.dart';
import '../../studio_theme.dart';
import '../../tool_bridge.dart';
import '../../widgets/app_menu.dart';
import '../../widgets/page_header.dart' show StatusChip;

import 'scene_library.dart';
import 'scene_project.dart';
import 'scene_view.dart';
import 'studio_parts.dart';

/// What the editor returns when the user leaves for the classic editor.
enum SceneEditorExit { classic }

enum _Mode { point, adjust, play }

/// Fields that describe how an element looks, which "Same for all" copies to its kind.
const _lookFields = [
  'size',
  'frames',
  'valueText',
  'color',
  'material',
  'tracking',
  'radius',
  'bevel',
];

class SceneEditorScreen extends ConsumerStatefulWidget {
  const SceneEditorScreen({super.key, required this.project});

  final SceneProject project;

  @override
  ConsumerState<SceneEditorScreen> createState() => _SceneEditorScreenState();
}

class _SceneEditorScreenState extends ConsumerState<SceneEditorScreen> {
  /// Bumped on every change, for the properties sheet, which is a route of its own.
  final _changes = ValueNotifier(0);

  @override
  void setState(VoidCallback fn) {
    super.setState(fn);
    _changes.value++;
  }

  SceneProject get project => widget.project;
  Scene get scene => project.scene;

  final _input = TextEditingController();
  final _chatScroll = ScrollController();
  _Mode _mode = _Mode.point;
  int _page = 0;
  String? _selectedId;

  /// The right panel lists the parts of the screen instead of the properties.
  bool _showLayers = false;
  Map<String, double> _values = const {};
  String? _playingId;
  Map<String, String> _texts = const {};

  ({String id, Offset offset, double scale})? _gesture;
  bool _resizing = false;
  Offset _start = Offset.zero;

  /// The agent request, if one is running.
  String? _busy;
  String? _error;
  AiProvider? _provider;
  int _generation = 0;

  /// The skin files are being written.
  bool _saving = false;

  /// What "Same for all" would copy: the element and its changed look.
  ({String id, Map<String, dynamic> look})? _spread;

  ParameterCatalogue get _catalogue {
    try {
      return ParameterCatalogue.parse(project.record['parameterCatalogue']);
    } on BridgeException {
      return ParameterCatalogue.none;
    }
  }

  SceneElement? _element(String? id) =>
      scene.pages[_page].elements.where((e) => e.id == id).firstOrNull;

  String _name(SceneElement e) {
    final kind = '${e.kind[0].toUpperCase()}${e.kind.substring(1)}';
    final label = e.data['label'] ?? e.data['text'];
    return '$kind · ${label ?? e.id}';
  }

  @override
  void dispose() {
    _provider?.cancel();
    _input.dispose();
    _chatScroll.dispose();
    _changes.dispose();
    super.dispose();
  }

  void _refresh() {
    if (!mounted) return;
    setState(() {
      _page = math.min(_page, scene.pages.length - 1);
      if (_element(_selectedId) == null) _selectedId = null;
    });
  }

  Future<void> _guard(Future<void> Function() action) async {
    try {
      await action();
      if (mounted) setState(() => _error = null);
    } catch (error) {
      if (mounted) setState(() => _error = '$error');
    }
    _refresh();
  }

  /// Applies [edit] to a copy of the scene source as the next version.
  Future<void> _change(String label, void Function(Map<String, dynamic> source) edit) =>
      _guard(() async {
        // The agent's reply replaces the scene, so nothing is edited while it is on the way.
        if (_busy != null || _saving) return;
        final source = jsonDecode(project.text) as Map<String, dynamic>;
        edit(source);
        await project.apply(source, label);
      });

  Map<String, dynamic> _raw(Map<String, dynamic> source, String id) =>
      [for (final page in source['pages'] as List) ...page['elements'] as List]
          .cast<Map<String, dynamic>>()
          .firstWhere((e) => e['id'] == id);

  Future<void> _set(SceneElement e, String field, Object? value) async {
    await _change('${_name(e)}: $field', (source) => _raw(source, e.id)[field] = value);
    if (_lookFields.contains(field) && mounted) {
      setState(() => _spread = (id: e.id, look: {field: value}));
    }
  }

  /// Adds a part of the kit to the shown screen; a control asks for its parameter first.
  Future<void> _add(String kind, {String material = 'paint.black'}) async {
    if (_busy != null || _saving) return;
    SceneParameter? parameter;
    if (sceneKindNeedsParameter(kind)) {
      if (scene.parameters.isEmpty) {
        setState(() => _error = 'This skin has no plugin parameters, so it cannot take controls.');
        return;
      }
      parameter = await showSceneParameterPicker(context, scene, {
        for (final e in scene.pages[_page].elements)
          if (e.data['param'] case final String id) id,
      });
      if (parameter == null || !mounted) return;
    }
    String? id;
    await _change('Add ${sceneKindName(kind)}', (source) {
      id = insertElement(source, _page, kind, parameter: parameter, material: material);
    });
    // Adjust is the mode that moves the new part to its place.
    if (mounted && _element(id) != null) {
      _setMode(_Mode.adjust);
      setState(() {
        _selectedId = id;
        _showLayers = false;
      });
    }
  }

  Future<void> _library() async {
    final part = await showSceneLibrary(context, scene, project.schema);
    if (part != null && mounted) await _add(part.kind, material: part.material);
  }

  Future<void> _setQLink(SceneElement e, int? slot) async {
    if (_busy != null || _saving) return;
    final parameter = e.data['param'] as String;
    await _change('${_name(e)}: Q-Link', (source) {
      final page = (source['pages'] as List)[_page] as Map;
      final mine = _raw(source, e.id);
      for (final other in (page['elements'] as List).cast<Map<String, dynamic>>()) {
        if (slot != null && other['id'] != e.id && other['qlink'] == slot) {
          if (mine['qlink'] == null) {
            other.remove('qlink');
          } else {
            other['qlink'] = mine['qlink'];
          }
        }
      }
      if (slot == null) {
        mine.remove('qlink');
      } else {
        mine['qlink'] = slot;
      }
    });
    // The user's own choice replaces what was fixed in the questions.
    project.qlinks = {...project.qlinks}
      ..remove(parameter)
      ..removeWhere((_, value) => value == slot);
    if (slot != null) project.qlinks[parameter] = slot;
    await _guard(project.save);
  }

  bool _canSpread(({String id, Map<String, dynamic> look}) spread) {
    final e = _element(spread.id);
    return e != null &&
        scene.pages.any(
          (page) => page.elements.any((other) => other.kind == e.kind && other.id != e.id),
        );
  }

  Future<void> _sameForAll() async {
    final spread = _spread;
    final e = spread == null ? null : _element(spread.id);
    if (spread == null || e == null) return;
    await _change('Same for all ${e.kind}s', (source) {
      for (final page in source['pages'] as List) {
        for (final other in (page['elements'] as List).cast<Map<String, dynamic>>()) {
          if (other['kind'] == e.kind) other.addAll(spread.look);
        }
      }
    });
    if (mounted) setState(() => _spread = null);
  }

  Future<void> _send() async {
    final text = _input.text.trim();
    if (text.isEmpty || _busy != null) return;
    final target = _element(_selectedId);
    final generation = ++_generation;
    bool live() => mounted && generation == _generation;
    setState(() {
      _busy = 'Changing the skin…';
      _error = null;
      _spread = null;
      project.messages.add(
        SceneMessage(
          true,
          text,
          element: target == null ? null : _name(target),
          elementId: target?.id,
        ),
      );
      _input.clear();
    });
    // Back to the newest words, when an earlier part of the conversation was shown.
    if (_chatScroll.hasClients) _chatScroll.jumpTo(0);
    try {
      final provider = await sceneDesigner(ref.read(documentProvider).aiBudget);
      if (!live()) return;
      if (provider == null) {
        throw const BridgeException('No AI provider is set up. Add one in Settings, Assistant.');
      }
      _provider = provider;
      final agent = await sceneAgent(provider);
      final before = target == null ? null : {...target.data};
      final proposal = await agent.refine(project.brief, scene, text, elementId: target?.id);
      if (!live()) return;
      await project.applyText(proposal.text, text);
      project.messages.add(
        SceneMessage(
          false,
          [proposal.note.isEmpty ? 'Done.' : proposal.note, ...proposal.findings].join('\n'),
          version: project.cursor,
        ),
      );
      await project.save();
      final after = target == null ? null : _element(target.id);
      if (before != null && after != null) {
        final look = {
          for (final field in _lookFields)
            if (after.data[field] != null && after.data[field] != before[field])
              field: after.data[field] as dynamic,
        };
        if (look.isNotEmpty) _spread = (id: after.id, look: look);
      }
    } catch (error) {
      if (live()) {
        _error = '$error';
        // The request can be sent again as it was.
        _input.text = text;
      }
    } finally {
      if (live()) {
        _busy = null;
        _refresh();
      }
    }
  }

  void _cancel() {
    _generation++;
    _provider?.cancel();
    setState(() => _busy = null);
  }

  Future<void> _history(int index) async {
    if (_busy != null || _saving) return;
    setState(() => _spread = null);
    await _guard(() => project.jumpTo(index));
  }

  /// Writes the skin files when the scene is newer than they are.
  Future<bool> _render() async {
    if (!project.needsRender) return true;
    setState(() => _saving = true);
    try {
      await project.render();
      return true;
    } catch (error) {
      if (mounted) setState(() => _error = 'Could not write the skin files. $error');
      return false;
    } finally {
      if (mounted) setState(() => _saving = false);
    }
  }

  Future<void> _leave([SceneEditorExit? exit]) async {
    if (_saving) return;
    if (_busy != null) _cancel();
    if (await _render()) {
      if (mounted) Navigator.pop(context, exit);
      return;
    }
    if (!mounted) return;
    final discard = await showDialog<bool>(
      context: context,
      builder: (c) => AlertDialog(
        title: const Text('The skin files were not updated'),
        content: const Text('Your scene is saved. The skin keeps its earlier look for now.'),
        actions: [
          TextButton(onPressed: () => Navigator.pop(c, false), child: const Text('Keep editing')),
          FilledButton(onPressed: () => Navigator.pop(c, true), child: const Text('Leave')),
        ],
      ),
    );
    if (discard == true && mounted) Navigator.pop(context);
  }

  /// The export dialog works on an open document, so the project is opened for as long as it shows.
  Future<void> _export() async {
    if (_saving || _busy != null || !await _render() || !mounted) return;
    final doc = ref.read(documentProvider);
    await doc.openSkinProject({...project.record});
    if (!mounted) return;
    if (doc.error != null) {
      setState(() => _error = doc.error);
      await doc.closeSkinProject();
      return;
    }
    await showProjectExportDialog(context, doc);
    await doc.closeSkinProject();
    // A sync from the export dialog may have brought in other files.
    if (mounted && await project.changedOutside() && mounted) {
      Navigator.pop(context, SceneEditorExit.classic);
    }
  }

  List<String> get _review => scene.review();

  Future<void> _showReview() => showDialog<void>(
    context: context,
    builder: (c) => AlertDialog(
      title: const Text('Review'),
      scrollable: true,
      content: Text(_review.isEmpty ? 'No findings.' : _review.join('\n')),
      actions: [TextButton(onPressed: () => Navigator.pop(c), child: const Text('Close'))],
    ),
  );

  List<(String, VoidCallback)> get _moreActions => [
    ('Library…', () => unawaited(_library())),
    ('Open in classic editor', () => unawaited(_leave(SceneEditorExit.classic))),
    ('Review layout', () => unawaited(_showReview())),
  ];

  // Gestures. Points are in canvas pixels.

  SceneElement? _hit(Offset point) {
    for (final e in scene.pages[_page].elements.reversed) {
      final b = e.bounds;
      if (Rect.fromLTWH(b.x, b.y, b.width, b.height).inflate(4).contains(point)) return e;
    }
    return null;
  }

  bool _resizable(SceneElement e) => e.kind != 'vu' && e.kind != 'tape';

  Offset _handle(SceneElement e) => Offset(e.bounds.right, e.bounds.bottom);

  void _tap(Offset point) {
    final e = _hit(point);
    if (_mode == _Mode.play) {
      if (e?.kind == 'key') {
        final parameter = scene.parameters[e!.data['param']]!;
        final radio = e.data['radio'] as Map?;
        final value = radio == null
            ? ((_values[parameter.id] ?? parameter.preview) >= .5 ? 0.0 : 1.0)
            : (radio['index'] as int) / ((radio['count'] as int) - 1);
        _play(parameter, value);
      }
      return;
    }
    // A part picked on the skin shows its properties.
    setState(() {
      _selectedId = e?.id;
      if (e != null) _showLayers = false;
    });
  }

  void _play(SceneParameter parameter, double value) {
    final row = _catalogue.rows.where((r) => r['index'] == parameter.index).firstOrNull;
    setState(() {
      _values = {..._values, parameter.id: value};
      _texts = {
        ..._texts,
        parameter.id: ParameterSettings.fromRow(parameter.index, row, null).formatNormalized(value),
      };
    });
  }

  void _dragStart(Offset point) {
    _start = point;
    if (_mode == _Mode.play) {
      final e = _hit(point);
      // The knob being turned is not a selection: nothing else may point at it.
      _playingId = e != null && e.data['param'] != null && e.kind != 'key' ? e.id : null;
      return;
    }
    final selected = _element(_selectedId);
    _resizing =
        selected != null && _resizable(selected) && (point - _handle(selected)).distance < 28;
    final e = _resizing ? selected : _hit(point);
    setState(() {
      _selectedId = e?.id;
      _gesture = e == null ? null : (id: e.id, offset: Offset.zero, scale: 1);
    });
  }

  void _dragUpdate(Offset point) {
    final e = _element(_mode == _Mode.play ? _playingId : _selectedId);
    if (e == null) return;
    if (_mode == _Mode.play) {
      final parameter = scene.parameters[e.data['param']]!;
      final value = (_values[parameter.id] ?? parameter.preview) + (_start.dy - point.dy) / 200;
      _start = point;
      _play(parameter, value.clamp(0.0, 1.0));
      return;
    }
    if (_gesture == null) return;
    final anchor = sceneAnchor(e);
    setState(() {
      _gesture = _resizing
          ? (
              id: e.id,
              offset: Offset.zero,
              scale: ((point - anchor).distance / math.max(1, (_start - anchor).distance)).clamp(
                .25,
                4,
              ),
            )
          : (id: e.id, offset: point - _start, scale: 1);
    });
  }

  Future<void> _dragEnd() async {
    final gesture = _gesture;
    final e = gesture == null ? null : _element(gesture.id);
    if (gesture == null || e == null) return;
    // The scene is changed before the first pause, so the gesture is dropped at once and not applied twice.
    final done = gesture.offset != Offset.zero
        ? _move(e, gesture.offset)
        : gesture.scale != 1
        ? _resize(e, gesture.scale)
        : null;
    setState(() => _gesture = null);
    await done;
  }

  Future<void> _move(SceneElement e, Offset delta) => _change('Move ${_name(e)}', (source) {
    final raw = _raw(source, e.id);
    num x(num v) => (v + delta.dx).round();
    num y(num v) => (v + delta.dy).round();
    if (raw['center'] case final List c) {
      raw['center'] = [x(c[0] as num), y(c[1] as num)];
    } else if (raw['rect'] case final List r) {
      raw['rect'] = [x(r[0] as num), y(r[1] as num), r[2], r[3]];
    } else {
      raw['points'] = [
        for (final point in raw['points'] as List) [x(point[0] as num), y(point[1] as num)],
      ];
    }
  });

  Future<void> _resize(SceneElement e, double factor) async {
    int scaled(num v, int min, int max) => (v * factor).round().clamp(min, max);
    switch (e.kind) {
      case 'knob':
        await _set(e, 'size', scaled(e.number('size'), 56, 160));
      case 'text':
        await _set(e, 'size', scaled(e.number('size'), 11, 96));
      case 'screw' || 'roller':
        await _set(e, 'radius', scaled(e.number('radius', 6), 3, 64));
      case 'reel':
        await _set(e, 'radius', scaled(e.number('radius'), 60, 200));
      default:
        final r = e.rect;
        await _set(e, 'rect', [
          r.x.round(),
          r.y.round(),
          scaled(r.width, 1, 1280),
          scaled(r.height, 1, 1280),
        ]);
    }
  }

  void _overlay(Canvas canvas) {
    final e = _element(_selectedId);
    if (e == null || _mode == _Mode.play) return;
    final tokens = context.studio;
    var b = Rect.fromLTWH(e.bounds.x, e.bounds.y, e.bounds.width, e.bounds.height);
    final gesture = _gesture;
    if (gesture != null) {
      final anchor = sceneAnchor(e);
      b = Rect.fromLTRB(
        anchor.dx + (b.left - anchor.dx) * gesture.scale,
        anchor.dy + (b.top - anchor.dy) * gesture.scale,
        anchor.dx + (b.right - anchor.dx) * gesture.scale,
        anchor.dy + (b.bottom - anchor.dy) * gesture.scale,
      ).shift(gesture.offset);
    }
    canvas.drawRect(
      b.inflate(6),
      Paint()
        ..color = tokens.accent
        ..style = PaintingStyle.stroke
        ..strokeWidth = 3,
    );
    final dot = Paint()..color = tokens.accent;
    if (_mode == _Mode.point) {
      canvas.drawCircle(b.topRight + const Offset(6, -6), 12, dot);
    } else if (_resizable(e)) {
      canvas.drawRect(Rect.fromCenter(center: b.bottomRight, width: 20, height: 20), dot);
    }
  }

  Widget _canvas({required bool phone}) => LayoutBuilder(
    builder: (context, bounds) {
      final width = math.max(
        1.0,
        math.min(
          bounds.maxWidth - (phone ? 16 : 32),
          bounds.maxHeight.isFinite
              ? (bounds.maxHeight - 32) * scene.width / scene.height
              : double.infinity,
        ),
      );
      Offset point(Offset local) => local * (scene.width / width);
      final view = SceneView(
        scene: scene,
        page: _page,
        values: _values,
        texts: _texts,
        gesture: _gesture,
        overlay: _overlay,
      );
      // On a phone a drag moves only after a hold, and two fingers resize.
      final Widget board = phone
          ? GestureDetector(
              onTapUp: (d) => _tap(point(d.localPosition)),
              onLongPressStart: (d) {
                if (_mode != _Mode.play) _dragStart(point(d.localPosition));
              },
              onLongPressMoveUpdate: (d) {
                if (_mode != _Mode.play) _dragUpdate(point(d.localPosition));
              },
              onLongPressEnd: (_) => unawaited(_dragEnd()),
              onScaleStart: (d) {
                if (_mode == _Mode.play) _dragStart(point(d.localFocalPoint));
              },
              onScaleUpdate: (d) {
                final e = _element(_selectedId);
                if (_mode == _Mode.play) {
                  _dragUpdate(point(d.localFocalPoint));
                } else if (d.pointerCount > 1 && e != null && _resizable(e)) {
                  setState(
                    () => _gesture = (id: e.id, offset: Offset.zero, scale: d.scale.clamp(.25, 4)),
                  );
                }
              },
              onScaleEnd: (_) => unawaited(_dragEnd()),
              child: view,
            )
          : GestureDetector(
              supportedDevices: PointerDeviceKind.values.toSet(),
              onTapUp: (d) => _tap(point(d.localPosition)),
              onPanStart: _mode == _Mode.point ? null : (d) => _dragStart(point(d.localPosition)),
              onPanUpdate: _mode == _Mode.point ? null : (d) => _dragUpdate(point(d.localPosition)),
              onPanEnd: _mode == _Mode.point ? null : (_) => unawaited(_dragEnd()),
              child: view,
            );
      return Center(
        child: SizedBox(width: width, child: board),
      );
    },
  );

  Widget _pages() => scene.pages.length < 2
      ? const SizedBox.shrink()
      : Padding(
          padding: const EdgeInsets.all(8),
          child: Wrap(
            spacing: 8,
            children: [
              for (final (index, page) in scene.pages.indexed)
                ChoiceChip(
                  label: Text(page.name),
                  selected: index == _page,
                  onSelected: (_) => setState(() {
                    _page = index;
                    _selectedId = null;
                  }),
                ),
            ],
          ),
        );

  List<Widget> _conversation() {
    final tokens = context.studio;
    return [
      if (project.messages.isEmpty)
        Text('Click anything on the skin, or just type.', style: tokens.body),
      for (final (index, message) in project.messages.indexed)
        if (message.mine)
          StudioBubble(text: message.text, tag: message.element)
        else
          Container(
            margin: const EdgeInsets.only(bottom: 12),
            padding: const EdgeInsets.all(12),
            decoration: BoxDecoration(
              color: tokens.surface3,
              borderRadius: BorderRadius.circular(tokens.radiusLg),
              border: Border.all(color: tokens.borderSubtle),
            ),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                Text(message.text, style: tokens.body),
                if (message.version == project.cursor && project.canUndo) ...[
                  const SizedBox(height: 8),
                  Wrap(
                    spacing: 8,
                    runSpacing: 8,
                    children: [
                      OutlinedButton(
                        onPressed: () => _history(project.cursor - 1),
                        child: const Text('Undo'),
                      ),
                      if (index == project.messages.length - 1)
                        if (_spread case final spread? when _canSpread(spread))
                          OutlinedButton(
                            onPressed: _sameForAll,
                            child: Text('Same for all ${_element(spread.id)!.kind}s'),
                          ),
                    ],
                  ),
                ],
              ],
            ),
          ),
      if (_busy != null) StudioProgress(label: _busy!, onCancel: _cancel),
      if (_error != null)
        Padding(
          padding: const EdgeInsets.only(bottom: 12),
          child: SelectableText(_error!, style: tokens.body.copyWith(color: tokens.danger)),
        ),
    ];
  }

  /// Starts at the top of its space and, once longer than it, stays with the newest message.
  Widget _chat(EdgeInsets padding) => Align(
    alignment: Alignment.topCenter,
    child: ListView(
      controller: _chatScroll,
      reverse: true,
      shrinkWrap: true,
      padding: padding,
      children: _conversation().reversed.toList(),
    ),
  );

  Widget _prompt() {
    final target = _element(_selectedId);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        if (target != null)
          Padding(
            padding: const EdgeInsets.only(bottom: 6),
            child: InputChip(
              label: Text(_name(target)),
              onDeleted: () => setState(() => _selectedId = null),
            ),
          ),
        StudioPromptField(
          controller: _input,
          hint: 'Ask for a change',
          onSend: _busy == null && !_saving ? _send : null,
        ),
      ],
    );
  }

  Widget _number(SceneElement e, String label, String field, num value) =>
      _field(e, label, field, '${value.round()}', (text) => int.tryParse(text));

  /// One property: its name on the left, its field on the right.
  Widget _row(String label, Widget field) => Padding(
    padding: const EdgeInsets.only(bottom: 10),
    child: MergeSemantics(
      child: Row(
        children: [
          Expanded(child: Text(label, style: context.studio.body)),
          const SizedBox(width: 10),
          SizedBox(width: 132, child: field),
        ],
      ),
    ),
  );

  Widget _field(
    SceneElement e,
    String label,
    String field,
    String value,
    Object? Function(String) parse,
  ) => _row(
    label,
    TextFormField(
      key: ValueKey('${e.id}-$field-$value'),
      initialValue: value,
      style: context.studio.body,
      onFieldSubmitted: (text) {
        final parsed = parse(text.trim());
        if (parsed != null && text.trim() != value) unawaited(_set(e, field, parsed));
      },
    ),
  );

  Widget _choice<T>(String label, T value, Map<T, String> options, ValueChanged<T> onChanged) =>
      _row(
        label,
        InputDecorator(
          decoration: const InputDecoration(),
          child: DropdownButton<T>(
            isExpanded: true,
            isDense: true,
            underline: const SizedBox.shrink(),
            style: context.studio.body,
            value: value,
            items: [
              for (final entry in options.entries)
                DropdownMenuItem(
                  value: entry.key,
                  child: Text(entry.value, maxLines: 1, overflow: TextOverflow.ellipsis),
                ),
            ],
            onChanged: (next) {
              if (next != null && next != value) onChanged(next);
            },
          ),
        ),
      );

  List<Widget> _properties(SceneElement? e) {
    final tokens = context.studio;
    if (e == null) {
      return [
        Text('Skin colours', style: tokens.title),
        const SizedBox(height: 10),
        for (final entry in (scene.source['palette'] as Map).entries)
          _row(
            '${entry.key}',
            TextFormField(
              key: ValueKey('palette-${entry.key}-${entry.value}'),
              initialValue: '${entry.value}',
              style: tokens.body,
              onFieldSubmitted: (text) => unawaited(
                _change(
                  'Colour ${entry.key}',
                  (source) => (source['palette'] as Map)[entry.key] = text.trim(),
                ),
              ),
            ),
          ),
      ];
    }
    final parameter = scene.parameters[e.data['param']];
    return [
      Text(_name(e), style: tokens.title),
      const SizedBox(height: 12),
      if (e.kind == 'knob' || e.kind == 'text') _number(e, 'Size', 'size', e.number('size')),
      if (e.kind == 'screw' || e.kind == 'roller' || e.kind == 'reel')
        _number(e, 'Radius', 'radius', e.number('radius', 6)),
      if (e.kind == 'reel') _number(e, 'Tape radius', 'tapeRadius', e.number('tapeRadius')),
      if (e.data['label'] != null) _field(e, 'Label', 'label', e.string('label'), (t) => t),
      if (e.data['text'] != null) _field(e, 'Text', 'text', e.string('text'), (t) => t),
      if (e.kind == 'text')
        _field(e, 'Colour', 'color', e.data['color'] as String? ?? r'$ink', (t) => t),
      if (e.kind == 'plate')
        _choice('Material', e.string('material'), {
          for (final m in sceneMaterials) m: m,
        }, (value) => unawaited(_set(e, 'material', value))),
      if (parameter != null)
        _choice('Parameter', parameter.id, {
          for (final p in scene.parameters.values) p.id: p.name,
        }, (value) => unawaited(_set(e, 'param', value))),
      if (e.kind == 'knob')
        _choice<int>('Q-Link', e.data['qlink'] as int? ?? 0, {
          0: 'None',
          for (var n = 1; n <= 16; n++) n: '$n',
        }, (value) => unawaited(_setQLink(e, value == 0 ? null : value))),
      Container(
        padding: const EdgeInsets.all(12),
        decoration: BoxDecoration(
          color: tokens.surface3,
          borderRadius: BorderRadius.circular(tokens.radiusMd),
          border: Border.all(color: tokens.borderSubtle),
        ),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Text('Motion', style: tokens.bodyStrong),
            const SizedBox(height: 4),
            Text(
              parameter == null
                  ? 'Stays still on the MPC. A part moves only if the plugin drives a parameter '
                        'for it.'
                  : e.kind == 'vu' || e.kind == 'reel'
                  ? 'Moves on the MPC only if the plugin drives ${parameter.name}.'
                  : 'Moves on the MPC with ${parameter.name}. A part moves only if the plugin '
                        'drives a parameter for it.',
              style: tokens.caption,
            ),
          ],
        ),
      ),
      const SizedBox(height: 10),
      Text('Drag on the skin to move or resize in Adjust.', style: tokens.caption),
      if (_spread case final spread? when spread.id == e.id && _canSpread(spread)) ...[
        const SizedBox(height: 10),
        OutlinedButton(onPressed: _sameForAll, child: Text('Same for all ${e.kind}s')),
      ],
      const SizedBox(height: 10),
      OutlinedButton.icon(
        onPressed: () => unawaited(
          _change('Remove ${_name(e)}', (source) {
            for (final page in source['pages'] as List) {
              (page['elements'] as List).removeWhere((other) => other['id'] == e.id);
            }
          }),
        ),
        icon: const Icon(Icons.delete_outline, size: 16),
        label: const Text('Remove element'),
      ),
    ];
  }

  Widget _inspector() => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      Expanded(
        child: ListView(
          padding: const EdgeInsets.all(14),
          children: _showLayers ? _layerList() : _properties(_element(_selectedId)),
        ),
      ),
      Padding(
        padding: const EdgeInsets.fromLTRB(14, 8, 14, 14),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            _showLayers
                ? FilledButton(
                    onPressed: () => setState(() => _showLayers = false),
                    child: const Text('Layers'),
                  )
                : OutlinedButton(
                    onPressed: () => setState(() => _showLayers = true),
                    child: const Text('Layers'),
                  ),
            const SizedBox(height: 8),
            OutlinedButton(
              onPressed: _busy == null && !_saving ? () => unawaited(_library()) : null,
              child: const Text('Library'),
            ),
          ],
        ),
      ),
    ],
  );

  /// The parts of the shown screen, topmost first, and the way to add one. Picking a part shows its properties.
  List<Widget> _layerList() {
    final tokens = context.studio;
    return [
      Text('Layers', style: tokens.title),
      const SizedBox(height: 10),
      MenuAnchor(
        builder: (_, controller, _) => OutlinedButton.icon(
          onPressed: _busy == null && !_saving
              ? () => controller.isOpen ? controller.close() : controller.open()
              : null,
          icon: const Icon(Icons.add, size: 16),
          label: const Text('Add element'),
        ),
        menuChildren: [
          for (final kind in sceneKinds)
            MenuItemButton(
              onPressed: () => unawaited(_add(kind)),
              child: Text(sceneKindName(kind)),
            ),
        ],
      ),
      const SizedBox(height: 6),
      for (final e in scene.pages[_page].elements.reversed)
        ListTile(
          selected: e.id == _selectedId,
          selectedTileColor: tokens.accentSoft,
          selectedColor: tokens.textPrimary,
          title: Text(_name(e), maxLines: 1, overflow: TextOverflow.ellipsis),
          onTap: () => setState(() {
            _selectedId = e.id;
            _showLayers = false;
          }),
        ),
    ];
  }

  void _setMode(_Mode mode) => setState(() {
    _mode = mode;
    _gesture = null;
    if (mode != _Mode.play) {
      _values = const {};
      _texts = const {};
    }
  });

  Widget _modeButton(String label, _Mode mode) => _mode == mode
      ? FilledButton(onPressed: () => _setMode(mode), child: Text(label))
      : OutlinedButton(onPressed: () => _setMode(mode), child: Text(label));

  Widget _versions() => MenuAnchor(
    builder: (_, controller, _) => OutlinedButton(
      onPressed: () => controller.isOpen ? controller.close() : controller.open(),
      child: const Text('Versions'),
    ),
    menuChildren: [
      for (final (index, version) in project.versions.indexed.toList().reversed)
        MenuItemButton(
          leadingIcon: Icon(index == project.cursor ? Icons.check : Icons.history, size: 18),
          onPressed: _busy == null ? () => _history(index) : null,
          child: ConstrainedBox(
            constraints: const BoxConstraints(maxWidth: 320),
            child: Text(
              '${index + 1}. ${version.label}',
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
            ),
          ),
        ),
    ],
  );

  Widget _topBar({required bool phone, required bool compact}) {
    final idle = _busy == null && !_saving;
    final undo = idle && project.canUndo ? () => unawaited(_history(project.cursor - 1)) : null;
    final redo = idle && project.canRedo ? () => unawaited(_history(project.cursor + 1)) : null;
    final export = idle ? () => unawaited(_export()) : null;
    Widget icon(String tip, IconData shape, VoidCallback? action) =>
        StudioIconButton(tooltip: tip, icon: shape, onPressed: action);
    return StudioTopBar(
      title: '${project.record['name']}',
      onBack: _saving ? null : () => unawaited(_leave()),
      chip: _saving ? const StatusChip(label: 'Saving the skin…') : null,
      center: phone
          ? const []
          : [
              _modeButton(compact ? 'Point' : 'Point and comment', _Mode.point),
              _modeButton('Adjust', _Mode.adjust),
              _modeButton('Play', _Mode.play),
            ],
      actions: [
        icon('Undo', Icons.undo, undo),
        if (!phone) icon('Redo', Icons.redo, redo),
        if (phone)
          _mode == _Mode.play
              ? FilledButton(onPressed: () => _setMode(_Mode.point), child: const Text('Play'))
              : OutlinedButton(onPressed: () => _setMode(_Mode.play), child: const Text('Play'))
        else
          _versions(),
        FilledButton(onPressed: export, child: const Text('Export')),
        if (!isMacOs)
          PopupMenuButton<VoidCallback>(
            tooltip: 'More',
            onSelected: (action) => action(),
            itemBuilder: (_) => [
              if (phone) ...[
                PopupMenuItem(value: redo, enabled: redo != null, child: const Text('Redo')),
                PopupMenuItem(value: _showVersions, child: const Text('Versions')),
                PopupMenuItem(value: _showProperties, child: const Text('Properties and layers')),
              ],
              for (final (label, action) in _moreActions)
                PopupMenuItem(value: action, child: Text(label)),
            ],
          ),
      ],
    );
  }

  void _showVersions() => unawaited(
    showDialog<void>(
      context: context,
      builder: (c) => SimpleDialog(
        title: const Text('Versions'),
        children: [
          for (final (index, version) in project.versions.indexed.toList().reversed)
            SimpleDialogOption(
              onPressed: () {
                Navigator.pop(c);
                unawaited(_history(index));
              },
              child: Text('${index + 1}. ${version.label}'),
            ),
        ],
      ),
    ),
  );

  void _showProperties() => unawaited(
    showModalBottomSheet<void>(
      context: context,
      isScrollControlled: true,
      useSafeArea: true,
      showDragHandle: true,
      builder: (sheet) => SizedBox(
        height: MediaQuery.sizeOf(sheet).height * .7,
        child: ValueListenableBuilder(
          valueListenable: _changes,
          builder: (_, _, _) => _inspector(),
        ),
      ),
    ),
  );

  Widget _body(bool phone) {
    final tokens = context.studio;
    if (phone) {
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          _pages(),
          Padding(
            padding: const EdgeInsets.all(8),
            child: AspectRatio(
              aspectRatio: scene.width / (scene.height + 40),
              child: _canvas(phone: true),
            ),
          ),
          Text(
            _mode == _Mode.play
                ? 'Drag a knob to turn it · tap a key'
                : 'Tap to point · hold and drag to move · pinch to resize',
            textAlign: TextAlign.center,
            style: tokens.caption,
          ),
          Expanded(child: _chat(const EdgeInsets.all(12))),
          Padding(padding: const EdgeInsets.all(12), child: _prompt()),
        ],
      );
    }
    // Half a laptop screen: narrower side panels, so the skin stays large enough to work on.
    final narrow = MediaQuery.sizeOf(context).width < 1160;
    return Row(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SizedBox(
          width: narrow ? 240 : 320,
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Expanded(child: _chat(const EdgeInsets.all(14))),
              Padding(padding: const EdgeInsets.all(12), child: _prompt()),
            ],
          ),
        ),
        VerticalDivider(width: 1, color: tokens.borderSubtle),
        Expanded(
          child: ColoredBox(
            color: tokens.sidebar,
            child: Column(
              children: [
                _pages(),
                Expanded(child: _canvas(phone: false)),
              ],
            ),
          ),
        ),
        VerticalDivider(width: 1, color: tokens.borderSubtle),
        SizedBox(width: narrow ? 220 : 280, child: _inspector()),
      ],
    );
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final width = MediaQuery.sizeOf(context).width;
    final phone = width < 900;
    final screen = PopScope<void>(
      canPop: false,
      onPopInvokedWithResult: (popped, _) {
        if (!popped) unawaited(_leave());
      },
      child: CallbackShortcuts(
        bindings: {
          for (final meta in [true, false]) ...{
            SingleActivator(LogicalKeyboardKey.keyZ, meta: meta, control: !meta): () {
              if (_busy == null) unawaited(_history(project.cursor - 1));
            },
            SingleActivator(LogicalKeyboardKey.keyZ, meta: meta, control: !meta, shift: true): () {
              if (_busy == null) unawaited(_history(project.cursor + 1));
            },
          },
          const SingleActivator(LogicalKeyboardKey.escape): () {
            if (_selectedId != null) {
              setState(() => _selectedId = null);
            } else {
              unawaited(_leave());
            }
          },
        },
        child: Focus(
          autofocus: true,
          child: Scaffold(
            backgroundColor: tokens.surface1,
            body: SafeArea(
              child: Column(
                children: [
                  _topBar(phone: phone, compact: width < 1160),
                  if (phone && _mode != _Mode.play)
                    Align(
                      alignment: Alignment.centerRight,
                      child: Padding(
                        padding: const EdgeInsets.only(right: 12, top: 6),
                        child: _mode == _Mode.adjust
                            ? FilledButton(
                                onPressed: () => _setMode(_Mode.point),
                                child: const Text('Adjust'),
                              )
                            : OutlinedButton(
                                onPressed: () {
                                  _setMode(_Mode.adjust);
                                  _showProperties();
                                },
                                child: const Text('Adjust'),
                              ),
                      ),
                    ),
                  Expanded(child: _body(phone)),
                ],
              ),
            ),
          ),
        ),
      ),
    );
    if (!isMacOs) return screen;
    return ScreenMenus(
      menus: [
        PlatformMenu(
          label: 'Skin',
          menus: [
            for (final (label, action) in _moreActions)
              PlatformMenuItem(label: label, onSelected: action),
          ],
        ),
      ],
      child: screen,
    );
  }
}
