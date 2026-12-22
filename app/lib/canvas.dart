// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'play_display.dart';
import 'agent_team.dart' show reviewBoard;

import 'core/skin_document.dart' show directParameter;
import 'core/studio_log.dart';
import 'platform/store_image.dart';
import 'platform/platform_info.dart';

import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';
import 'package:flutter/gestures.dart';
import 'package:flutter/services.dart';

import 'document.dart';
import 'qlink_selection.dart';
import 'label_layout.dart';
import 'core/skin_structure.dart' show fontHeightPerEm;
import 'label_text_dialog.dart';
import 'parameter_editor.dart' show editParameter;
import 'preview_state.dart';
import 'parameter_settings.dart';
import 'tool_bridge.dart';
import 'geometry.dart';
import 'gpu_preview.dart';
import 'foreign_gpu.dart';
import 'mpc/live_skin_control_stub.dart'
    if (dart.library.io) 'mpc/live_skin_control.dart';

Color skinColor(Object? value, [Color fallback = Colors.transparent]) {
  final text = value?.toString() ?? '';
  if (text == '0') return Colors.transparent;
  final parsed = int.tryParse(text, radix: 16);
  return parsed != null && text.length == 8 ? Color(parsed) : fallback;
}

Widget assetImage(String root, Object? name) {
  final target = assetPath(root, name);
  if (target == null) return const SizedBox.shrink();
  return StoreImage(target);
}

/// Each radio button occupies its own slot, separated by the SDK's 8 px gap.
Size catalogueFootprint(Json item) {
  final size = (item['size'] as List).cast<num>();
  final count = (item['radio'] as num?)?.toInt() ?? 1;
  return Size(size[0].toDouble() * count + 8.0 * (count - 1), size[1].toDouble());
}

class CatalogueDrag {
  const CatalogueDrag(this.item, this.projection);
  final Json item;
  final Json projection;
}

class SkinCanvas extends StatefulWidget {
  const SkinCanvas({
    super.key,
    required this.document,
    this.compact = false,
    this.focused = false,
    this.reviewable = false,
    this.onFocus,
    this.onInspect,
    this.onSelection,
    this.onAddAt,
    this.phoneChrome,
  });
  static const compactBackground = Color(0xff141517);
  final Widget Function(Widget board, Widget? modes, Widget? viewOptions)? phoneChrome;
  final bool reviewable;
  final bool compact;
  final bool focused;
  final VoidCallback? onFocus, onInspect, onSelection;
  final ValueChanged<Offset>? onAddAt;
  final StudioDocument document;
  @override
  State<SkinCanvas> createState() => _SkinCanvasState();
}

enum _LayerAction { add, copy, paste, modify, delete, backward }

class _SkinCanvasState extends State<SkinCanvas> {
  final transform = TransformationController();
  bool showAllLayers = false;
  bool outlines = false;
  bool editMode = true;
  bool previewControls = false;
  bool wasPlaying = false;
  int? playing;
  double initialValue = 0;
  double? _lastMoveY;
  final LiveSkinControl _liveControl = LiveSkinControl();
  Json? swapSource;
  Json? swapDestination;
  Offset? press;
  bool moved = false;
  bool _editing = false;
  Json? _pressedNode;
  Offset? _pressedArtPoint;
  int? _tapPointer;
  (Json, Offset, Duration, PointerDeviceKind)? _previousTap;

  final boardKey = GlobalKey();
  final focus = FocusNode();
  int? pointer;
  bool resizing = false;
  Json? gestureProjection;
  Map<String, Rect> original = {};
  Map<String, Rect> draft = {};
  String? selectedGpu;
  Json? gpuGesture;
  Rect? gpuDraft;

  @override
  void initState() {
    super.initState();
    wasPlaying = widget.document.livePreview;
  }

  Offset? boardPoint(Offset global, double scale) {
    final box = boardKey.currentContext?.findRenderObject();
    if (box is! RenderBox) return null;
    return box.globalToLocal(global) / scale;
  }

  void clearGesture() {
    final activeParam = playing;
    if (activeParam != null) {
      _liveControl.endDrag();
      widget.document.endPreviewInteraction(activeParam);
    }
    _lastMoveY = null;
    pointer = null;
    _tapPointer = null;
    _pressedNode = null;
    press = null;
    moved = false;
    playing = null;
    swapSource = null;
    swapDestination = null;
    original = {};
    draft = {};
    resizing = false;
    gestureProjection = null;
    gpuGesture = null;
    gpuDraft = null;
  }

  bool _locked(String id) {
    final locks = widget.document.lockedLayers;
    if (locks.contains(id)) return true;
    final parts = id.split('/');
    return parts.length > 2 && locks.contains('${parts[0]}/${parts[1]}');
  }

  Future<void> _chooseValue(StudioDocument doc, Json node, int param, Offset position) async {
    final configured = doc.parameterSettings(param).choices;
    var options = configured.isNotEmpty
        ? configured
        : ((node['previewOptions'] ?? node['labelSpec']?['choices']) as List?)
              ?.map((e) => e.toString())
              .toList();
    if ((options == null || options.length < 2) && node['type'] == 'ComboBox') {
      options = const ['Option 1', 'Option 2', 'Option 3', 'Option 4'];
    }
    if (options == null || options.length < 2 || _editing) return;
    final overlay = Overlay.of(context).context.findRenderObject() as RenderBox;
    final point = overlay.globalToLocal(position);
    final current = (doc.preview.value(param) * (options.length - 1)).round();
    final page = doc.projection;
    _editing = true;
    try {
      final result = await showMenu<int>(
        context: context,
        position: RelativeRect.fromRect(point & const Size(1, 1), Offset.zero & overlay.size),
        initialValue: current,
        items: [
          for (var i = 0; i < options.length; i++)
            CheckedPopupMenuItem(
              value: i,
              checked: i == current,
              child: Text(options[i].trim().isEmpty ? '—' : options[i]),
            ),
        ],
      );
      if (result != null &&
          mounted &&
          identical(widget.document, doc) &&
          identical(page, doc.projection) &&
          doc.livePreview) {
        StudioLog.info('play', 'ComboBox P$param -> index $result ("${options[result]}")');
        doc.setPreviewValue(param, result / (options.length - 1));
      }
    } finally {
      _editing = false;
    }
  }

  Json? _setupPage;
  String? _setupRoot;
  Json? _lastControl;
  Json? _lastControlPage;
  Offset? _lastControlPosition;
  Duration? _lastControlTime;

  List<Json> _detailRows(StudioDocument doc, String root) => doc.nodes
      .where(
        (n) =>
            (n['id'] as String).startsWith('$root/') &&
            (n['bounds']?['whenVisible'] != 'WhenFocussed' || doc.preview.showFocus),
      )
      .toList();

  void _setup(StudioDocument doc) {
    final detail = doc.projection?['detail'];
    if (detail is! Json || detail['root'] is! String) return;
    final native = doc.nodes.where((n) => n['type'] == detail['root']).firstOrNull;
    if (native == null) return;
    setState(() {
      _setupPage = doc.projection;
      _setupRoot = native['id'] as String;
      _lastControl = null;
    });
  }

  void _closeDetail() {
    widget.document.setPreviewOverlay(null);
    setState(() {
      _setupPage = null;
      _setupRoot = null;
      _lastControl = null;
      clearGesture();
    });
  }

  bool _isSetup(Json node) {
    final detail = widget.document.projection?['detail'];
    return detail is Json &&
        detail['trigger'] is String &&
        node['type'] == 'Button' &&
        node['definitionOwner'] == detail['trigger'];
  }

  bool _action(StudioDocument doc, Json node, String event, Offset point) {
    final actions = (node['previewActions'] as List? ?? const []).whereType<Json>().where(
      (a) => a['onAction'] == event,
    );
    // List buttons may also pulse the same host proxy. Opening the list must
    // not replace the current value or commit anything when cancelled.
    for (final action in [
      ...actions.where((a) => a['handler'] == 'Show Overlay'),
      ...actions.where((a) => a['handler'] == 'Toggle Switch'),
    ]) {
      final handle = action['resolved'] as String?;
      final id = directParameter(
        handle?.replaceFirst(RegExp(r'^(FromGesture|ResetOnGestureEnd)/'), ''),
      );
      if (action['handler'] == 'Toggle Switch') {
        if (id != null) {
          doc.selectPreviewParameter(id, toggle: true);
          return true;
        }
        if (handle != null && handle.startsWith('Local/')) {
          doc.setPreviewLocal(handle, (doc.preview.locals[handle] ?? 0) == 0 ? 1 : 0);
          return true;
        }
      }
      if (action['handler'] != 'Show Overlay') continue;
      final target = action['additionalData'] as String?;
      final rows = doc.previewOverlays[target];
      if (rows == null || target == null) continue;
      if (id != null && rows.any((n) => n['type'] == 'MenuOverlay')) {
        final options = node['previewOptions'] as List?;
        if ((options?.length ?? 0) > 1 || doc.parameterSettings(id).choices.length > 1) {
          _chooseValue(doc, node, id, point);
        } else {
          doc.selectPreviewParameter(id);
          setState(() => previewControls = true);
        }
      } else if (id != null && rows.any((n) => n['type'] == 'KnobOverlay')) {
        doc.selectPreviewParameter(id);
        setState(() => previewControls = true);
      } else {
        doc.setPreviewOverlay(target);
      }
      return true;
    }
    return false;
  }

  void _previewPress(
    StudioDocument doc,
    List<Json> targets,
    Offset point,
    Offset origin,
    PointerDownEvent event,
  ) {
    final hits = targets.reversed
        .where((node) => nodeRect(node, local: false).shift(-origin).contains(point))
        .toList();
    // An SDK component's gesture belongs to the whole control, including
    // the label, picture and transient list-open button painted over it.
    final foreground = hits
        .where(
          (n) =>
              n['type'] == 'Button' ||
              n['type'] == 'Knob' ||
              n['type'] == 'Slider' ||
              n['type'] == 'ComboBox' ||
              n['previewActions'] != null,
        )
        .firstOrNull;
    final trigger = hits
        .where(
          (n) =>
              n['previewActions'] != null &&
              (identical(n, foreground) ||
                  (foreground?['id'] as String?)?.startsWith("${n['id']}/") == true),
        )
        .firstOrNull;
    final previous = _lastControlTime;
    final twice =
        trigger != null &&
        previous != null &&
        identical(_lastControlPage, doc.projection) &&
        _lastControl?['id'] == trigger['id'] &&
        event.timeStamp - previous <= kDoubleTapTimeout &&
        (_lastControlPosition! - event.position).distance <= kTouchSlop;
    _lastControlTime = event.timeStamp;
    _lastControlPosition = event.position;
    _lastControlPage = doc.projection;
    _lastControl = trigger;
    if (trigger != null &&
        ((twice && _action(doc, trigger, 'Double Click', event.position)) ||
            _action(doc, trigger, 'Mouse Down', event.position))) {
      return;
    }
    for (final node in hits) {
      final param = node['previewParameter'] ?? node['previewMeterPeak'];
      if (param is! int ||
          !['Knob', 'Button', 'Slider', 'Label', 'Meter', 'ComboBox'].contains(node['type'])) {
        continue;
      }
      if (node['type'] == 'Label' && node['data']?['type'] == 'Text') continue;
      _lastControl = trigger ?? node;
      if (_isSetup(node)) {
        _setup(doc);
        return;
      }
      if (node['type'] == 'Knob' || node['type'] == 'Slider') {
        pointer = event.pointer;
        gestureProjection = doc.projection;
        playing = param;
        initialValue = doc.preview.value(param);
        _lastMoveY = event.position.dy;
        doc.beginPreviewInteraction(param);
        _liveControl.beginDrag(doc, node);
      }
      if (node['type'] == 'Button') {
        doc.beginPreviewInteraction(param);
        doc.endPreviewInteraction(param);
        _liveControl.sendTap(doc, node);
      }
      if (node['type'] == 'ComboBox') _chooseValue(doc, node, param, event.position);
      doc.selectPreviewParameter(
        param,
        toggle: node['type'] == 'Button',
        button: node['data'] as Json?,
      );
      return;
    }
    if (doc.preview.overlay != null) _closeDetail();
  }

  Offset _artPoint(Offset point, Json page) {
    final art = (page['rect'] as List).cast<num>();
    return point + Offset(art[0].toDouble(), art[1].toDouble());
  }

  Json? _hitLayer(List<Json> visible, Offset artPoint) {
    for (final node in visible.reversed) {
      if (_locked(node['id'] as String) || _locked("root/${node['topIndex']}")) continue;
      if (nodeRect(node, local: false).contains(artPoint)) return node;
    }
    return null;
  }

  Future<void> _layerMenu(Offset position, double scale, List<Json> visible) async {
    final doc = widget.document;
    final page = doc.projection;
    final point = boardPoint(position, scale);
    if (!editMode ||
        doc.livePreview ||
        doc.busy ||
        _editing ||
        moved ||
        page == null ||
        point == null) {
      return;
    }
    final art = (page['rect'] as List).cast<num>();
    if (!(Offset.zero & Size(art[2].toDouble(), art[3].toDouble())).contains(point)) return;
    final hit = _hitLayer(visible, _artPoint(point, page));
    final layer = hit == null
        ? null
        : doc.nodes.where((node) => node['id'] == "root/${hit['topIndex']}").firstOrNull;
    final editable = doc.canChangeLayer(layer);
    final canMove = layer != null && doc.backwardTarget(layer) != null;
    final paste = doc.canPasteLayer;
    final add = widget.onAddAt != null && !doc.generic && page['editablePage'] == true;
    if (!editable && !paste && !add) return;

    _previousTap = null;
    setState(clearGesture);
    if (editable) doc.selectNode(layer!['id'] as String);
    final overlay = Overlay.of(context).context.findRenderObject() as RenderBox;
    final local = overlay.globalToLocal(position);
    _editing = true;
    try {
      final action = await showMenu<_LayerAction>(
        context: context,
        position: RelativeRect.fromRect(local & const Size(1, 1), Offset.zero & overlay.size),
        items: [
          if (add) const PopupMenuItem(value: _LayerAction.add, child: Text('Add UI')),
          if (editable) const PopupMenuItem(value: _LayerAction.copy, child: Text('Copy')),
          if (paste) const PopupMenuItem(value: _LayerAction.paste, child: Text('Paste')),
          if (editable) const PopupMenuItem(value: _LayerAction.modify, child: Text('Modify')),
          if (canMove)
            const PopupMenuItem(value: _LayerAction.backward, child: Text('Send backward')),
          if (editable) const PopupMenuItem(value: _LayerAction.delete, child: Text('Delete')),
        ],
      );
      if (!mounted ||
          action == null ||
          !identical(widget.document, doc) ||
          !identical(doc.projection, page) ||
          doc.busy ||
          doc.livePreview ||
          !editMode) {
        return;
      }
      if (action == _LayerAction.add) {
        widget.onAddAt?.call(point);
        return;
      }
      if (action == _LayerAction.paste) {
        await doc.pasteLayer(at: layer == null ? point : point + const Offset(8, 8));
        if (mounted) focus.requestFocus();
        return;
      }
      if (layer == null || !doc.canChangeLayer(layer)) return;
      switch (action) {
        case _LayerAction.copy:
          await doc.copyLayer(layer);
          if (mounted) focus.requestFocus();
        case _LayerAction.modify:
          widget.onInspect?.call();
        case _LayerAction.backward:
          await doc.sendLayerBackward(layer);
        case _LayerAction.delete:
          if (identical(doc.selected, layer)) await doc.removeSelected();
        case _LayerAction.add:
        case _LayerAction.paste:
          break;
      }
    } finally {
      _editing = false;
    }
  }

  void begin(PointerDownEvent event, double scale, List<Json> visible) {
    final doc = widget.document;
    if ((!editMode && !doc.livePreview) ||
        doc.busy ||
        pointer != null ||
        (event.kind == PointerDeviceKind.mouse && (event.buttons & kPrimaryMouseButton) == 0)) {
      return;
    }
    final point = boardPoint(event.position, scale);
    if (point == null) return;
    clearGesture();
    focus.requestFocus();
    press = event.position;
    if (doc.livePreview) {
      final art = (doc.projection!['rect'] as List).cast<num>();
      final overlay = doc.preview.overlay == null ? null : doc.previewOverlays[doc.preview.overlay];
      final targets = overlay == null ? visible : overlay.where(doc.preview.visible).toList();
      _previewPress(doc, targets, point, Offset(art[0].toDouble(), art[1].toDouble()), event);
      return;
    }
    final tolerance =
        (event.kind == PointerDeviceKind.touch ? 14 : 9) /
        scale /
        transform.value.getMaxScaleOnAxis();
    if (doc.generic) {
      final views = doc.gpuViews
          .where((v) => v['screen'] == doc.projection?['name'] && v['placement'] is Json)
          .toList();
      Json? hit;
      for (final view in views.reversed) {
        final rect = nodeRect(view);
        final handle =
            doc.selectedIds.isEmpty &&
            selectedGpu == view['id'] &&
            view['placement']['resize'] == true &&
            (rect.bottomRight - point).distance <= tolerance;
        if (handle || rect.contains(point)) {
          hit = view;
          resizing = handle;
          break;
        }
      }
      if (hit != null) {
        doc.selectNode(null);
        setState(() => selectedGpu = hit!['id'] as String);
        if (resizing || hit['placement']['move'] == true) {
          pointer = event.pointer;
          gestureProjection = doc.projection;
          gpuGesture = hit;
        }
        return;
      }
      if (selectedGpu != null) setState(() => selectedGpu = null);
    }
    final selected = doc.selected;
    final selection = doc.editableSelection;
    if (doc.selectedIds.length == 1 &&
        selection.length == 1 &&
        !_locked(selection.keys.single) &&
        selected != null &&
        _visible(selected)) {
      final rect = selection.values.single;
      // Leave the centre available for moving even at phone scale.
      resizing = (rect.bottomRight - point).distance <= math.min(tolerance, rect.longestSide * 0.4);
    }
    if (!resizing) {
      final artPoint = _artPoint(point, doc.projection!);
      final hit = _hitLayer(visible, artPoint);
      final match = hit == null ? null : "root/${hit['topIndex']}";
      if (hit != null) {
        _pressedNode = hit;
        _pressedArtPoint = artPoint;
      }
      final shift =
          HardwareKeyboard.instance.isShiftPressed ||
          HardwareKeyboard.instance.isMetaPressed ||
          HardwareKeyboard.instance.isControlPressed;
      if (shift || match == null || !doc.selectedIds.contains(match)) {
        doc.selectNode(match, toggle: shift);
      }
      if (shift || match == null || doc.selectedIds.length != 1) {
        _previousTap = null;
        if (shift) return;
      } else {
        _tapPointer = event.pointer;
      }
    } else if (selected == null) {
      return;
    }
    if (_tapPointer == null) _previousTap = null;
    if (!doc.allSelectedEditable ||
        doc.selectedIds.any(_locked) ||
        !doc.selectedNodes.every(_visible)) {
      return;
    }
    pointer = event.pointer;
    gestureProjection = doc.projection;
    original = Map<String, Rect>.of(doc.editableSelection);
    if (!resizing && original.length == 1) swapSource = doc.selected;
  }

  void update(PointerMoveEvent event, double scale) {
    if (event.pointer == _tapPointer &&
        press != null &&
        (event.position - press!).distance > kTouchSlop) {
      _tapPointer = null;
      _previousTap = null;
    }
    if (event.pointer != pointer || press == null) return;
    if (!identical(gestureProjection, widget.document.projection) || widget.document.busy) {
      setState(clearGesture);
      return;
    }
    final displacement = event.position - press!;
    if (!moved && displacement.distance < (event.kind == PointerDeviceKind.touch ? 4 : 1)) return;
    moved = true;
    final parameter = playing;
    if (parameter != null) {
      widget.document.setPreviewValue(
        parameter,
        (initialValue - displacement.dy * .0085).clamp(0.0, 1.0).toDouble(),
      );
      final prevY = _lastMoveY ?? event.position.dy;
      _lastMoveY = event.position.dy;
      final zoom = scale * transform.value.getMaxScaleOnAxis();
      if (zoom > 0) {
        _liveControl.addDragDelta((event.position.dy - prevY) / zoom);
      }
      return;
    }
    // A selection may resize the surrounding panels. Use the drag distance,
    // not the board's new origin, to keep the grabbed control under the finger.
    final delta = displacement / (scale * transform.value.getMaxScaleOnAxis());
    if (gpuGesture != null) {
      setState(() => gpuDraft = gpuDragRect(gpuGesture!, delta, resize: resizing));
      return;
    }
    if (delta.distance < 1 && draft.isEmpty) return;
    setState(() {
      draft = resizing
          ? {original.keys.single: resizeRect(original.values.single, delta)}
          : moveRects(original, delta);
      swapDestination = _targetForDraft();
    });
  }

  bool _visible(Json node) {
    final doc = widget.document;
    return !doc.hiddenLayers.contains(node['id']) &&
        !doc.hiddenLayers.contains("root/${node['topIndex']}") &&
        doc.preview.visible(node, allLayers: !doc.livePreview && showAllLayers);
  }

  Json? _targetForDraft() {
    final source = swapSource;
    if (source == null || draft.length != 1 || resizing) return null;
    final proposed = draft.values.single;
    if (proposed == original.values.single) return null;
    final doc = widget.document;
    final target = doc.swapTarget(source, proposed);
    if (target == null || _locked(target['id'] as String) || !_visible(target)) return null;
    return target;
  }

  void finish(PointerEvent event, {bool cancel = false}) {
    if (_tapPointer == event.pointer) {
      final hit = _pressedNode;
      final previous = _previousTap;
      _tapPointer = null;
      _previousTap = null;
      if (!cancel &&
          !moved &&
          hit != null &&
          press != null &&
          (event.position - press!).distance <= kTouchSlop) {
        if (previous != null &&
            identical(previous.$1, hit) &&
            previous.$4 == event.kind &&
            event.timeStamp - previous.$3 <= kDoubleTapTimeout &&
            (previous.$2 - event.position).distance <= kTouchSlop) {
          final pointForEdit = _pressedArtPoint;
          setState(clearGesture);
          final target = _editTarget(hit, pointForEdit);
          if (target != null) {
            _editControl(target);
          } else {
            widget.onSelection?.call();
          }
          return;
        }
        _previousTap = (hit, event.position, event.timeStamp, event.kind);
        // Keep the second tap and drags available before an overlay covers the canvas.
        final tap = _previousTap;
        final selected = widget.document.selected;
        if (widget.onSelection != null && selected != null) {
          Future.delayed(kDoubleTapTimeout, () {
            if (mounted &&
                _previousTap == tap &&
                pointer == null &&
                editMode &&
                !widget.document.livePreview &&
                identical(widget.document.selected, selected)) {
              widget.onSelection?.call();
            }
          });
        }
      }
    }
    if (event.pointer != pointer) return;
    final edits = Map<String, Rect>.of(draft);
    final current =
        identical(gestureProjection, widget.document.projection) &&
        !widget.document.livePreview &&
        !widget.document.busy &&
        editMode;
    final source = swapSource;
    final target = current && !cancel && swapDestination != null ? _targetForDraft() : null;
    final changed = edits.entries.any((edit) => edit.value != original[edit.key]);
    final cancelledSwap = swapDestination != null && !identical(swapDestination, target);
    final view = gpuGesture, box = gpuDraft;
    final revision = widget.document.inspection?['revision'] as String?;
    setState(clearGesture);
    if (!current || cancel || cancelledSwap) return;
    if (view != null && box != null && revision != null && box != nodeRect(view)) {
      widget.document.editGpuPlacement(view, integerRect(box), revision);
    } else if (changed && !edits.keys.any(_locked)) {
      if (source != null && target != null) {
        widget.document.swapControls(source, target);
      } else {
        widget.document.editGeometry(edits);
      }
    }
  }

  int? _parameter(Json node) {
    final direct = node['previewParameter'] ?? node['labelSpec']?['parameter'];
    if (direct is int && direct >= 0) return direct;
    final pattern = RegExp(r'(?:^|/)Parameter (\d+)$');
    int? index(Object? handle) {
      final match = handle is String ? pattern.firstMatch(handle) : null;
      return match == null ? null : int.tryParse(match[1]!);
    }

    final handle = index(node['handle']);
    if (handle != null) return handle;
    final alias = node['data']?['handleName'] ?? 'Data';
    for (final entry in node['bindings'] as List? ?? const []) {
      if (entry['alias'] == alias) return index(entry['value']);
    }
    return null;
  }

  // Transparent browse buttons and artwork often cover the actual label.
  // Keep the visual hit inside the same instance and honour locked layers.
  Json? _editTarget(Json hit, [Offset? point]) {
    bool supported(Json n) =>
        n['type'] == 'Label' || n['type'] == 'Knob' || n['type'] == 'ComboBox';
    if (supported(hit)) return hit;
    final candidates = widget.document.nodes.where(
      (n) =>
          n['topIndex'] == hit['topIndex'] &&
          supported(n) &&
          _visible(n) &&
          !_locked(n['id'] as String),
    );
    if (point != null) {
      final target = candidates.where((n) => nodeRect(n, local: false).contains(point)).lastOrNull;
      if (target != null) return target;
    }
    return candidates.where((n) => n['type'] == 'Knob').firstOrNull ??
        candidates.where((n) => n['data']?['type'] == 'Value').firstOrNull ??
        candidates.firstOrNull;
  }

  Future<void> _editControl(Json node) async {
    final doc = widget.document;
    if (_editing ||
        !editMode ||
        doc.livePreview ||
        doc.busy ||
        doc.selectedIds.length != 1 ||
        _locked(node['id'] as String) ||
        !_visible(node) ||
        !doc.nodes.any((item) => identical(item, node))) {
      return;
    }
    final label = node['type'] == 'Label';
    final data = node['data'] as Json?;
    final text = data?['text'];
    _editing = true;
    try {
      if (label && data?['type'] == 'Text' && text is String) {
        final shared = node['definitionEditable'] == true;
        if (node['editable'] != true && !shared) return;
        if (!identical(doc.selected, node)) doc.selectNode(node['id'] as String);
        final page = doc.projection;
        final result = await showDialog<String>(
          context: context,
          builder: (_) => LabelTextDialog(initial: text, shared: shared),
        );
        if (!mounted ||
            result == null ||
            result == text ||
            !identical(widget.document, doc) ||
            !identical(page, doc.projection) ||
            !identical(doc.selected, node) ||
            doc.busy ||
            doc.livePreview ||
            _locked(node['id'] as String)) {
          return;
        }
        await doc.editProperty(node, {'op': 'setLabelText', 'text': result});
      } else if (node['type'] == 'Knob' ||
          node['type'] == 'ComboBox' ||
          (label && const ['Name', 'Value'].contains(data?['type']))) {
        final id = _parameter(node);
        if (id != null) {
          widget.onInspect?.call();
          await WidgetsBinding.instance.endOfFrame;
          if (!mounted) return;
          await editParameter(
            context,
            doc,
            id,
            focusValue: node['type'] == 'Knob' || data?['type'] == 'Value',
          );
        }
      }
    } finally {
      _editing = false;
    }
  }

  KeyEventResult keyEvent(FocusNode _, KeyEvent event) {
    if (event is! KeyDownEvent || widget.document.busy) return KeyEventResult.ignored;
    final doc = widget.document;
    if (doc.livePreview) {
      if (event.logicalKey == LogicalKeyboardKey.escape &&
          (_setupRoot != null || doc.preview.overlay != null || previewControls)) {
        if (previewControls) {
          setState(() => previewControls = false);
        } else {
          _closeDetail();
        }
        return KeyEventResult.handled;
      }
      final node = _lastControl;
      if (node != null &&
          identical(doc.projection, _lastControlPage) &&
          pointer == null &&
          (event.logicalKey == LogicalKeyboardKey.enter ||
              event.logicalKey == LogicalKeyboardKey.numpadEnter)) {
        if (_action(doc, node, 'Enter Pressed', _lastControlPosition!)) {
          return KeyEventResult.handled;
        }
        if (_isSetup(node)) {
          _setup(doc);
          return KeyEventResult.handled;
        }
        if (node['type'] == 'Button') {
          doc.selectPreviewParameter(
            node['previewParameter'] as int?,
            toggle: true,
            button: node['data'] as Json?,
          );
          return KeyEventResult.handled;
        }
      }
      return KeyEventResult.ignored;
    }
    if (editMode &&
        pointer == null &&
        widget.document.selectedIds.length == 1 &&
        (event.logicalKey == LogicalKeyboardKey.enter ||
            event.logicalKey == LogicalKeyboardKey.numpadEnter)) {
      final selected = widget.document.selected;
      final node = selected == null ? null : _editTarget(selected);
      if (node != null) {
        _previousTap = null;
        _editControl(node);
        return KeyEventResult.handled;
      }
    }
    if (event.logicalKey == LogicalKeyboardKey.escape) {
      if (pointer == null) return KeyEventResult.ignored;
      setState(clearGesture);
      return KeyEventResult.handled;
    }
    final delta = <LogicalKeyboardKey, Offset>{
      LogicalKeyboardKey.arrowLeft: const Offset(-1, 0),
      LogicalKeyboardKey.arrowRight: const Offset(1, 0),
      LogicalKeyboardKey.arrowUp: const Offset(0, -1),
      LogicalKeyboardKey.arrowDown: const Offset(0, 1),
    }[event.logicalKey];
    if (delta != null &&
        editMode &&
        pointer == null &&
        selectedGpu != null &&
        widget.document.selectedIds.isEmpty) {
      final doc = widget.document;
      final view = doc.gpuViews
          .where((v) => v['id'] == selectedGpu && v['screen'] == doc.projection?['name'])
          .firstOrNull;
      if (view != null && view['placement']?['move'] == true) {
        final step = HardwareKeyboard.instance.isShiftPressed ? 10.0 : 1.0;
        final next = gpuDragRect(view, delta * step, resize: false);
        if (next != nodeRect(view)) {
          doc.editGpuPlacement(view, integerRect(next), doc.inspection!['revision'] as String);
        }
        return KeyEventResult.handled;
      }
    }
    if (delta != null &&
        editMode &&
        widget.document.allSelectedEditable &&
        !widget.document.selectedIds.any(_locked) &&
        widget.document.selectedNodes.every(_visible) &&
        pointer == null) {
      final step = HardwareKeyboard.instance.isShiftPressed ? 10.0 : 1.0;
      widget.document.editGeometry(moveRects(widget.document.editableSelection, delta * step));
      return KeyEventResult.handled;
    }
    return KeyEventResult.ignored;
  }

  @override
  void didUpdateWidget(covariant SkinCanvas oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (wasPlaying != widget.document.livePreview ||
        oldWidget.focused != widget.focused ||
        oldWidget.compact != widget.compact ||
        oldWidget.document != widget.document) {
      _setupRoot = null;
      _setupPage = null;
      _lastControl = null;
      wasPlaying = widget.document.livePreview;
      _previousTap = null;
      clearGesture();
      previewControls = false;
      editMode = true;
      transform.value = Matrix4.identity();
    } else if (pointer != null && !identical(gestureProjection, widget.document.projection)) {
      clearGesture();
    }
  }

  @override
  void dispose() {
    _liveControl.dispose();
    transform.dispose();
    focus.dispose();
    super.dispose();
  }

  Widget _mode({bool floating = false, bool inRail = false}) {
    final iconOnly = floating || inRail;
    final colours = Theme.of(context).colorScheme;
    Widget button(bool edit, String name, IconData icon) {
      final active = editMode == edit;
      return Tooltip(
        message: name,
        child: Semantics(
          selected: active,
          button: true,
          child: InkWell(
            borderRadius: BorderRadius.circular(7),
            onTap: () => setState(() {
              clearGesture();
              editMode = edit;
            }),
            child: Container(
              height: iconOnly ? 44 : 36,
              padding: EdgeInsets.symmetric(horizontal: iconOnly ? 11 : 9),
              decoration: BoxDecoration(
                color: active ? colours.primary : Colors.transparent,
                borderRadius: BorderRadius.circular(7),
              ),
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  Icon(
                    icon,
                    size: 18,
                    color: active
                        ? colours.onPrimary
                        : floating
                        ? Colors.white
                        : colours.onSurface,
                  ),
                  if (!iconOnly) ...[
                    const SizedBox(width: 6),
                    Text(
                      name,
                      style: TextStyle(
                        color: active ? colours.onPrimary : colours.onSurface,
                        fontSize: 13,
                        fontWeight: FontWeight.w600,
                      ),
                    ),
                  ],
                ],
              ),
            ),
          ),
        ),
      );
    }

    return Material(
      color: floating ? Colors.transparent : colours.surface,
      borderRadius: BorderRadius.circular(8),
      child: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          button(true, 'Edit', Icons.edit_outlined),
          button(false, 'Pan / Zoom', Icons.pan_tool_outlined),
        ],
      ),
    );
  }

  Widget _viewMenu(StudioDocument doc, Json page, {bool floating = false, bool inRail = false}) {
    final photo = doc.hasDevicePhoto(page['name'] as String);
    final fixtures = !doc.generic && (page['fixtureRegions'] as List? ?? []).isNotEmpty;
    CheckedPopupMenuItem<VoidCallback> toggle(String label, bool checked, VoidCallback action) =>
        CheckedPopupMenuItem(value: action, checked: checked, child: Text(label));

    return PopupMenuButton<VoidCallback>(
      tooltip: 'View options',
      position: PopupMenuPosition.under,
      onSelected: (action) {
        if (mounted && identical(widget.document.projection, page)) action();
      },
      itemBuilder: (_) => [
        if (!doc.livePreview) ...[
          PopupMenuItem<VoidCallback>(
            value: () => transform.value = Matrix4.identity(),
            child: const Text('Reset zoom'),
          ),
          const PopupMenuDivider(),
        ] else ...[
          toggle(
            'Preview controls',
            previewControls,
            () => setState(() => previewControls = !previewControls),
          ),
          toggle(
            'Show focus rings',
            doc.preview.showFocus,
            () => doc.setPreviewFocus(!doc.preview.showFocus),
          ),
          PopupMenuItem(value: doc.resetPreview, child: const Text('Reset preview')),
          const PopupMenuDivider(),
        ],
        toggle(
          'Palette preview',
          doc.previewPalette,
          () => doc.setPalettePreview(!doc.previewPalette),
        ),
        toggle('Outlines', outlines, () => setState(() => outlines = !outlines)),
        if (!doc.livePreview)
          toggle(
            'Show all conditional layers',
            showAllLayers,
            () => setState(() {
              clearGesture();
              showAllLayers = !showAllLayers;
            }),
          ),
        if (fixtures && !doc.livePreview)
          toggle(
            'Screen graphics',
            doc.showFixtures,
            () => doc.setScreenGraphics(!doc.showFixtures),
          ),
        if (photo) ...[
          const PopupMenuDivider(),
          toggle('Device photo', doc.showPhoto, () => doc.setShowPhoto(!doc.showPhoto)),
          if (doc.showPhoto)
            PopupMenuItem<VoidCallback>(
              enabled: false,
              child: ListenableBuilder(
                listenable: doc,
                builder: (_, _) => Row(
                  children: [
                    const Text('Opacity'),
                    Expanded(
                      child: Slider(value: doc.photoOpacity, onChanged: doc.setPhotoOpacity),
                    ),
                    Text('${(doc.photoOpacity * 100).round()}%'),
                  ],
                ),
              ),
            ),
        ],
        if (isDesktop) ...[
          const PopupMenuDivider(),
          PopupMenuItem<VoidCallback>(
            enabled: !doc.busy,
            value: () => showDialog<void>(
              context: context,
              builder: (_) =>
                  doc.generic ? ForeignGpuSettings(doc: doc) : GpuPreviewDialog(document: doc),
            ),
            child: Text(doc.generic ? 'Plugin graphics…' : 'Preview graphics…'),
          ),
        ],
      ],
      child: Padding(
        padding: const EdgeInsets.all(10),
        child: floating || inRail
            ? Icon(Icons.more_horiz, size: 20, color: floating ? Colors.white : null)
            : Row(
                mainAxisSize: MainAxisSize.min,
                children: [const Text('View'), const Icon(Icons.arrow_drop_down)],
              ),
      ),
    );
  }

  // Show readable names while continuing to pass the exact keys to PreviewState.
  String _previewLabel(String key) {
    final name = key
        .replaceFirst(RegExp(r'^Local/\d+/'), '')
        .replaceFirst(RegExp(r'^native(?=[A-Z])'), '')
        .replaceAllMapped(RegExp(r'([a-z0-9])([A-Z])'), (m) => '${m[1]} ${m[2]}')
        .replaceAll(RegExp(r'[_-]+'), ' ')
        .trim();
    return name.isEmpty ? key : '${name[0].toUpperCase()}${name.substring(1)}';
  }

  static Json _declaredName(StudioDocument doc, Json node) {
    final id = node['previewParameter'];
    if (!doc.generic || id == null || node['hostName'] != null) return node;
    final row = doc.parameters.where((row) => row['index'] == id).firstOrNull;
    return row == null ? node : {...node, 'hostName': row['name']};
  }

  Widget _previewControls(StudioDocument doc) {
    final index = doc.previewParameter;
    final locals = doc.previewLocalGates;
    final overlays = doc.previewOverlays.keys;
    if (index == null && locals.isEmpty && overlays.isEmpty) {
      return const Padding(
        padding: EdgeInsets.all(12),
        child: Text('Tap a control to adjust its value.'),
      );
    }
    final control = index == null
        ? null
        : doc.nodes
              .where((node) => node['previewParameter'] == index && doc.preview.visible(node))
              .firstOrNull;
    final source = _declaredName(doc, control ?? <String, dynamic>{'previewParameter': index});
    final title = previewCaption(source, doc.preview, name: true, playing: true);
    return ConstrainedBox(
      constraints: const BoxConstraints(maxHeight: 144),
      child: SingleChildScrollView(
        padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 4),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            if (index != null)
              Row(
                children: [
                  Flexible(
                    child: Text(
                      title.isEmpty ? '#$index' : title,
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                    ),
                  ),
                  Expanded(
                    flex: 2,
                    child: Slider(
                      value: doc.preview.value(index),
                      onChanged: (v) => doc.setPreviewValue(index, v),
                    ),
                  ),
                  Flexible(
                    child: Text(
                      previewCaption(source, doc.preview, playing: true),
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                    ),
                  ),
                ],
              ),
            for (final local in locals.entries)
              SizedBox(
                height: 48,
                child: Row(
                  children: [
                    Flexible(
                      child: Text(
                        _previewLabel(local.key),
                        maxLines: 1,
                        overflow: TextOverflow.ellipsis,
                      ),
                    ),
                    const SizedBox(width: 8),
                    Expanded(
                      flex: 3,
                      child: ListView.separated(
                        scrollDirection: Axis.horizontal,
                        itemCount: local.value,
                        separatorBuilder: (_, _) => const SizedBox(width: 6),
                        itemBuilder: (_, step) {
                          return ChoiceChip(
                            label: Text('$step'),
                            selected: (doc.preview.locals[local.key] ?? 0) == step,
                            onSelected: (_) => doc.setPreviewLocal(local.key, step),
                          );
                        },
                      ),
                    ),
                  ],
                ),
              ),
            if (overlays.isNotEmpty)
              Wrap(
                spacing: 8,
                crossAxisAlignment: WrapCrossAlignment.center,
                children: [
                  const Text('Overlay'),
                  ChoiceChip(
                    label: const Text('None'),
                    selected: doc.preview.overlay == null,
                    onSelected: (_) => doc.setPreviewOverlay(null),
                  ),
                  for (final name in overlays)
                    ChoiceChip(
                      label: Text(_previewLabel(name)),
                      selected: doc.preview.overlay == name,
                      onSelected: (_) => doc.setPreviewOverlay(name),
                    ),
                ],
              ),
          ],
        ),
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final colours = Theme.of(context).colorScheme;
    final doc = widget.document;
    final projection = doc.projection;
    final phoneChrome = widget.phoneChrome;
    if (projection == null) {
      const placeholder = Center(child: Text('Open a skin to get started.'));
      return phoneChrome?.call(placeholder, null, null) ?? placeholder;
    }
    final art = (projection['rect'] as List).map((v) => (v as num).toDouble()).toList();
    final width = art[2].toDouble(), height = art[3].toDouble();
    if (width <= 0 || height <= 0) return const Center(child: Text('Invalid artboard.'));
    bool canPlace(CatalogueDrag drag) {
      final footprint = catalogueLabelSize(drag.item, doc.preview) ?? catalogueFootprint(drag.item);
      return editMode &&
          !doc.livePreview &&
          !doc.busy &&
          projection['editablePage'] == true &&
          identical(drag.projection, doc.projection) &&
          footprint.width <= width &&
          footprint.height <= height;
    }

    final root = projection['assetRoot'] as String;
    final background = (projection['background'] as Json?)?['unfocussed'] as Json?;
    final full = widget.compact || widget.focused || doc.livePreview;
    return ValueListenableBuilder<int>(
      valueListenable: doc.previewTick,
      builder: (context, _, __) {
        final setupOpen = doc.livePreview && _setupRoot != null && identical(_setupPage, projection);
        final visible = setupOpen ? _detailRows(doc, _setupRoot!) : doc.nodes.where(_visible).toList();
        return _buildBoard(
          context,
          doc,
          projection,
          art,
          root,
          background,
          full,
          setupOpen,
          visible,
          width,
          height,
          colours,
          canPlace,
          phoneChrome,
        );
      },
    );
  }

  Widget _buildBoard(
    BuildContext context,
    StudioDocument doc,
    Json projection,
    List<double> art,
    String root,
    Json? background,
    bool full,
    bool setupOpen,
    List<Json> visible,
    double width,
    double height,
    ColorScheme colours,
    bool Function(CatalogueDrag drag) canPlace,
    Widget Function(Widget board, Widget? modes, Widget? viewOptions)? phoneChrome,
  ) {
    final board = ColoredBox(
      color: full ? SkinCanvas.compactBackground : colours.surfaceContainer,
      child: Column(
        children: [
          if (!full) _header(doc, projection),
          Expanded(
            child: Stack(
              fit: StackFit.expand,
              children: [
                LayoutBuilder(
                  builder: (context, bounds) {
                    // Keep the entire MPC surface reachable even when its aspect ratio
                    // matches the window and there is no natural margin for the tools.
                    final sideGap = (bounds.maxWidth - bounds.maxHeight * width / height) / 2;
                    final topGap = (bounds.maxHeight - bounds.maxWidth * height / width) / 2;
                    final landscapePlay =
                        doc.livePreview &&
                        MediaQuery.orientationOf(context) == Orientation.landscape;
                    final crowded =
                        !landscapePlay &&
                        full &&
                        sideGap < (doc.livePreview ? 110 : 150) &&
                        topGap < 56;
                    return Padding(
                      padding: EdgeInsets.only(top: crowded && bounds.maxHeight > 120 ? 56 : 0),
                      child: LayoutBuilder(
                        builder: (context, constraints) {
                          final inset = full ? 0.0 : 32.0;
                          final scale = math.min(
                            math.max(1.0, constraints.maxWidth - inset) / width,
                            math.max(1.0, constraints.maxHeight - inset) / height,
                          );
                          return InteractiveViewer(
                            transformationController: transform,
                            minScale: 0.4,
                            maxScale: 5,
                            panEnabled: !editMode && !doc.livePreview,
                            scaleEnabled: !editMode && !doc.livePreview,
                            boundaryMargin: const EdgeInsets.all(300),
                            child: Center(
                              child: Container(
                                width: width * scale,
                                height: height * scale,
                                decoration: BoxDecoration(
                                  color: const Color(0xff151921),
                                  boxShadow: full
                                      ? null
                                      : [
                                          BoxShadow(color: colours.outlineVariant, spreadRadius: 4),
                                          const BoxShadow(
                                            color: Color(0x16192132),
                                            blurRadius: 18,
                                            offset: Offset(0, 5),
                                          ),
                                        ],
                                ),
                                child: Focus(
                                  focusNode: focus,
                                  onKeyEvent: keyEvent,
                                  child: DragTarget<CatalogueDrag>(
                                    onWillAcceptWithDetails: (details) => canPlace(details.data),
                                    onAcceptWithDetails: (details) {
                                      final point = boardPoint(details.offset, scale);
                                      final data = details.data;
                                      // The document or editing mode may have changed since the drag entered.
                                      if (point == null || !canPlace(data)) return;
                                      final footprint =
                                          catalogueLabelSize(data.item, doc.preview) ??
                                          catalogueFootprint(data.item);
                                      doc.insertCatalogue(
                                        data.item,
                                        at: Offset(
                                          point.dx.clamp(0.0, width - footprint.width).toDouble(),
                                          point.dy.clamp(0.0, height - footprint.height).toDouble(),
                                        ),
                                      );
                                    },
                                    builder: (context, candidates, rejected) => GestureDetector(
                                      behavior: HitTestBehavior.opaque,
                                      onLongPressStart: (details) =>
                                          _layerMenu(details.globalPosition, scale, visible),
                                      onSecondaryTapUp: (details) =>
                                          _layerMenu(details.globalPosition, scale, visible),
                                      child: Listener(
                                        key: boardKey,
                                        behavior: HitTestBehavior.opaque,
                                        onPointerDown: (event) => begin(event, scale, visible),
                                        onPointerMove: (event) => update(event, scale),
                                        onPointerUp: (event) => finish(event),
                                        onPointerCancel: (event) => finish(event, cancel: true),
                                        child: ClipRect(
                                          child: Stack(
                                            clipBehavior: Clip.hardEdge,
                                            children: [
                                              Positioned.fill(
                                                child: RepaintBoundary(
                                                  key: widget.reviewable ? reviewBoard(doc) : null,
                                                  child: Stack(
                                                    fit: StackFit.expand,
                                                    children: [
                                                      Positioned.fill(
                                                        child: ColoredBox(
                                                          color: previewColour(
                                                            doc,
                                                            background?['colour'],
                                                            const Color(0xff090d19),
                                                          ),
                                                          child: assetImage(
                                                            root,
                                                            background?['image'],
                                                          ),
                                                        ),
                                                      ),
                                                      for (final node in visible)
                                                        if (!draft.containsKey(
                                                          "root/${node['topIndex']}",
                                                        ))
                                                          _position(node, art, scale, root),
                                                      if (draft.isNotEmpty)
                                                        for (final node in visible)
                                                          if (draft.containsKey(
                                                            "root/${node['topIndex']}",
                                                          ))
                                                            _position(node, art, scale, root),
                                                      if (!setupOpen)
                                                        if (playDisplay(projection, doc.preview)
                                                            case final display?)
                                                          Positioned.fill(
                                                            child: IgnorePointer(
                                                              child: FittedBox(
                                                                fit: BoxFit.fill,
                                                                child: display,
                                                              ),
                                                            ),
                                                          ),
                                                      if (doc.livePreview &&
                                                          doc.preview.overlay != null)
                                                        for (final node
                                                            in (doc.previewOverlays[doc
                                                                        .preview
                                                                        .overlay] ??
                                                                    const <Json>[])
                                                                .where(doc.preview.visible))
                                                          _position(node, art, scale, root),
                                                      if (!setupOpen &&
                                                          (doc.showFixtures || doc.livePreview) &&
                                                          !doc.generic)
                                                        for (final view
                                                            in (projection['fixtureRegions']
                                                                        as List? ??
                                                                    [])
                                                                .cast<Json>())
                                                          _productGpu(view, scale, doc),
                                                      for (final view in doc.gpuViews.where(
                                                        (v) => v['screen'] == projection['name'],
                                                      ))
                                                        _foreignGpu(view, scale, doc),
                                                    ],
                                                  ),
                                                ),
                                              ),
                                              if (!doc.livePreview)
                                                for (final node in visible)
                                                  if (doc.selectedIds.contains(node['id']))
                                                    _selection(node, art, scale),
                                              if (doc.showPhoto &&
                                                  doc.hasDevicePhoto(projection['name'] as String))
                                                Positioned.fill(
                                                  child: IgnorePointer(
                                                    child: FutureBuilder<Uint8List?>(
                                                      future: doc.devicePhoto(
                                                        projection['name'] as String,
                                                      ),
                                                      builder: (context, snapshot) =>
                                                          snapshot.data == null
                                                          ? const SizedBox.shrink()
                                                          : Opacity(
                                                              opacity: doc.photoOpacity,
                                                              child: Image.memory(
                                                                snapshot.data!,
                                                                fit: BoxFit.fill,
                                                                gaplessPlayback: true,
                                                              ),
                                                            ),
                                                    ),
                                                  ),
                                                ),
                                              if (!doc.livePreview && !widget.focused)
                                                const Positioned.fill(
                                                  child: IgnorePointer(
                                                    child: DecoratedBox(
                                                      decoration: BoxDecoration(
                                                        border: Border.fromBorderSide(
                                                          BorderSide(color: Color(0x66ffffff)),
                                                        ),
                                                      ),
                                                    ),
                                                  ),
                                                ),
                                              if (swapDestination case final target?)
                                                _swapMarker(target, art, scale),
                                              if (candidates.isNotEmpty)
                                                Positioned.fill(
                                                  child: IgnorePointer(
                                                    child: DecoratedBox(
                                                      decoration: BoxDecoration(
                                                        border: Border.all(
                                                          color: Colors.greenAccent,
                                                          width: 2,
                                                        ),
                                                      ),
                                                    ),
                                                  ),
                                                ),
                                            ],
                                          ),
                                        ),
                                      ),
                                    ),
                                  ),
                                ),
                              ),
                            ),
                          );
                        },
                      ),
                    );
                  },
                ),
                if (full && phoneChrome == null)
                  Positioned(
                    right: 6,
                    top: 6,
                    child: Material(
                      color: const Color(0xb3192132),
                      borderRadius: BorderRadius.circular(10),
                      child: Row(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          if (!doc.livePreview) _mode(floating: true),
                          _viewMenu(doc, projection, floating: true),
                        ],
                      ),
                    ),
                  ),
                if (doc.livePreview && (setupOpen || doc.preview.overlay != null))
                  Positioned(
                    right: 56,
                    top: 6,
                    child: IconButton.filled(
                      onPressed: _closeDetail,
                      icon: const Icon(Icons.arrow_back),
                      tooltip: 'Back',
                    ),
                  ),
                if (doc.livePreview && previewControls)
                  Positioned(
                    left: 8,
                    right: 8,
                    bottom: 8,
                    child: Material(
                      borderRadius: BorderRadius.circular(12),
                      child: Row(
                        children: [
                          Expanded(child: _previewControls(doc)),
                          IconButton(
                            tooltip: 'Hide preview controls',
                            onPressed: () => setState(() => previewControls = false),
                            icon: const Icon(Icons.close),
                          ),
                        ],
                      ),
                    ),
                  ),
              ],
            ),
          ),
        ],
      ),
    );
    return phoneChrome?.call(
          board,
          _mode(inRail: true),
          _viewMenu(doc, projection, inRail: true),
        ) ??
        board;
  }

  Widget _header(StudioDocument doc, Json page) => Padding(
    padding: const EdgeInsets.fromLTRB(16, 10, 16, 0),
    child: Row(
      children: [
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(
                page['name'].toString(),
                maxLines: 1,
                overflow: TextOverflow.ellipsis,
                style: const TextStyle(fontSize: 20, fontWeight: FontWeight.w700),
              ),
            ],
          ),
        ),
        _mode(),
        _viewMenu(doc, page),
        if (widget.onFocus != null)
          OutlinedButton.icon(
            style: OutlinedButton.styleFrom(
              backgroundColor: Theme.of(context).colorScheme.surface,
              foregroundColor: Theme.of(context).colorScheme.onSurface,
              padding: const EdgeInsets.symmetric(horizontal: 12),
              side: BorderSide(color: Theme.of(context).colorScheme.outlineVariant),
              shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(8)),
            ),
            onPressed: widget.onFocus,
            icon: const Icon(Icons.fit_screen, size: 18),
            label: const Text('Focus'),
          ),
      ],
    ),
  );

  Widget _swapMarker(Json target, List<double> art, double scale) {
    final r = nodeRect(target, local: false).shift(Offset(-art[0], -art[1]));
    return Positioned(
      left: r.left * scale,
      top: r.top * scale,
      width: r.width * scale,
      height: r.height * scale,
      child: IgnorePointer(
        child: DecoratedBox(
          decoration: BoxDecoration(
            color: const Color(0x33456cfa),
            border: Border.all(color: const Color(0xff8bb7ff), width: 3),
          ),
          child: const Center(
            child: FittedBox(child: Icon(Icons.swap_horiz, color: Colors.white, size: 32)),
          ),
        ),
      ),
    );
  }

  static Color previewColour(
    StudioDocument doc,
    Object? value, [
    Color fallback = Colors.transparent,
  ]) {
    if (doc.previewPalette && value is String && value.length == 8) {
      final map = doc.palette['mapping'] as Json? ?? {};
      final replacement = map[value.substring(2).toLowerCase()];
      if (replacement is String) value = value.substring(0, 2) + replacement;
    }
    return skinColor(value, fallback);
  }

  static Widget filmstrip(
    StudioDocument doc,
    String root,
    Object? image,
    Object? frames,
    double height,
    double? normalized, {
    bool invert = false,
  }) {
    if (frames is! int || frames <= 0 || frames > 1024) return const SizedBox.shrink();
    final frame = normalized == null
        ? 0
        : ((invert ? 1 - normalized : normalized) * (frames - 1)).round();
    return ClipRect(
      child: OverflowBox(
        alignment: Alignment(0, frames == 1 ? -1.0 : -1 + 2 * frame / (frames - 1)),
        minHeight: height * frames,
        maxHeight: height * frames,
        child: assetImage(root, image),
      ),
    );
  }

  Widget _productGpu(Json view, double scale, StudioDocument doc) {
    final rect = (view['rect'] as List).cast<int>();
    return Positioned(
      key: ValueKey('fixture-${view['id']}'),
      left: rect[0] * scale,
      top: rect[1] * scale,
      width: rect[2] * scale,
      height: rect[3] * scale,
      child: ForeignGpuLayer(
        bridge: doc.bridge,
        request: {
          'source': doc.source,
          'revision': doc.inspection?['revision'],
          'view': view['id'],
          'kind': view['kind'],
          'width': rect[2].clamp(120, 1280),
          'height': rect[3].clamp(100, 800),
          'value': 0.5,
          'screen': doc.projection?['name'],
        },
      ),
    );
  }

  Widget _foreignGpu(Json view, double scale, StudioDocument doc) {
    final rect = gpuGesture?['id'] == view['id'] && gpuDraft != null ? gpuDraft! : nodeRect(view);
    final selected =
        editMode && !doc.livePreview && doc.selectedIds.isEmpty && selectedGpu == view['id'];
    final editable = editMode && !doc.livePreview && view['placement'] is Json;
    return Positioned(
      key: ValueKey('gpu-${view['id']}'),
      left: rect.left * scale,
      top: rect.top * scale,
      width: rect.width * scale,
      height: rect.height * scale,
      child: Stack(
        fit: StackFit.expand,
        children: [
          ForeignGpuLayer(
            bridge: doc.bridge,
            request: {
              'adapter': 'generic',
              'source': doc.source,
              'revision': doc.inspection?['revision'],
              'view': view['id'],
              'screen': view['screen'],
              'refresh': doc.gpuRefresh,
              'values': {
                for (final id in view['parameters'] as List)
                  id.toString(): doc.preview.value(id as int),
              },
              if (doc.gpuEndpoint.isNotEmpty) 'endpoint': doc.gpuEndpoint,
            },
          ),
          if (editable)
            IgnorePointer(
              child: DecoratedBox(
                decoration: BoxDecoration(
                  border: Border.all(color: selected ? Colors.lightBlueAccent : Colors.blueGrey),
                ),
              ),
            ),
          if (selected && view['placement']['resize'] == true)
            const Align(
              alignment: Alignment.bottomRight,
              child: IgnorePointer(
                child: ColoredBox(
                  color: Colors.lightBlueAccent,
                  child: SizedBox(width: 10, height: 10),
                ),
              ),
            ),
        ],
      ),
    );
  }

  Widget _position(Json node, List<double> art, double scale, String root) {
    final base = nodeRect(node, local: false);
    final owner = 'root/${node['topIndex']}';
    final edited = draft[owner], old = original[owner];
    final box = edited == null || old == null
        ? base
        : node['id'] == owner && node['type'] == 'Label'
        ? Rect.fromLTWH(edited.left + art[0], edited.top + art[1], edited.width, edited.height)
        : base.shift(edited.topLeft - old.topLeft);
    final rect = [box.left, box.top, box.width, box.height];
    if (rect[2] <= 0 || rect[3] <= 0) return const SizedBox.shrink();
    final content = face(widget.document, node, rect, scale, root);
    return Positioned(
      left: (rect[0] - art[0]) * scale,
      top: (rect[1] - art[1]) * scale,
      width: rect[2] * scale,
      height: rect[3] * scale,
      child: IgnorePointer(
        child: DecoratedBox(
          decoration: BoxDecoration(
            border: outlines ? Border.all(color: Colors.white24, width: 0.5) : null,
          ),
          child: ClipRect(child: content),
        ),
      ),
    );
  }

  /// What one projection node draws inside its own rectangle (`rect` in skin pixels). The board and the UI tab thumbnails share it;
  /// `sample` draws the resting look of a catalogue item (focus ring shown, mid value on the MPC's own widgets).
  static Widget face(
    StudioDocument doc,
    Json node,
    List<double> rect,
    double scale,
    String root, {
    bool sample = false,
  }) {
    final data = node['data'] as Json;
    final kind = node['type'] as String;
    final parameter = node['previewParameter'] as int?;
    final settings = sample
        ? null
        : doc.preview.settings[parameter] ?? (node['hostPreview'] as ParameterSettings?);
    final useDefault =
        !sample && (node['studioDefault'] == true || doc.preview.reading(parameter) != null);
    final active = doc.livePreview || settings != null || useDefault;
    final value = sample
        ? 0.6
        : doc.livePreview || useDefault
        ? doc.preview.value(parameter)
        : (settings?.normalized ?? 0.0);
    Widget content = const SizedBox.shrink();
    if (node['preview'] == 'group') {
      final bg =
          (node['definitionBackground'] as Json?)?[doc.livePreview && doc.preview.showFocus
                  ? 'focussed'
                  : 'unfocussed']
              as Json?;
      content = ColoredBox(
        color: previewColour(doc, bg?['colour']),
        child: assetImage(root, bg?['image']),
      );
    } else if (kind == 'Image') {
      content = ColoredBox(
        color: previewColour(doc, data['colour']),
        child: data['imageType'] == 'FilmStrip'
            ? filmstrip(
                doc,
                root,
                data['image'],
                data['numFrames'],
                rect[3] * scale,
                active ? value : null,
              )
            : assetImage(root, data['image']),
      );
    } else if (kind == 'Label') {
      final label = LabelLayout(
        !sample && data['type'] == 'Name' ? _declaredName(doc, node) : node,
        doc.preview,
        playing: doc.livePreview,
        sample: sample,
      );
      final colour = (data['textStyle'] as Json?)?['colour'];
      final text = Text(
        label.text,
        textScaler: TextScaler.noScaling,
        maxLines: 1,
        softWrap: false,
        overflow: TextOverflow.clip,
        style: label.textStyle.copyWith(
          fontSize: label.textStyle.fontSize! * scale,
          color: previewColour(doc, colour, Colors.white),
        ),
      );
      // Imported captions can be wider in the local fallback font. Keep the
      // complete line inside the original frame without changing the layout.
      content = FittedBox(fit: BoxFit.scaleDown, alignment: label.alignment, child: text);
    } else if (kind == 'Button' &&
        (data['offImage'] ?? '') == '' &&
        (data['onImage'] ?? '') == '') {
      // SDK 6.4: a button without pictures is drawn as an outlined box with its entry name in it.
      final lit = active && PreviewState.buttonLit(value, data);
      content = DecoratedBox(
        decoration: BoxDecoration(
          color: lit ? const Color(0xffd31145) : null,
          border: Border.all(color: const Color(0xff6a6a6c), width: math.max(1, scale)),
        ),
        child: Center(
          child: Text(
            node['name']?.toString() ?? 'Button',
            maxLines: 1,
            overflow: TextOverflow.clip,
            style: TextStyle(fontSize: math.max(5.0, 18 * scale), color: Colors.white),
          ),
        ),
      );
    } else if (const [
          'Knob',
          'HaloDisplay',
          'Separator',
          'ComboBox',
          'Envelope',
          'Plotter',
          'XYPad',
          'Path',
        ].contains(kind) &&
        !(kind == 'Knob' && const ['FilmStrip', 'RotatingImage'].contains(data['knobType']))) {
      // The MPC draws these itself (SDK 6.2, 6.7, 6.8, 6.13, 6.14, 6.16, 6.17, 6.19); the board shows their shape and colours, not the firmware's exact pixels.
      final style = data['textStyle'] as Json?;
      final caption =
          kind == 'Knob' && data['knobType'] == 'GenericLegacy' ||
              kind == 'ComboBox' ||
              data['knobType'] == 'ValueSlider'
          ? previewCaption(node, doc.preview, playing: doc.livePreview, sample: sample)
          : null;
      content = CustomPaint(
        painter: HostWidgetPainter(
          kind,
          data,
          value,
          scale,
          caption,
          previewColour(doc, style?['colour'], Colors.white),
          ((style?['font'] as Json?)?['height'] as num? ?? 22).toDouble(),
          (k, [fallback = Colors.transparent]) => previewColour(doc, data[k], fallback),
        ),
      );
    } else if (kind == 'Button') {
      content = assetImage(
        root,
        active && PreviewState.buttonLit(value, data)
            ? (data['onImage'] ?? data['offImage'])
            : data['offImage'],
      );
    } else if (kind == 'Knob' && data['knobType'] == 'FilmStrip') {
      content = filmstrip(
        doc,
        root,
        data['filmStrip'],
        data['numFrames'],
        rect[3] * scale,
        active ? value : null,
        invert: data['invert'] == true,
      );
    } else if (kind == 'Slider' && data['sliderType'] == 'TrackAndThumb') {
      final vertical = data['direction'] == 'Vertical';
      final side = math.min(rect[2], rect[3]) * scale;
      final revealed = data['revealedImage'];
      final span = doc.preview.reveal(data['revealType']?.toString(), value);
      content = Stack(
        fit: StackFit.expand,
        children: [
          if (revealed is String && revealed.isNotEmpty)
            ClipRect(
              clipper: SpanClip(span.$1, span.$2, vertical),
              child: assetImage(root, revealed),
            ),
          Align(
            alignment: vertical ? Alignment(0, 1 - 2 * value) : Alignment(2 * value - 1, 0),
            child: SizedBox(width: side, height: side, child: assetImage(root, data['thumbImage'])),
          ),
        ],
      );
    } else if (kind == 'Slider' &&
        (data['sliderType'] == 'ColourBar' ||
            data['sliderType'] == 'GenericLegacy' ||
            data['sliderType'] == null)) {
      // SDK 6.1: ColourBar fills from the minimum end (or the centre when bipolar); GenericLegacy is the host's horizontal bar.
      final vertical = data['direction'] == 'Vertical';
      final span = doc.preview.reveal(data['isBipolar'] == true ? 'Bipolar' : null, value);
      content = DecoratedBox(
        decoration: BoxDecoration(
          color: previewColour(doc, data['backgroundColour'], const Color(0xff2a2a2a)),
          border: Border.all(
            color: previewColour(doc, data['outlineColour'], const Color(0xff6a6a6c)),
          ),
        ),
        child: ClipRect(
          clipper: SpanClip(span.$1, span.$2, vertical),
          child: ColoredBox(
            color: previewColour(doc, data['valueColour'], const Color(0xffd31145)),
          ),
        ),
      );
    } else if (kind == 'Indicator') {
      final count = (data['numIndicatorsInGroup'] as num?)?.toInt() ?? 1;
      final on =
          active &&
          parameter != null &&
          count > 1 &&
          (value * (count - 1)).round() == ((data['indicatorId'] as num?)?.toInt() ?? 0);
      content = assetImage(root, on ? data['onImage'] : data['offImage']);
    } else if (kind == 'Focus' && (sample || (doc.livePreview && doc.preview.showFocus))) {
      final inset = ((data['backgroundInset'] as num?) ?? 0).toDouble() * scale;
      final thickness = ((data['outlineThickness'] as num?) ?? 1).toDouble() * scale;
      content = Padding(
        padding: EdgeInsets.all(inset),
        child: DecoratedBox(
          decoration: BoxDecoration(
            color: previewColour(doc, data['backgroundColour']),
            border: Border.all(color: previewColour(doc, data['outlineColour']), width: thickness),
          ),
        ),
      );
    } else if (kind == 'Meter') {
      final peak = doc.preview.value(node['previewMeterPeak'] as int?);
      final rms = doc.preview.value(node['previewMeterRms'] as int?);
      final direction = data['direction']?.toString() ?? 'Up';
      content = Stack(
        fit: StackFit.expand,
        children: [
          assetImage(root, data['inactiveImage']),
          ClipRect(clipper: MeterClip(peak, direction), child: assetImage(root, data['peakImage'])),
          ClipRect(clipper: MeterClip(rms, direction), child: assetImage(root, data['rmsImage'])),
        ],
      );
    } else if (kind == 'Knob') {
      content = Stack(
        fit: StackFit.expand,
        children: [
          assetImage(root, data['backgroundImage']),
          Transform.rotate(
            angle: active ? (value - 0.5) * math.pi * 1.5 : 0,
            child: assetImage(root, data['foregroundImage']),
          ),
        ],
      );
    } else if (kind != 'Focus') {
      content = DecoratedBox(
        decoration: BoxDecoration(border: Border.all(color: Colors.blueGrey)),
        child: Center(
          child: Text(
            kind,
            overflow: TextOverflow.clip,
            style: TextStyle(fontSize: 10 * scale),
          ),
        ),
      );
    }
    return content;
  }

  Widget _selection(Json node, List<double> art, double scale) {
    final edited = draft[node['id']];
    final base = nodeRect(node, local: false).shift(Offset(-art[0], -art[1]));
    final bounds = edited ?? base;
    final r = Rect.fromLTWH(
      bounds.left * scale,
      bounds.top * scale,
      bounds.width * scale,
      bounds.height * scale,
    );
    final doc = widget.document;
    final slots = doc.qLinkSlotsFor(node);
    final colours = Theme.of(context).colorScheme;
    final label = node['type'] == 'Label';
    final editable = node['editable'] == true && !_locked(node['id'] as String);
    final handle =
        editMode && editable && widget.document.selectedIds.length == 1 && swapDestination == null;
    // Keep the frame and resize grip out of the text's content area.
    return Positioned.fromRect(
      rect: r,
      child: IgnorePointer(
        child: Stack(
          fit: StackFit.expand,
          clipBehavior: Clip.none,
          children: [
            DecoratedBox(
              decoration: BoxDecoration(
                border: Border.all(
                  color: slots.isNotEmpty
                      ? colours.primary
                      : editable
                      ? Colors.lightBlueAccent
                      : Colors.orangeAccent,
                  width: 2,
                  strokeAlign: label ? BorderSide.strokeAlignOutside : BorderSide.strokeAlignInside,
                ),
              ),
            ),
            if (slots.isNotEmpty)
              Positioned(
                top: 0,
                right: 0,
                child: DecoratedBox(
                  decoration: BoxDecoration(
                    color: colours.primary,
                    borderRadius: BorderRadius.circular(4),
                  ),
                  child: Padding(
                    padding: const EdgeInsets.symmetric(horizontal: 4, vertical: 1),
                    child: Text(
                      slots.map((slot) => 'Q$slot').join(' · '),
                      style: TextStyle(
                        color: colours.onPrimary,
                        fontSize: 10,
                        fontWeight: FontWeight.w700,
                      ),
                    ),
                  ),
                ),
              ),
            if (handle)
              Positioned(
                right: label ? -5 : 0,
                bottom: label ? -5 : 0,
                width: 9,
                height: 9,
                child: const ColoredBox(color: Colors.lightBlueAccent),
              ),
          ],
        ),
      ),
    );
  }
}

class MeterClip extends CustomClipper<Rect> {
  const MeterClip(this.value, this.direction);
  final double value;
  final String direction;
  @override
  Rect getClip(Size size) {
    final fraction = value.clamp(0.0, 1.0).toDouble();
    return switch (direction) {
      'Down' => Rect.fromLTWH(0, 0, size.width, size.height * fraction),
      'Right' => Rect.fromLTWH(0, 0, size.width * fraction, size.height),
      'Left' => Rect.fromLTWH(size.width * (1 - fraction), 0, size.width * fraction, size.height),
      'UpDown' => Rect.fromLTWH(
        0,
        size.height * (1 - fraction) / 2,
        size.width,
        size.height * fraction,
      ),
      'LeftRight' => Rect.fromLTWH(
        size.width * (1 - fraction) / 2,
        0,
        size.width * fraction,
        size.height,
      ),
      _ => Rect.fromLTWH(0, size.height * (1 - fraction), size.width, size.height * fraction),
    };
  }

  @override
  bool shouldReclip(MeterClip oldClipper) =>
      value != oldClipper.value || direction != oldClipper.direction;
}

/// Clips to the [from, to] fraction of a slider track (vertical tracks grow upward).
class SpanClip extends CustomClipper<Rect> {
  const SpanClip(this.from, this.to, this.vertical);
  final double from, to;
  final bool vertical;
  @override
  Rect getClip(Size size) {
    final a = from.clamp(0.0, 1.0).toDouble(), b = to.clamp(0.0, 1.0).toDouble();
    return vertical
        ? Rect.fromLTRB(0, size.height * (1 - b), size.width, size.height * (1 - a))
        : Rect.fromLTRB(size.width * a, 0, size.width * b, size.height);
  }

  @override
  bool shouldReclip(SpanClip old) => old.from != from || old.to != to || old.vertical != vertical;
}

Color canvasPreviewColour(StudioDocument doc, Object? value, Color fallback) =>
    _SkinCanvasState.previewColour(doc, value, fallback);

/// Use sample values for catalogue entries and the resting state for saved project previews.
Widget nodeFace(
  StudioDocument doc,
  Json node,
  List<double> rect,
  double scale,
  String root, {
  bool sample = true,
}) => _SkinCanvasState.face(doc, node, rect, scale, root, sample: sample);

/// The widgets the MPC draws without artwork (SDK ui-reference 6.2 generic knob, 6.7, 6.8, 6.13, 6.14, 6.16, 6.17, 6.19):
/// their documented shape and colour keys, at the given normalized value.
class HostWidgetPainter extends CustomPainter {
  HostWidgetPainter(
    this.kind,
    this.data,
    this.value,
    this.scale,
    this.caption,
    this.textColour,
    this.textHeight,
    this.colour,
  );
  final String kind;
  final Json data;
  final double value, scale, textHeight;
  final String? caption;
  final Color textColour;
  final Color Function(String key, [Color fallback]) colour;
  static const red = Color(0xffd31145), grey = Color(0xff6a6a6c), dark = Color(0xff2a2a2a);

  void _text(
    Canvas canvas,
    String text,
    Rect box, {
    double? height,
    Color? color,
    Alignment align = Alignment.center,
  }) {
    final font = data['textStyle']?['font'] as Json?;
    final em = height ?? (font == null ? textHeight : textHeight / fontHeightPerEm);
    final painter = TextPainter(
      text: TextSpan(
        text: text,
        style: TextStyle(
          fontSize: math.max(5.0, em * scale),
          color: color ?? textColour,
          fontFamily: font?['name'] as String?,
          fontWeight: font?['style'] == 'Bold' ? FontWeight.bold : FontWeight.normal,
        ),
      ),
      textDirection: TextDirection.ltr,
      maxLines: 1,
    )..layout();
    final fit = applyBoxFit(BoxFit.scaleDown, painter.size, box.size).destination;
    if (!fit.isEmpty) {
      final origin = align.inscribe(fit, box).topLeft;
      canvas.save();
      canvas.translate(origin.dx, origin.dy);
      canvas.scale(fit.width / painter.width);
      painter.paint(canvas, Offset.zero);
      canvas.restore();
    }
    painter.dispose();
  }

  void _arc(Canvas canvas, Rect box, double from, double to, Color color, double width) {
    // Angles are fractions of a turn relative to the top (SDK 6.17 arcMin/arcMax).
    canvas.drawArc(
      box,
      (from - 0.25) * 2 * math.pi,
      (to - from) * 2 * math.pi,
      false,
      Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = width
        ..strokeCap = StrokeCap.round
        ..color = color,
    );
  }

  @override
  void paint(Canvas canvas, Size size) {
    final all = Offset.zero & size;
    final line = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = math.max(1, 2 * scale);
    switch (kind) {
      case 'Knob' when data['knobType'] == 'ValueSlider':
        _text(canvas, caption ?? '', all);
      case 'Knob':
        final labelled = data['knobType'] == 'GenericLegacy';
        final area = labelled ? Rect.fromLTWH(0, 0, size.width, size.height * 0.78) : all;
        final side = math.min(area.width, area.height) * 0.8;
        final ring = Rect.fromCenter(center: area.center, width: side, height: side);
        final width = math.max(2.0, side * 0.09);
        _arc(canvas, ring, -0.375, 0.375, dark, width);
        final at = -0.375 + 0.75 * value;
        if (data['polarity'] == 'BiPolar') {
          _arc(canvas, ring, math.min(0, at), math.max(0, at), red, width);
        } else {
          _arc(canvas, ring, -0.375, at, red, width);
        }
        final angle = (at - 0.25) * 2 * math.pi;
        canvas.drawLine(
          ring.center,
          ring.center + Offset(math.cos(angle), math.sin(angle)) * side * 0.36,
          line
            ..color = Colors.white
            ..strokeWidth = math.max(1, side * 0.05),
        );
        if (labelled) {
          _text(
            canvas,
            caption ?? '',
            Rect.fromLTWH(0, size.height * 0.78, size.width, size.height * 0.22),
            height: 20,
            color: Colors.white,
          );
        }
      case 'HaloDisplay':
        final width = ((data['lineWidth'] as num?) ?? 5).toDouble() * scale;
        final on = value >= 1 ? colour('clipColour', red) : colour('lineColour', red);
        if (data['style'] == 'Circular') {
          final lo = ((data['arcMin'] as num?) ?? -0.67).toDouble() / 2,
              hi = ((data['arcMax'] as num?) ?? 0.67).toDouble() / 2;
          _arc(canvas, all.deflate(width), lo, lo + (hi - lo) * value, on, width);
        } else if (data['style'] == 'Vertical') {
          canvas.drawRect(
            Rect.fromLTRB(0, size.height * (1 - value), size.width, size.height),
            Paint()..color = on,
          );
        } else {
          canvas.drawRect(
            Rect.fromLTWH(0, 0, size.width * value, size.height),
            Paint()..color = on,
          );
        }
      case 'Separator':
        canvas.drawRect(all, Paint()..color = colour('colour', grey));
      case 'ComboBox':
        final justification = data['textStyle']?['justification']?.toString().toLowerCase() ?? '';
        final align = justification.contains('left')
            ? Alignment.centerLeft
            : justification.contains('right')
            ? Alignment.centerRight
            : Alignment.center;
        final inset = math.min(8 * scale, size.width / 8);
        _text(
          canvas,
          caption ?? '',
          Rect.fromLTWH(
            inset,
            0,
            math.max(1.0, size.width - size.height * .8 - inset),
            size.height,
          ),
          align: align,
        );
        final c = Offset(size.width - size.height / 2, size.height / 2), r = size.height * 0.16;
        canvas.drawPath(
          Path()
            ..moveTo(c.dx - r, c.dy - r / 2)
            ..lineTo(c.dx + r, c.dy - r / 2)
            ..lineTo(c.dx, c.dy + r)
            ..close(),
          Paint()..color = textColour,
        );
      case 'Envelope':
        canvas.drawRect(all, Paint()..color = colour('backgroundColour', const Color(0xff1e1d1e)));
        final header = data['envelopeStyle'] == 'WithHeader'
            ? math.min(size.height * 0.2, 36 * scale)
            : 0.0;
        if (header > 0) {
          _text(
            canvas,
            data['envelopeName']?.toString() ?? '',
            Rect.fromLTWH(8 * scale, 0, size.width, header),
            height: 20,
            color: Colors.white,
            align: Alignment.centerLeft,
          );
        }
        final plot = Rect.fromLTRB(
          10 * scale,
          header + 10 * scale,
          size.width - 10 * scale,
          size.height - 10 * scale,
        );
        final scaleLine = Paint()
          ..color = colour('scaleColour', const Color(0xff3a3a3a))
          ..strokeWidth = 1;
        for (var i = 0; i <= 4; i++) {
          canvas.drawLine(
            Offset(plot.left + plot.width * i / 4, plot.top),
            Offset(plot.left + plot.width * i / 4, plot.bottom),
            scaleLine,
          );
        }
        // A resting ADSR shape: the stage values come from four parameters the board does not simulate together.
        final points = [
          plot.bottomLeft,
          Offset(plot.left + plot.width * 0.18, plot.top),
          Offset(plot.left + plot.width * 0.42, plot.top + plot.height * 0.4),
          Offset(plot.left + plot.width * 0.72, plot.top + plot.height * 0.4),
          plot.bottomRight,
        ];
        final curve = Path()..moveTo(points.first.dx, points.first.dy);
        for (final p in points.skip(1)) {
          curve.lineTo(p.dx, p.dy);
        }
        canvas.drawPath(
          Path.from(curve)..close(),
          Paint()..color = colour('fillColour', const Color(0x40d31145)),
        );
        canvas.drawPath(
          curve,
          line
            ..color = colour('lineColour', red)
            ..strokeWidth = ((data['lineWidth'] as num?) ?? 3).toDouble() * scale,
        );
        final hw = ((data['handleWidth'] as num?) ?? 15).toDouble() * scale / 2;
        for (final p in points.sublist(1, 4)) {
          canvas.drawCircle(
            p,
            hw,
            Paint()..color = colour('handleFillColour', const Color(0xff1e1d1e)),
          );
          canvas.drawCircle(
            p,
            hw,
            line
              ..color = colour('handleLineColour', Colors.white)
              ..strokeWidth = ((data['handleLineWidth'] as num?) ?? 2).toDouble() * scale,
          );
        }
      case 'Plotter':
        canvas.drawRect(all, Paint()..color = colour('backgroundColour', const Color(0xff1e1d1e)));
        final trace = Path();
        for (var i = 0; i <= 48; i++) {
          final y =
              size.height * (0.5 - 0.35 * math.sin(i / 48 * 2 * math.pi) * (0.4 + 0.6 * value));
          i == 0 ? trace.moveTo(0, y) : trace.lineTo(size.width * i / 48, y);
        }
        canvas.drawPath(
          Path.from(trace)
            ..lineTo(size.width, size.height)
            ..lineTo(0, size.height)
            ..close(),
          Paint()..color = colour('fillColourStart', const Color(0x40d31145)),
        );
        canvas.drawPath(
          trace,
          line
            ..color = colour('lineColourStart', red)
            ..strokeWidth = ((data['lineWidth'] as num?) ?? 2).toDouble() * scale,
        );
      case 'XYPad':
        canvas.drawRect(all.deflate(0.5), line..color = grey);
        final puck = Offset(size.width * value, size.height * (1 - value));
        canvas.drawLine(Offset(puck.dx, 0), Offset(puck.dx, size.height), Paint()..color = dark);
        canvas.drawLine(Offset(0, puck.dy), Offset(size.width, puck.dy), Paint()..color = dark);
        canvas.drawCircle(puck, math.max(3, 12 * scale), Paint()..color = red);
      case 'Path':
        final tokens = (data['path']?.toString() ?? '').trim().split(RegExp(r'\s+'));
        final path = Path();
        double n(int i) => (i < tokens.length ? double.tryParse(tokens[i]) : null) ?? 0;
        for (var i = 0; i < tokens.length;) {
          switch (tokens[i]) {
            case 'm':
              path.moveTo(n(i + 1) * scale, n(i + 2) * scale);
              i += 3;
            case 'l':
              path.lineTo(n(i + 1) * scale, n(i + 2) * scale);
              i += 3;
            case 'q':
              path.quadraticBezierTo(
                n(i + 1) * scale,
                n(i + 2) * scale,
                n(i + 3) * scale,
                n(i + 4) * scale,
              );
              i += 5;
            case 'c':
              path.cubicTo(
                n(i + 1) * scale,
                n(i + 2) * scale,
                n(i + 3) * scale,
                n(i + 4) * scale,
                n(i + 5) * scale,
                n(i + 6) * scale,
              );
              i += 7;
            case 'z':
              path.close();
              i += 1;
            default:
              i += 1;
          }
        }
        if (data['drawPath'] != false) {
          canvas.drawPath(
            path,
            line
              ..color = colour(
                'colour',
                grey,
              ).withValues(alpha: ((data['opacity'] as num?) ?? 1).toDouble().clamp(0.0, 1.0)),
          );
        }
    }
  }

  @override
  bool shouldRepaint(HostWidgetPainter old) =>
      old.kind != kind ||
      old.data != data ||
      old.value != value ||
      old.scale != scale ||
      old.caption != caption;
}
