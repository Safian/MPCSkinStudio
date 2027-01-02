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
      ], label: 'Move / resize');
      return;
    }
    if (node == null || node['editable'] != true) {
      reportError(const BridgeException('This instance is read-only.'));
      return;
    }
    await _apply([
      {'op': 'setBounds', 'index': node['topIndex'], 'rect': rect},
    ], label: 'Move / resize');
  }

  Future<void> editBackgroundColour(String colour) async {
    if (generic) {
      await _apply([
        {'op': 'setBackgroundColour', 'colour': colour},
      ], label: 'Background colour');
    }
  }

  Future<void> editGeometry(Map<String, Rect> rects, {String label = 'Move / resize'}) async {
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
    ], label: label);
  }

  Json? swapTarget(Json source, Rect proposed) => _Placement(this).target(source, proposed);
  List<Json> get placementPeers => _Placement(this).peers;
  bool get canSwapContainers => _Placement(this).containers != null;

  Future<void> swapControls(Json first, Json second) async {
    final moves = _Placement(this).swap(first, second);
    if (moves != null) await editGeometry(moves, label: 'Swap controls');
  }

  Future<void> swapContainers() async {
    final moves = _Placement(this).containers;
    if (moves != null) await editGeometry(moves, label: 'Swap containers');
  }

  Future<void> align(AlignEdge edge) => allSelectedEditable
      ? editGeometry(alignRects(editableSelection, edge), label: 'Align')
      : Future.value();
  Future<void> distribute({required bool horizontal}) => allSelectedEditable
      ? editGeometry(
          distributeRects(editableSelection, horizontal: horizontal),
          label: 'Distribute',
        )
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
    ], selectInserted: true, label: 'Paste');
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
        label: 'Reorder layer',
      );
    });
  }

  /// Lock and hide state is kept by layer position, so it moves with the layers. A null from
  /// [remap] means the layer is gone.
  void _shiftLayerState(int? Function(int) remap) {
    for (final layers in [hiddenLayers, lockedLayers]) {
      final shifted = <String>{};
      for (final id in layers) {
        final parts = id.split('/');
        final index = parts.length > 1 && parts.first == 'root' ? int.tryParse(parts[1]) : null;
        if (index != null) {
          final next = remap(index);
          if (next == null) continue;
          parts[1] = next.toString();
        }
        shifted.add(parts.join('/'));
      }
      layers
        ..clear()
        ..addAll(shifted);
    }
  }

  int get _topLayerCount => {
    for (final node in nodes)
      if (node['topIndex'] is int) node['topIndex'],
  }.length;

  /// Applies the reordering that [edit] made to the layer state. Returns false when the edit
  /// did not move any layer.
  bool _followLayers(
    Json edit, {
    required int? inserted,
    required int? insertedAt,
    required int countBefore,
  }) {
    if (inserted != null) {
      _shiftLayerState((i) => i >= inserted ? i + 1 : i);
      return true;
    }
    if (insertedAt != null) {
      final added = _topLayerCount - countBefore;
      _shiftLayerState((i) => i >= insertedAt ? i + added : i);
      return true;
    }
    final index = edit['index'];
    switch (edit['op']) {
      case 'removeInstance' when index is int:
        _shiftLayerState((i) => i == index ? null : (i > index ? i - 1 : i));
      case 'duplicateInstance' when index is int:
        _shiftLayerState((i) => i > index ? i + 1 : i);
      case 'detachInstance' when index is int:
        final added = _topLayerCount - countBefore;
        _shiftLayerState((i) => i == index ? null : (i > index ? i + added : i));
      case 'reorderInstance' when index is int:
        final target = edit['target'] as int;
        _shiftLayerState((i) {
          if (i == index) return target;
          if (index > target) return i >= target && i < index ? i + 1 : i;
          return i > index && i <= target ? i - 1 : i;
        });
      case 'groupToComponent':
        // The group takes the place of the first control; the others close up.
        final picked = (edit['indices'] as List).cast<int>().toSet();
        final first = picked.reduce(min);
        _shiftLayerState(
          (i) => picked.contains(i)
              ? null
              : i - picked.where((p) => p < i).length + (first < i ? 1 : 0),
        );
      default:
        return false;
    }
    return true;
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
      label: 'Duplicate',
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
    ], label: 'Edit label font');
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
      await _apply([_fitLabelEdit(node, fitted.size)], label: 'Fit label');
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

  static String _propertyEditLabel(Object? op) => switch (op) {
    'setLabelText' => 'Edit text',
    'setLabelFont' => 'Edit font',
    'setLabelColour' || 'setLabelColourValue' => 'Edit text colour',
    'setLabelAlignment' => 'Align text',
    'setElementColour' => 'Edit colour',
    'setElementImage' => 'Edit image',
    'setBinding' || 'setDirectBinding' => 'Edit binding',
    'setCaption' => 'Edit caption',
    'setWaveStrip' || 'setDialStrip' => 'Edit strip',
    'renameInstance' => 'Rename layer',
    'setBounds' || 'setDefinitionBounds' => 'Move / resize',
    _ => 'Edit property',
  };

  Future<void> editProperty(Json node, Json operation) async {
    if (!identical(node, selected) || selectedIds.length != 1) return;
    final label = _propertyEditLabel(operation['op']);
    if (node['editable'] == true) {
      final fitted = fittedLabelRect(node, operation);
      await _apply([
        {...operation, 'index': node['topIndex']},
        if (fitted != null && fitted.size != nodeRect(node).size) _fitLabelEdit(node, fitted.size),
      ], label: label);
    } else if (node['definitionEditable'] == true) {
      // A part of a shared component definition: the edit applies to every instance.
      await _apply([
        {...operation, 'definition': node['definitionOwner'], 'index': node['definitionIndex']},
      ], label: label);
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
    ], label: 'Component background');
  }

  Future<void> applyControlFinish(Map<String, Uint8List> images, Map<String, String> roles) =>
      _apply([
        {'op': 'controlFinish', 'images': images, 'roles': roles},
      ], label: 'Control finish');

  Future<void> fillEmptyBackgrounds(int count, Uint8List? image) => _apply([
    {
      'op': 'fillEmptyBackgrounds',
      'count': count,
      if (image == null) 'reuse': true else 'bytes': image,
    },
  ], label: 'Fill backgrounds');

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
  ], label: 'Screen background');

  Future<void> setQLink(int slot, int parameter, Json expectedProjection) async {
    if (!identical(expectedProjection, projection)) return;
    await _apply([
      {'op': 'setQLink', 'slot': slot, 'parameter': parameter},
    ], label: 'Q-Link assignment');
  }

  Future<void> setQLinkDirection(String direction, Json expectedProjection) async {
    if (!identical(expectedProjection, projection)) return;
    await _apply([
      {'op': 'setQLinkDirection', 'direction': direction},
    ], label: 'Q-Link direction');
  }

  Future<void> editPalette(List<Json> edits, String expectedRevision) async {
    if (inspection?['revision'] != expectedRevision) return;
    await _apply(edits, label: 'Edit palette');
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
      ], label: 'Bind control');
      _timeline.settingsByIndex[_timeline.cursor] = preview.settings;
    } catch (error) {
      StudioLog.warn('document', 'bindControl failed: $error');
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
      label: 'Place elements',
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
    ], selection: {}, label: 'Insert element');
  }

  /// Screen layout: [count] rectangles (panels) side by side inside the 1280x628 artboard, one structural insert each.
  Future<void> insertWindows(int count) async {
    final rectangle = kitItem('sdk:image');
    if (count < 1 || rectangle == null || projection?['editablePage'] != true) return;
    const margin = 40.0, gap = 40.0, width = 1280.0, height = 628.0;
    final panel = (width - 2 * margin - (count - 1) * gap) / count;
    await _asOneStep('Screen layout', () async {
      for (var i = 0; i < count; i++) {
        await insertCatalogue(
          rectangle,
          at: Offset(margin + i * (panel + gap), margin),
          size: Size(panel, height - 2 * margin),
        );
      }
    });
  }

  /// Runs [edits] so that one undo takes all of them back, also when one of them fails.
  Future<void> _asOneStep(String label, Future<void> Function() edits) async {
    final from = _timeline.cursor;
    _timeline.grouping = true;
    try {
      await edits();
    } finally {
      _timeline.grouping = false;
      await _timeline.squash(from, label);
    }
  }

  /// Detach: the shared component instance becomes its own plain controls.
  Future<void> detachSelected() async {
    final node = selected;
    if (selectedIds.length != 1 || node == null || node['editable'] != true) return;
    await _apply([
      {'op': 'detachInstance', 'index': node['topIndex']},
    ], selection: {}, label: 'Detach component');
  }

  /// Make unique: this instance gets its own copy of the shared definition (a per-instance override).
  Future<void> makeUniqueSelected() async {
    final node = selected;
    if (selectedIds.length != 1 || node == null || node['editable'] != true) return;
    await _apply([
      {'op': 'makeUnique', 'index': node['topIndex']},
    ], label: 'Make unique');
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
      label: 'Group component',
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
    ], label: 'Assign state');
  }

  Future<void> removeSelected() async {
    if (busy || livePreview) return;
    final indices = {
      for (final n in selectedNodes)
        if (n['editable'] == true && n['topIndex'] is int) n['topIndex'] as int,
    };
    if (indices.isEmpty) return;
    final sortedDesc = indices.toList()..sort((a, b) => b.compareTo(a));
    await _run(
      () => _asOneStep('Remove', () async {
        for (final idx in sortedDesc) {
          await _applyNow(
            [
              {'op': 'removeInstance', 'index': idx},
            ],
            selection: {},
            label: 'Remove',
          );
        }
      }),
      label: 'Remove',
    );
  }

  Future<void> duplicateSelected() async {
    if (busy || livePreview || projection == null) return;
    final byIndex = <int, Json>{};
    for (final n in selectedNodes) {
      if (n['editable'] == true && n['topIndex'] is int) {
        byIndex.putIfAbsent(n['topIndex'] as int, () => n);
      }
    }
    if (byIndex.isEmpty) return;
    final sortedAsc = byIndex.keys.toList()..sort();
    final selection = <String>{
      for (var i = 0; i < sortedAsc.length; i++) 'root/${sortedAsc[i] + i + 1}',
    };
    final board = projection?['rect'];
    final hasBoard =
        board is List && board.length == 4 && board.every((v) => v is num && v.isFinite);
    final boardW = hasBoard ? (board[2] as num).toDouble() : null;
    final boardH = hasBoard ? (board[3] as num).toDouble() : null;
    await _run(
      () => _asOneStep('Duplicate', () async {
      for (var i = sortedAsc.length - 1; i >= 0; i--) {
        final idx = sortedAsc[i];
        final rect = nodeRect(byIndex[idx]!);
        final shifted = hasBoard
            ? Rect.fromLTWH(
                (rect.left + 16).clamp(0.0, max(0.0, boardW! - rect.width)).toDouble(),
                (rect.top + 16).clamp(0.0, max(0.0, boardH! - rect.height)).toDouble(),
                rect.width,
                rect.height,
              )
            : rect.shift(const Offset(16, 16));
        await _applyNow(
          [
            {'op': 'duplicateInstance', 'index': idx, 'rect': integerRect(shifted)},
          ],
          selection: i == 0 ? selection : null,
          label: 'Duplicate',
        );
      }
      }),
      label: 'Duplicate',
    );
  }

  Future<void> batchEditLabels({int? fontSize, String? colour}) async {
    if (busy || livePreview || (fontSize == null && colour == null)) return;
    if (fontSize != null && (fontSize < 1 || fontSize > 256)) return;
    String? argb;
    if (colour != null) {
      final hex = colour.startsWith('#') ? colour.substring(1) : colour;
      final normalized = (hex.length == 6 ? 'ff$hex' : hex).toLowerCase();
      if (!RegExp(r'^[0-9a-f]{8}$').hasMatch(normalized)) {
        reportError(const BridgeException('Expected eight-digit ARGB colour'));
        return;
      }
      argb = normalized;
    }
    final seen = <int>{};
    final labels = [
      for (final n in selectedNodes)
        if (n['editable'] == true &&
            n['type'] == 'Label' &&
            n['topIndex'] is int &&
            !lockedLayers.contains(n['id']) &&
            !lockedLayers.contains("root/${n['topIndex']}") &&
            seen.add(n['topIndex'] as int))
          n,
    ];
    if (labels.isEmpty) return;
    final edits = <Json>[];
    for (final node in labels) {
      final topIndex = node['topIndex'] as int;
      if (fontSize != null) {
        final data = node['data'] as Json?;
        final style = data?['textStyle'] as Json?;
        final font = style?['font'] as Json?;
        final fontOp = <String, dynamic>{
          'op': 'setLabelFont',
          'index': topIndex,
          'name': font?['name'] as String? ?? 'Titillium Web',
          'style': font?['style'] as String? ?? 'Regular',
          'height': fontSize.toDouble(),
          'heightIsDouble': true,
        };
        edits.add(fontOp);
        if (data != null) {
          final fitted = fittedLabelRect(node, fontOp);
          if (fitted != null && fitted.size != nodeRect(node).size) {
            edits.add(_fitLabelEdit(node, fitted.size));
          }
        }
      }
      if (argb != null) {
        edits.add({
          'op': 'setLabelColourValue',
          'index': topIndex,
          'colour': argb,
        });
      }
    }
    if (edits.isEmpty) return;
    await _apply(edits, label: 'Edit label style');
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
      label: 'Reorder layer',
    );
  }

  Future<void> reorderLayer(int fromTopIndex, int toTopIndex) async {
    if (busy || livePreview || fromTopIndex == toTopIndex) return;
    final fromEditable = nodes.any(
      (n) => n['id'] == 'root/$fromTopIndex' && n['editable'] == true,
    );
    final toEditable = nodes.any(
      (n) => n['id'] == 'root/$toTopIndex' && n['editable'] == true,
    );
    if (!fromEditable || !toEditable) return;
    await _run(() async {
      await _applyNow(
        [
          {'op': 'reorderInstance', 'index': fromTopIndex, 'target': toTopIndex},
        ],
        selection: {'root/$toTopIndex'},
        label: 'Reorder layer',
      );
    });
  }

  Future<void> _apply(
    List<Json> edits, {
    Set<String>? selection,
    bool selectInserted = false,
    String label = 'Edit',
  }) => _run(
    () => _applyNow(edits, selection: selection, selectInserted: selectInserted, label: label),
  );

  Future<void> _applyNow(
    List<Json> edits, {
    Set<String>? selection,
    bool selectInserted = false,
    String label = 'Edit',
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
    final layersBefore = _layerState();
    final countBefore = _topLayerCount;
    _commit(output, next);
    var moved = false;
    for (final edit in edits) {
      moved |= _followLayers(
        edit,
        inserted: inserted is int ? inserted : null,
        insertedAt: result['layersInsertedAt'] as int?,
        countBefore: countBefore,
      );
    }
    selectedIds.addAll(keepSelection.where((id) => nodes.any((n) => n['id'] == id)));
    selectedId = selectedIds.isEmpty ? null : selectedIds.last;
    _timeline.recordEdit(output, result['revision'] as String, label: label);
    if (moved) _timeline.recordLayerMove(layersBefore, _layerState());
    notice = activeProject == null && _timeline.workspace == null
        ? 'Edited snapshot. Export to keep a permanent copy.'
        : null;
  }
}
