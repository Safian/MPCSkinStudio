// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
part of '../canvas.dart';

extension _SkinCanvasGestures on _SkinCanvasState {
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
    _activeGuides = const [];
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
        final normalized = result / (options.length - 1);
        doc.setPreviewValue(param, normalized);
        _liveControl.sendDiscreteValue(doc, param, normalized);
      }
    } finally {
      _editing = false;
    }
  }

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
    _update(() {
      _setupPage = doc.projection;
      _setupRoot = native['id'] as String;
      _lastControl = null;
    });
  }

  void _closeDetail() {
    widget.document.setPreviewOverlay(null);
    _update(() {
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
          _update(() => previewControls = true);
        }
      } else if (id != null && rows.any((n) => n['type'] == 'KnobOverlay')) {
        doc.selectPreviewParameter(id);
        _update(() => previewControls = true);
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
        doc.selectPreviewParameter(param, toggle: true, button: node['data'] as Json?);
        _liveControl.sendTap(doc, node, normalizedValue: doc.preview.value(param));
        return;
      }
      if (node['type'] == 'ComboBox') _chooseValue(doc, node, param, event.position);
      doc.selectPreviewParameter(param, button: node['data'] as Json?);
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
    _update(clearGesture);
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
    if (((!editMode || _spacePanning) && !doc.livePreview) ||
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
        _update(() => selectedGpu = hit!['id'] as String);
        if (resizing || hit['placement']['move'] == true) {
          pointer = event.pointer;
          gestureProjection = doc.projection;
          gpuGesture = hit;
        }
        return;
      }
      if (selectedGpu != null) _update(() => selectedGpu = null);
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
      _update(clearGesture);
      return;
    }
    final displacement = event.position - press!;
    if (!moved && displacement.distance < (event.kind == PointerDeviceKind.touch ? 4 : 1)) return;
    moved = true;
    final parameter = playing;
    if (parameter != null) {
      final nextValue = (initialValue - displacement.dy * .0085).clamp(0.0, 1.0).toDouble();
      widget.document.setPreviewValue(parameter, nextValue);
      _liveControl.sendValue(widget.document, parameter, nextValue);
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
      _update(() => gpuDraft = gpuDragRect(gpuGesture!, delta, resize: resizing));
      return;
    }
    if (delta.distance < 1 && draft.isEmpty) return;
    _update(() {
      if (resizing) {
        draft = {original.keys.single: resizeRect(original.values.single, delta)};
        _activeGuides = const [];
        swapDestination = null;
        return;
      }
      final doc = widget.document;
      final page = doc.projection;
      final proposed = moveRects(original, delta);
      if (page != null && page['rect'] is List) {
        final art = (page['rect'] as List).map((v) => (v as num).toDouble()).toList();
        final artboard = Rect.fromLTWH(0, 0, art[2], art[3]);
        final origin = Offset(art[0], art[1]);
        final selectedKeys = <String>{...doc.selectedIds, ...original.keys};
        final peerRects = <Rect>[
          for (final node in doc.nodes.where(_visible))
            if (!selectedKeys.contains(node['id']) &&
                !selectedKeys.contains("root/${node['topIndex']}"))
              nodeRect(node, local: false).shift(-origin),
        ].where((r) => !r.isEmpty).toList();
        final result = computeSmartGuides(
          proposed: proposed,
          peerRects: peerRects,
          artboard: artboard,
          snapEnabled: smartGuidesEnabled && !HardwareKeyboard.instance.isAltPressed,
        );
        draft = result.snapped;
        _activeGuides = result.guides;
      } else {
        draft = proposed;
        _activeGuides = const [];
      }
      swapDestination = _targetForDraft();
    });
  }

  bool _visible(Json node) {
    final doc = widget.document;
    if (!doc.livePreview && !showAllLayers && doc.isMenuOverlayNode(node)) {
      return false;
    }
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
          _update(clearGesture);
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
    _update(clearGesture);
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

  bool _editableTextFocused() {
    final field = FocusManager.instance.primaryFocus?.context;
    return field?.widget is EditableText ||
        field?.findAncestorWidgetOfExactType<EditableText>() != null;
  }

  KeyEventResult keyEvent(FocusNode _, KeyEvent event) {
    final doc = widget.document;
    if (event.logicalKey == LogicalKeyboardKey.space) {
      if (event is KeyUpEvent) {
        if (_spacePanning) {
          _update(() => _spacePanning = false);
          return KeyEventResult.handled;
        }
        return KeyEventResult.ignored;
      }
      if (!doc.livePreview && !doc.busy && !_editableTextFocused()) {
        if (event is KeyDownEvent) {
          if (!_spacePanning) _update(() => _spacePanning = true);
          return KeyEventResult.handled;
        }
        if (event is KeyRepeatEvent && _spacePanning) {
          return KeyEventResult.handled;
        }
      }
      return KeyEventResult.ignored;
    }

    if (event is! KeyDownEvent || doc.busy) return KeyEventResult.ignored;
    if (doc.livePreview) {
      if (event.logicalKey == LogicalKeyboardKey.escape &&
          (_setupRoot != null || doc.preview.overlay != null || previewControls)) {
        if (previewControls) {
          _update(() => previewControls = false);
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

    if (_editableTextFocused()) return KeyEventResult.ignored;

    final keyboard = HardwareKeyboard.instance;
    final primary = keyboard.isMetaPressed || keyboard.isControlPressed;
    final shift = keyboard.isShiftPressed;
    final alt = keyboard.isAltPressed;

    if (primary && !alt) {
      if (!shift &&
          (event.logicalKey == LogicalKeyboardKey.digit0 ||
              event.logicalKey == LogicalKeyboardKey.numpad0)) {
        _resetZoom();
        return KeyEventResult.handled;
      }
      if (event.logicalKey == LogicalKeyboardKey.equal ||
          event.logicalKey == LogicalKeyboardKey.add ||
          event.logicalKey == LogicalKeyboardKey.numpadAdd) {
        _zoomBy(1.25);
        return KeyEventResult.handled;
      }
      if (!shift &&
          (event.logicalKey == LogicalKeyboardKey.minus ||
              event.logicalKey == LogicalKeyboardKey.numpadSubtract)) {
        _zoomBy(0.8);
        return KeyEventResult.handled;
      }
      if (event.logicalKey == LogicalKeyboardKey.keyZ) {
        if (shift) {
          if (doc.canRedo) unawaited(doc.redo());
        } else {
          if (doc.canUndo) unawaited(doc.undo());
        }
        return KeyEventResult.handled;
      }
      if (!shift && event.logicalKey == LogicalKeyboardKey.keyY) {
        if (doc.canRedo) unawaited(doc.redo());
        return KeyEventResult.handled;
      }
    }

    if (editMode && pointer == null) {
      if (primary && !shift && !alt && event.logicalKey == LogicalKeyboardKey.keyD) {
        if (doc.allSelectedEditable && doc.selectedIds.isNotEmpty) {
          unawaited(doc.duplicateSelected());
          return KeyEventResult.handled;
        }
      }
      if (primary && !shift && !alt && event.logicalKey == LogicalKeyboardKey.keyG) {
        if (!doc.generic && doc.selectedIds.length > 1 && doc.allSelectedEditable) {
          unawaited(doc.groupSelected());
          return KeyEventResult.handled;
        }
      }
      if (!primary &&
          !alt &&
          (event.logicalKey == LogicalKeyboardKey.delete ||
              event.logicalKey == LogicalKeyboardKey.backspace)) {
        if (doc.allSelectedEditable &&
            doc.selectedIds.isNotEmpty &&
            !doc.selectedIds.any(_locked)) {
          unawaited(doc.removeSelected());
          return KeyEventResult.handled;
        }
      }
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
      _update(clearGesture);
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
}
