// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

part of 'document.dart';

/// Selection, geometry, layer, component, Q-Link, palette, kit, and edit application for [StudioDocument].
extension DocumentEdits on StudioDocument {
  void selectNode(String? id, {bool toggle = false, int? qLinkSlot}) {
    if (busy) return;
    selectedQLinkSlot = qLinkSlot;
    if (!toggle) selectedIds.clear();
    if (id != null) {
      if (toggle && selectedIds.contains(id)) {
        selectedIds.remove(id);
      } else {
        selectedIds.add(id);
      }
    }
    selectedId = id != null && selectedIds.contains(id)
        ? id
        : (selectedIds.isEmpty ? null : selectedIds.last);
    _notify();
  }

  Future<void> editBounds(List<int> rect) async {
    final node = selected;
    if (node != null && node['editable'] != true && node['definitionEditable'] == true) {
      await _apply([
        {
          'op': 'setDefinitionBounds',
          'definition': node['definitionOwner'],
          'index': node['definitionIndex'],
          'rect': rect,
        },
      ]);
      return;
    }
    if (node == null || node['editable'] != true) {
      reportError(const BridgeException('This instance is read-only.'));
      return;
    }
    await _apply([
      {'op': 'setBounds', 'index': node['topIndex'], 'rect': rect},
    ]);
  }

  Future<void> editBackgroundColour(String colour) async {
    if (generic) {
      await _apply([
        {'op': 'setBackgroundColour', 'colour': colour},
      ]);
    }
  }

  Future<void> editGeometry(Map<String, Rect> rects) async {
    if (rects.isEmpty || busy) return;
    final editable = {
      for (final node in nodes)
        if (node['editable'] == true) node['id']: node,
    };
    if (rects.keys.any((id) => !editable.containsKey(id))) {
      reportError(const BridgeException('Selection contains a read-only instance.'));
      return;
    }
    await _apply([
      for (final entry in rects.entries)
        {
          'op': 'setBounds',
          'index': editable[entry.key]!['topIndex'],
          'rect': integerRect(entry.value),
        },
    ]);
  }

  Json? swapTarget(Json source, Rect proposed) => _Placement(this).target(source, proposed);
  List<Json> get placementPeers => _Placement(this).peers;
  bool get canSwapContainers => _Placement(this).containers != null;

  Future<void> swapControls(Json first, Json second) async {
    final moves = _Placement(this).swap(first, second);
    if (moves != null) await editGeometry(moves);
  }

  Future<void> swapContainers() async {
    final moves = _Placement(this).containers;
    if (moves != null) await editGeometry(moves);
  }

  Future<void> align(AlignEdge edge) =>
      allSelectedEditable ? editGeometry(alignRects(editableSelection, edge)) : Future.value();
  Future<void> distribute({required bool horizontal}) => allSelectedEditable
      ? editGeometry(distributeRects(editableSelection, horizontal: horizontal))
      : Future.value();

  bool get canPasteLayer =>
      _layerClipboard != null && !busy && !livePreview && projection?['editablePage'] == true;

  bool get acceptsLayerPasteShortcut =>
      canPasteLayer || (_pendingLayerCopy != null && !livePreview);

  bool canChangeLayer(Json? node) =>
      !busy &&
      !livePreview &&
      node != null &&
      node['editable'] == true &&
      node['id'] == 'root/${node['topIndex']}' &&
      !lockedLayers.contains(node['id']) &&
      nodes.any((candidate) => identical(candidate, node));

  Future<void> copyLayer(Json node) async {
    final path = source, page = screen, revision = inspection?['revision'];
    if (path == null || page == null || revision is! String || !canChangeLayer(node)) return;
    final copy = _run(() async {
      final result = await bridge.call('copyInstance', {
        'source': path,
        'revision': revision,
        'tab': page['tab'],
        'screen': page['screen'],
        'index': node['topIndex'],
        ...adapterArgs,
      }) as Json;
      _layerClipboard = (
        entry: result['entry'] as String,
        bounds: nodeRect(node),
        tab: page['tab'] as int,
        screen: page['screen'] as int,
        index: node['topIndex'] as int,
        name: result['name'] as String,
      );
      notice = 'Layer copied.';
    });
    _pendingLayerCopy = copy;
    try {
      await copy;
    } finally {
      if (identical(_pendingLayerCopy, copy)) _pendingLayerCopy = null;
    }
  }

  Future<void> pasteLayer({Offset? at}) async {
    final pending = _pendingLayerCopy;
    if (pending != null) {
      await pending;
      if (error != null) return;
    }
    final copied = _layerClipboard, current = screen;
    final board = projection?['rect'] as List?;
    if (copied == null || current == null || board == null || !canPasteLayer) return;
    final bounds = copied.bounds;
    final width = (board[2] as num).toDouble(), height = (board[3] as num).toDouble();
    final dx = (width - bounds.width).clamp(0, width).toDouble();
    final dy = (height - bounds.height).clamp(0, height).toDouble();
    final fromSource = current['tab'] == copied.tab && current['screen'] == copied.screen;
    final original = fromSource
        ? nodes
              .where(
                (node) => node['id'] == 'root/${node['topIndex']}' && node['name'] == copied.name,
              )
              .toList()
        : const <Json>[];
    final origin = original.length == 1 ? nodeRect(original.single).topLeft : bounds.topLeft;
    final proposed = at ?? origin + const Offset(8, 8);
    final target = Offset(proposed.dx.clamp(0, dx).toDouble(), proposed.dy.clamp(0, dy).toDouble());
    await _apply([
      {
        'op': 'pasteInstance',
        'entry': copied.entry,
        if (fromSource) 'anchor': copied.index,
        'rect': integerRect(target & bounds.size),
      },
    ], selectInserted: true);
  }

  int? backwardTarget(Json node) {
    if (!canChangeLayer(node)) return null;
    final index = node['topIndex'] as int;
    final lower = {
      for (final item in nodes)
        if (item['id'] == 'root/${item['topIndex']}') item['topIndex'] as int: item,
    };
    final bounds = nodeRect(node);
    int? previous;
    for (var candidate = index - 1; candidate >= 0; candidate--) {
      final other = lower[candidate];
      if (!canChangeLayer(other) || other == null) break;
      previous ??= candidate;
      if (!hiddenLayers.contains(other['id']) &&
          preview.visible(other) &&
          bounds.overlaps(nodeRect(other))) {
        return candidate;
      }
    }
    return previous;
  }

  Future<void> sendLayerBackward(Json node) async {
    final target = backwardTarget(node);
    if (target == null) return;
    final index = node['topIndex'] as int;
    await _run(() async {
      await _applyNow(
        [
          {'op': 'reorderInstance', 'index': index, 'target': target},
        ],
        selection: {'root/$target'},
      );
      _shiftLayerState(
        (current) => current == index
            ? target
            : (current >= target && current < index ? current + 1 : current),
      );
    });
  }

  void _shiftLayerState(int Function(int) remap) {
    for (final layers in [hiddenLayers, lockedLayers]) {
      final shifted = <String>{};
      for (final id in layers) {
        final parts = id.split('/');
        final index = parts.length > 1 && parts.first == 'root' ? int.tryParse(parts[1]) : null;
        if (index != null) parts[1] = remap(index).toString();
        shifted.add(parts.join('/'));
      }
      layers
        ..clear()
        ..addAll(shifted);
    }
  }

  Future<void> duplicate(Json template, Rect rect, String revision) async {
    if (template['editable'] != true ||
        revision != inspection?['revision'] ||
        !nodes.any((n) => identical(n, template))) {
      return;
    }
    final index = template['topIndex'] as int;
    await _apply(
      [
        {'op': 'duplicateInstance', 'index': index, 'rect': integerRect(rect)},
      ],
      selection: {'root/${index + 1}'},
    );
  }

  List<Json> componentParts(Json instance) {
    final definition = instance['definition'];
    if (definition == null) return const [];
    final prefix = "${instance['id']}/";
    final seen = <int>{};
    return [
      for (final part in nodes)
        if ((part['id'] as String).startsWith(prefix) && part['definitionOwner'] == definition)
          if (part['definitionIndex'] case final int index when seen.add(index)) part,
    ];
  }

  Future<void> editComponentLabelSize(
    Json instance,
    Json part,
    double height, {
    required bool shared,
  }) async {
    if (busy ||
        livePreview ||
        selectedIds.length != 1 ||
        !identical(instance, selected) ||
        instance['editable'] != true ||
        lockedLayers.contains(instance['id']) ||
        lockedLayers.contains(part['id']) ||
        part['definitionEditable'] != true ||
        !componentParts(instance).any((item) => identical(item, part))) {
      return;
    }
    await _apply([
      {
        'op': 'setComponentLabelFont',
        'index': instance['topIndex'],
        'definition': instance['definition'],
        'part': part['definitionIndex'],
        'height': height,
        'scope': shared || (instance['definitionReferences'] as int? ?? 1) <= 1
            ? 'shared'
            : 'instance',
      },
    ]);
  }

  Json _fitLabelEdit(Json node, Size size) => {
    'op': 'fitLabelBounds',
    if (node['editable'] == true)
      'index': node['topIndex']
    else ...{
      'definition': node['definitionOwner'],
      'index': node['definitionIndex'],
    },
    'width': size.width.ceil(),
    'height': size.height.ceil(),
  };

  Future<void> fitSelectedLabel() async {
    final node = selected;
    if (node == null || selectedIds.length != 1) return;
    final fitted = fittedLabelRect(node);
    if (fitted != null && fitted.size != nodeRect(node).size) {
      await _apply([_fitLabelEdit(node, fitted.size)]);
    }
  }

  Rect? fittedLabelRect(Json node, [Json operation = const {}]) {
    if (node['type'] != 'Label' ||
        (node['editable'] != true && node['definitionEditable'] != true) ||
        lockedLayers.contains(node['id']) ||
        lockedLayers.contains("root/${node['topIndex']}") ||
        projection == null ||
        livePreview) {
      return null;
    }
    final data = {...node['data'] as Json};
    final changed = {...node, 'data': data};
    switch (operation['op']) {
      case 'setLabelText':
        data['text'] = operation['text'];
      case 'setLabelFont':
        final height = operation['height'];
        if (height is! num || !height.isFinite || height < 1 || height > 256) return null;
        final style = {...?data['textStyle'] as Json?};
        style['font'] = {
          for (final key in ['name', 'style', 'height']) key: operation[key],
        };
        data['textStyle'] = style;
        if (!generic) changed.remove('fontEm');
      case 'setDirectBinding':
      case 'setBinding':
        if (node['labelSpec'] != null) return null;
        changed['previewParameter'] = operation['parameter'];
        changed['handle'] = "Parameter ${operation['parameter']}";
      case null:
        break;
      default:
        return null;
    }
    final label = LabelLayout(changed, preview);
    if (label.text.isEmpty) return null;
    return nodeRect(node).topLeft & label.size;
  }

  Future<void> editProperty(Json node, Json operation) async {
    if (!identical(node, selected) || selectedIds.length != 1) return;
    if (node['editable'] == true) {
      final fitted = fittedLabelRect(node, operation);
      await _apply([
        {...operation, 'index': node['topIndex']},
        if (fitted != null && fitted.size != nodeRect(node).size) _fitLabelEdit(node, fitted.size),
      ]);
    } else if (node['definitionEditable'] == true) {
      // A part of a shared component definition: the edit applies to every instance.
      await _apply([
        {...operation, 'definition': node['definitionOwner'], 'index': node['definitionIndex']},
      ]);
    }
  }

  Future<void> setComponentBackground(
    Json instance, {
    required String colour,
    required String state,
    int radius = 0,
    Uint8List? bytes,
    bool clearImage = false,
  }) async {
    if (busy ||
        generic ||
        binding.reference ||
        livePreview ||
        selectedIds.length != 1 ||
        !identical(instance, selected) ||
        instance['definition'] == null ||
        lockedLayers.contains(instance['id']) ||
        lockedLayers.contains("root/${instance['topIndex']}") ||
        (instance['editable'] != true && instance['definitionEditable'] != true)) {
      return;
    }
    await _apply([
      {
        'op': 'setDefinitionBackground',
        'definition': instance['definition'],
        'colour': colour,
        'state': state,
        'radius': radius,
        if (bytes != null) 'bytes': bytes,
        if (clearImage) 'clearImage': true,
      },
    ]);
  }

  Future<void> applyControlFinish(Map<String, Uint8List> images, Map<String, String> roles) =>
      _apply([
        {'op': 'controlFinish', 'images': images, 'roles': roles},
      ]);

  Future<void> fillEmptyBackgrounds(int count, Uint8List? image) => _apply([
    {
      'op': 'fillEmptyBackgrounds',
      'count': count,
      if (image == null) 'reuse': true else 'bytes': image,
    },
  ]);

  /// Screen background (transparent by default): a colour as eight-digit ARGB hex, or a PNG picture.
  Future<void> _setScreenBackground({
    String? colour,
    String? imagePath,
    Uint8List? imageBytes,
    bool clearImage = false,
  }) => _apply([
    if (colour != null) {'op': 'setBackgroundColour', 'colour': colour},
    if (clearImage)
      {'op': 'setBackgroundImage', 'clear': true}
    else if (imagePath != null || imageBytes != null)
      {
        'op': 'setBackgroundImage',
        if (imagePath != null) 'path': imagePath,
        if (imageBytes != null) 'bytes': imageBytes,
      },
  ]);

  Future<void> setQLink(int slot, int parameter, Json expectedProjection) async {
    if (!identical(expectedProjection, projection)) return;
    await _apply([
      {'op': 'setQLink', 'slot': slot, 'parameter': parameter},
    ]);
  }

  Future<void> setQLinkDirection(String direction, Json expectedProjection) async {
    if (!identical(expectedProjection, projection)) return;
    await _apply([
      {'op': 'setQLinkDirection', 'direction': direction},
    ]);
  }

  Future<void> editPalette(List<Json> edits, String expectedRevision) async {
    if (inspection?['revision'] != expectedRevision) return;
    await _apply(edits);
  }

  /// The UI tab's elements: the MPC's own widgets (SDK widget catalogue). No plugin skin is read for them.
  Future<void> loadKit() async {
    final catalogue = await bridge.call('kitCatalogue', {}) as Json;
    kitGroups = (catalogue['groups'] as List).cast<Json>();
    if (!_disposed && !busy) _notify();
  }

  Json? kitItem(String id) {
    for (final group in kitGroups) {
      for (final item in (group['items'] as List).cast<Json>()) {
        if (item['id'] == id) return item;
      }
    }
    return null;
  }

  bool canBindControl(Json node) {
    if (generic ||
        binding.reference ||
        livePreview ||
        projection?['editablePage'] != true ||
        selectedIds.length != 1 ||
        !identical(selected, node) ||
        node['editable'] != true ||
        node['id'] != "root/${node['topIndex']}" ||
        node['definition'] != null ||
        lockedLayers.contains(node['id'])) {
      return false;
    }
    final data = node['data'] as Json?;
    return node['type'] == 'Label' && data?['type'] == 'Text' ||
        node['type'] == 'Image' &&
            data?['imageType'] == 'Regular' &&
            (data?['image'] as String? ?? '').isNotEmpty;
  }

  /// Replace the selected drawing and register its preview as one undo step.
  Future<void> bindControl(
    Json node,
    String sdk,
    int id,
    List<String> options, {
    ParameterSettings? numeric,
    String prefix = '',
  }) => _run(() async {
    if (!canBindControl(node) || id < 0 || id >= 4096) return;
    final before = preview.settings;
    final value = preview.values[id];
    final current = before[id];
    if (sdk == 'combobox' && options.isEmpty && (current?.choices.isEmpty ?? true)) {
      throw const BridgeException('Add at least two menu choices.');
    }
    if (current != null && options.isNotEmpty && !listEquals(options, current.choices)) {
      throw const BridgeException(
        'This parameter already has settings. Edit its shared preview first.',
      );
    }
    if (current == null && options.length >= 2) {
      final label = (node['data']?['text'] ?? node['name'] ?? '').toString().trim();
      final match = options.indexWhere((v) => v.toLowerCase() == label.toLowerCase());
      final index = match >= 0
          ? match.toDouble()
          : sdk == 'button-toggle' && node['type'] == 'Image'
          ? 1.0
          : 0.0;
      final setting = ParameterSettings(
        name: label.isEmpty ? 'Parameter $id' : label,
        unit: '',
        min: 0,
        max: options.length - 1.0,
        step: 1,
        value: index,
        defaultValue: index,
        choices: options,
      ).checked();
      _useSettings({...before, id: setting});
    }
    try {
      if (current == null && numeric != null) _useSettings({...before, id: numeric.checked()});
      await _applyNow([
        {
          'op': 'bindControl',
          'index': node['topIndex'],
          'parameter': id,
          'sdk': sdk,
          'prefix': prefix,
        },
      ]);
      _timeline.settingsByIndex[_timeline.cursor] = preview.settings;
    } catch (_) {
      _useSettings(before);
      if (value != null) preview.values[id] = value;
      rethrow;
    }
  });

  Future<void> _placeElements(List<Json> parts, {Uint8List? background}) => _run(() async {
    if (generic || projection?['editablePage'] != true || livePreview || parts.isEmpty) return;
    final roots = nodes.where((n) => n['id'] == 'root/${n['topIndex']}').toList();
    var at = roots.length;
    while (at > 0 && roots[at - 1]['editable'] != true) {
      at--;
    }
    final groups = <String>{};
    final insertedCount = parts.where((part) {
      final group = part['group'];
      return group is! String || groups.add(group);
    }).length;
    await _applyNow(
      [
        {'op': 'placeElements', 'parts': parts, if (background != null) 'background': background},
      ],
      selection: {for (var i = 0; i < insertedCount; i++) 'root/${at + i}'},
    );
    _timeline.settingsByIndex[_timeline.cursor] = preview.settings;
  });

  /// Suggest a whole-pixel origin, preferring free space on the current screen.
  Offset? suggestedPlacement(Size footprint) {
    final page = projection;
    if (page == null) return null;
    final board = nodeRect(page);
    if (footprint.isEmpty || footprint.width > board.width || footprint.height > board.height) {
      return null;
    }
    final occupied = nodes
        .where((node) => node['preview'] != 'group' || node['definitionBackground'] != null)
        .map((node) => nodeRect(node, local: false).shift(-board.topLeft))
        .where((rect) => !rect.isEmpty)
        .toList();
    return freePlacement(board.size, footprint, occupied) ??
        staggeredPlacement(board.size, footprint, occupied);
  }

  /// Places a catalogue item automatically unless an explicit position is supplied.
  Future<void> insertCatalogue(Json item, {Offset? at, Size? size}) async {
    if (busy || livePreview || projection?['editablePage'] != true) return;
    size ??= catalogueLabelSize(item, preview);
    final own = (item['size'] as List).cast<num>();
    final board = nodeRect(projection!);
    final box = integerRect(Offset.zero & (size ?? Size(own[0].toDouble(), own[1].toDouble())));
    final w = box[2].toDouble(), h = box[3].toDouble();
    final count = (item['radio'] as num?)?.toInt() ?? 1;
    final footprint = Size(w * count + 8 * (count - 1), h);
    final maxX = (board.width - footprint.width).floor();
    final maxY = (board.height - footprint.height).floor();
    if (maxX < 0 || maxY < 0) {
      reportError('This element is too large for the current screen.');
      return;
    }
    if (at == null) {
      at = suggestedPlacement(footprint);
      if (at == null) return;
    } else {
      at = Offset(at.dx.clamp(0, maxX).toDouble(), at.dy.clamp(0, maxY).toDouble());
    }
    await _apply([
      {
        'op': 'insertInstance',
        'template': item['template'],
        'name': item['title'].toString().replaceAll(RegExp(r'[^A-Za-z0-9 ]'), ''),
        'rect': integerRect(Rect.fromLTWH(at.dx, at.dy, w, h)),
      },
    ], selection: {});
  }

  /// Screen layout: [count] rectangles (panels) side by side inside the 1280x628 artboard, one structural insert each.
  Future<void> insertWindows(int count) async {
    final rectangle = kitItem('sdk:image');
    if (count < 1 || rectangle == null || projection?['editablePage'] != true) return;
    const margin = 40.0, gap = 40.0, width = 1280.0, height = 628.0;
    final panel = (width - 2 * margin - (count - 1) * gap) / count;
    for (var i = 0; i < count; i++) {
      await insertCatalogue(
        rectangle,
        at: Offset(margin + i * (panel + gap), margin),
        size: Size(panel, height - 2 * margin),
      );
    }
  }

  /// Detach: the shared component instance becomes its own plain controls.
  Future<void> detachSelected() async {
    final node = selected;
    if (selectedIds.length != 1 || node == null || node['editable'] != true) return;
    await _apply([
      {'op': 'detachInstance', 'index': node['topIndex']},
    ], selection: {});
  }

  /// Make unique: this instance gets its own copy of the shared definition (a per-instance override).
  Future<void> makeUniqueSelected() async {
    final node = selected;
    if (selectedIds.length != 1 || node == null || node['editable'] != true) return;
    await _apply([
      {'op': 'makeUnique', 'index': node['topIndex']},
    ]);
  }

  /// Make component: the selected controls become one shared component with local handles.
  Future<void> groupSelected() async {
    final picked = [
      for (final n in nodes)
        if (selectedIds.contains(n['id']) && n['editable'] == true) n['topIndex'] as int,
    ];
    if (picked.isEmpty) return;
    picked.sort();
    await _apply(
      [
        {'op': 'groupToComponent', 'index': picked.first, 'indices': picked},
      ],
      selection: {'root/${picked.first}'},
    );
  }

  /// States: show the selected controls only while [group] (a UI-only `Local/<count>/<group>` value) is at [state].
  Future<void> assignState(String group, int count, int? state) async {
    final picked = [
      for (final n in nodes)
        if (selectedIds.contains(n['id']) && n['editable'] == true) n['topIndex'] as int,
    ];
    if (picked.isEmpty) return;
    final gates = state == null
        ? <String>[]
        : ['IndexedEnabling/$state/$count/Local/$count/$group'];
    await _apply([
      for (final i in picked) {'op': 'setGates', 'index': i, 'gates': gates},
    ]);
  }

  Future<void> removeSelected() async {
    final node = selected;
    if (selectedIds.length != 1 || node == null || node['editable'] != true) return;
    await _apply([
      {'op': 'removeInstance', 'index': node['topIndex']},
    ], selection: {});
  }

  bool canReorder(int delta) {
    final node = selected;
    if (busy || selectedIds.length != 1 || node == null || node['editable'] != true) return false;
    final target = (node['topIndex'] as int) + delta;
    return nodes.any((n) => n['id'] == 'root/$target' && n['editable'] == true);
  }

  Future<void> reorderSelected(int delta) async {
    final node = selected;
    if (selectedIds.length != 1 || node == null || node['editable'] != true) return;
    final index = node['topIndex'] as int;
    final target = index + delta;
    if (!canReorder(delta)) return;
    await _apply(
      [
        {'op': 'reorderInstance', 'index': index, 'target': target},
      ],
      selection: {'root/$target'},
    );
  }

  Future<void> _apply(List<Json> edits, {Set<String>? selection, bool selectInserted = false}) =>
      _run(() => _applyNow(edits, selection: selection, selectInserted: selectInserted));

  Future<void> _applyNow(
    List<Json> edits, {
    Set<String>? selection,
    bool selectInserted = false,
  }) async {
    final path = source;
    final current = screen;
    if (path == null || current == null) return;
    var keepSelection = selection ?? Set<String>.of(selectedIds);
    final output = await _timeline.nextSnapshot();
    final result = await bridge.call('applyEdits', {
      'source': path,
      'output': output,
      'revision': inspection!['revision'],
      'tab': current['tab'],
      'screen': current['screen'],
      'edits': edits,
      ...adapterArgs,
    }) as Json;
    final inserted = selectInserted ? result['insertedIndex'] : null;
    if (selectInserted) {
      if (inserted is! int) throw const BridgeException('The pasted layer could not be located.');
      keepSelection = {'root/$inserted'};
    }
    if (result['revision'] == inspection!['revision']) {
      notice = 'No changes.';
      return;
    }
    // Element edits cannot add, rename or reorder screens. Reuse the
    // immutable index, but still verify the new projection against the edit.
    final next = !generic && !binding.reference && inspection?['format'] == 'native'
        ? (
            <String, dynamic>{...inspection!, 'revision': result['revision']},
            current,
            await _projection(output, current),
            <Json>[],
          )
        : await _read(output, current);
    if (next.$3 != null && next.$3!['revision'] != result['revision']) {
      throw const BridgeException('Edited page revision mismatch.');
    }
    if (next.$1['revision'] != result['revision']) {
      throw const BridgeException('Snapshot revision mismatch.');
    }
    await _refreshSkinCatalogue(output);
    _commit(output, next);
    if (inserted is int) _shiftLayerState((index) => index >= inserted ? index + 1 : index);
    selectedIds.addAll(keepSelection.where((id) => nodes.any((n) => n['id'] == id)));
    selectedId = selectedIds.isEmpty ? null : selectedIds.last;
    _timeline.recordEdit(output, result['revision'] as String);
    notice = activeProject == null && _timeline.workspace == null
        ? 'Edited snapshot. Export to keep a permanent copy.'
        : null;
  }
}
