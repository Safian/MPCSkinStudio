// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'bridge_types.dart';
import 'lossless_json.dart';
import 'skin_files.dart';
import 'skin_store.dart';
import 'skin_structure.dart';

/// Plugin-independent checks for a native, complete skin. These checks do not
/// assume any particular parameter catalogue, screen family or hardware.
Future<Json> validate(SkinStore store, String source, {bool generic = false}) async {
  final root = storePath(source);
  final before = await revision(store, root);
  final check = _Check({
    for (final file in await store.list(root)) storeRelative(root, file),
  }, generic: generic);
  try {
    await requireNative(store, root);
    final merged = await loadSkinTui(
      store,
      storeJoin(root, nativeFiles.first),
      projectDocument: _strict,
      requireListed: !generic,
    );
    for (final (path, message) in merged.errors) {
      check.error(path, message);
    }
    check.tui(merged.doc);
  } on CoreError catch (error) {
    check.error(nativeFiles.first, error.message);
  }
  // Some complete touch layouts are distributed without a hardware map.
  // Never synthesize one, and never ignore a malformed map when supplied.
  if (check.resources.contains(nativeFiles.last)) {
    try {
      final raw = await readDoc(store, storeJoin(root, nativeFiles.last));
      check.qlinks(_strict(raw));
    } on CoreError catch (error) {
      check.error(nativeFiles.last, error.message);
    }
  }
  if (before != await revision(store, root)) {
    throw const CoreError('Source changed during validation.');
  }
  return {
    'revision': before,
    'scope': 'native-structure',
    'installable': false,
    'valid': check.findings.isEmpty,
    'diagnostics': check.findings,
  };
}

// A number such as 1.0 is an int at runtime in JavaScript. Retain the
// non-integer tokens so contract checks behave identically on every platform.
Object? _strict(Object? value) {
  if (value is Obj) {
    final map = <String, dynamic>{};
    for (final pair in value.pairs) {
      map.putIfAbsent(pair.key, () => _strict(pair.value));
    }
    return map;
  }
  if (value is List) return value.map(_strict).toList();
  if (value is RawNumber && value.raw.contains(_decimal)) return value;
  return unraw(value);
}

final _decimal = RegExp(r'[.eE]');
typedef _Position = (int, int);

class _Check {
  _Check(this.resources, {required this.generic});
  final bool generic;
  final Set<String> resources;
  static const _images = {
    'image',
    'onImage',
    'offImage',
    'foregroundImage',
    'backgroundImage',
    'filmStrip',
    'inactiveImage',
    'peakImage',
    'rmsImage',
    'thumbImage',
    'revealedImage',
  };

  void pictures(Json data, String path) {
    for (final key in _images) {
      if (!data.containsKey(key)) continue;
      final name = data[key];
      if (name == '') continue;
      if (name is! String ||
          !name.endsWith('.png') ||
          (!generic && name.contains('/')) ||
          name.contains('\\') ||
          !resources.contains(name)) {
        error('$path.$key', 'Expected a PNG at the skin root: $name');
      }
    }
  }

  final findings = <Json>[];
  final screens = <_Position, String>{};
  final definitions = <String, Json>{};

  void error(String path, String message) {
    if (findings.length >= 512) return;
    findings.add({'severity': 'error', 'path': path, 'message': message});
  }

  Json object(Object? value, String path) {
    if (value is Json) return value;
    error(path, 'Expected an object');
    return {};
  }

  List array(Object? value, String path) {
    if (value is List) return value;
    error(path, 'Expected an array');
    return const [];
  }

  void version(Json item, String path, int expected) {
    if (item['version'] != expected) error('$path.version', 'Expected version $expected');
  }

  void only(Json item, String path, Set<String> keys) {
    for (final key in item.keys) {
      if (!keys.contains(key)) error('$path.$key', 'Unexpected field');
    }
  }

  static final _number = RegExp(r'^-?\d+(?:\.\d+)?$');
  static final _colour = RegExp(r'^(?:0|[0-9a-fA-F]{8})?$');
  static final _parameter = RegExp(r'^Parameter (\d+)$');
  static final _increment = RegExp(
    r'^Parameter \{Increment:Base=(\d+)(?:,Step=-?\d+)?(?:,Offset=-?\d+)?\}$',
  );
  static final _local = RegExp(r'^Local/(\d+)/[A-Za-z_][A-Za-z0-9_]*$');
  static final _named = RegExp(r'^Parameter/Named/[^/]+$');
  static final _modifier = RegExp(
    r'(?:(?:FromGesture|Hold|Invert|AsDB|AsDBFromGain|DisableCoarseIncrement|FilterEmptyStrings|ResetOnGestureEnd)'
    r'|(?:WithName|WithPrefix|WithSuffix|AffineMap|DisplayValue)\[[^\]]*\]'
    r'|TabLimited/\d+/\d+/\d+|IndexedEnabling/(\d+)/(\d+)|RangedEnabling/(\d+)/(\d+)/(\d+))/',
  );
  static final _alias = RegExp(r'^[^/\[\]{}]*$');

  void rectangle(Object? value, String path) {
    final parts = value is String ? value.split(' ') : <String>[];
    if (parts.length != 4 ||
        parts.any((v) => !_number.hasMatch(v) || double.tryParse(v)?.isFinite != true)) {
      error(path, 'Expected four decimal coordinates separated by single spaces');
    }
  }

  // Parse prefixes iteratively, so nested gates and modifiers are checked
  // without recursing or expanding a repeated component into its instances.
  void binding(Object? raw, String path, {bool wildcard = false}) {
    if (raw is! String) {
      error(path, 'Expected a handle string');
      return;
    }
    var start = 0;
    int? gateSteps;
    while (true) {
      final match = _modifier.matchAsPrefix(raw, start);
      if (match == null) break;
      start = match.end;
      final indexed = match[1] != null;
      if (!indexed && match[3] == null) continue;
      final low = int.tryParse(match[indexed ? 1 : 3]!);
      final high = indexed ? low : int.tryParse(match[4]!);
      final count = int.tryParse(match[indexed ? 2 : 5]!);
      if (low == null ||
          high == null ||
          count == null ||
          high >= count ||
          (!indexed && low >= high)) {
        error(path, 'Expected index < steps or range min < max < steps');
        return;
      }
      gateSteps = count;
    }
    final operand = raw.substring(start);
    final parameter = _parameter.firstMatch(operand) ?? _increment.firstMatch(operand);
    if (parameter != null) {
      final index = int.tryParse(parameter[1]!);
      if (index == null || index >= plainCount) {
        error(path, 'Expected Parameter 0 to ${plainCount - 1}');
      }
      return;
    }
    final local = _local.firstMatch(operand);
    if (local != null) {
      final count = int.tryParse(local[1]!);
      if (count == null || count < 1 || (gateSteps != null && count != gateSteps)) {
        error(path, 'Invalid local range or gate step count');
      }
      return;
    }
    if (_named.hasMatch(operand) || (wildcard && operand == 'Parameter *')) return;
    if (start != 0 || !_alias.hasMatch(operand) || operand.startsWith('Parameter ')) {
      error(path, 'Invalid handle or modifier operand: $raw');
    }
  }

  void actions(Object? value, String path, {bool overlay = false}) {
    for (final (i, row) in array(value, path).indexed) {
      final location = '$path[$i]';
      final action = object(row, location);
      version(action, location, 1);
      binding(action['handleName'], '$location.handleName');
      if (action['additionalData'] is! String) error('$location.additionalData', 'Expected text');
      if (!overlay) {
        if (!const ['Mouse Down', 'Double Click', 'Enter Pressed'].contains(action['onAction'])) {
          error('$location.onAction', 'Unknown action');
        }
        if (!const ['Show Overlay', 'Toggle Switch', 'Q-Link'].contains(action['handler'])) {
          error('$location.handler', 'Unknown handler');
        }
      }
      if (action['handler'] == 'Show Overlay' &&
          !definitions.containsKey(action['additionalData'])) {
        error('$location.additionalData', 'Unknown overlay definition');
      }
    }
  }

  void info(Json item, String path) {
    final info = object(item['info'], '$path.info');
    only(info, '$path.info', const {'version', 'type'});
    version(info, '$path.info', 1);
    if (info['type'] != 'CompleteDescription') {
      error('$path.info.type', 'Expected CompleteDescription');
    }
  }

  void addPosition(
    Map<_Position, String> positions,
    Object? tab,
    Object? screen,
    int base,
    String path,
  ) {
    if (tab is! int || screen is! int || tab < base || screen < base || screen >= base + 8) {
      error(path, 'Expected integer tab ≥ $base and sub-tab $base–${base + 7}');
      return;
    }
    final pos = (tab - base, screen - base);
    if (positions.containsKey(pos)) {
      error(path, 'Duplicate position, already used at ${positions[pos]}');
    } else {
      positions[pos] = path;
    }
  }

  void qlinks(Object? document) {
    const file = 'Q-Links.json';
    final root = object(document, file);
    only(root, file, const {'version', 'info', 'Screen Mode Q-Links', 'Program Mode Q-Links'});
    version(root, file, 4);
    info(root, file);
    void slots(Object? data, String path) {
      final values = object(data, path);
      if (values.length != 16) error(path, 'Expected exactly 16 Q-Links');
      for (var i = 1; i <= 16; i++) {
        final n = values['Q-Link $i'];
        if (n is! int || n < -1 || n >= plainCount) {
          error('$path.Q-Link $i', 'Expected an integer parameter from -1 to ${plainCount - 1}');
        }
      }
    }

    slots(root['Program Mode Q-Links'], '$file.Program Mode Q-Links');
    const mode = '$file.Screen Mode Q-Links';
    final group = object(root['Screen Mode Q-Links'], mode);
    only(group, mode, const {'version', 'map'});
    version(group, mode, 4);
    final rows = <_Position, String>{};
    for (final (i, value) in array(group['map'], '$mode.map').indexed) {
      final path = '$mode.map[$i]';
      final row = object(value, path);
      only(row, path, const {'Tab', 'SubTab', 'Bank Direction', 'Q-Links'});
      addPosition(rows, row['Tab'], row['SubTab'], 1, path);
      if (!qlinkDirections.contains(row['Bank Direction'])) {
        error('$path.Bank Direction', 'Invalid bank direction');
      }
      slots(row['Q-Links'], '$path.Q-Links');
    }
    for (final entry in screens.entries) {
      if (!rows.containsKey(entry.key)) error(entry.value, 'Missing Q-Link row for this screen');
    }
    for (final entry in rows.entries) {
      if (!screens.containsKey(entry.key)) error(entry.value, 'Q-Link row has no matching screen');
    }
  }

  void tui(Json document) {
    const path = 'TUI.json.pageData';
    only(document, 'TUI.json', const {'pageData'});
    final page = object(document['pageData'], path);
    only(page, path, const {
      'version',
      'componentDefinitions',
      'replacementStrings',
      'info',
      'tabs',
    });
    info(page, path);
    version(page, path, 1);
    for (final (i, item) in array(page['replacementStrings'], '$path.replacementStrings').indexed) {
      final location = '$path.replacementStrings[$i]';
      final row = object(item, location);
      final key = row['key'];
      if (key is! String || !_parameter.hasMatch(key)) {
        error('$location.key', 'Expected a direct parameter');
      } else {
        binding(key, '$location.key');
      }
      final values = array(row['value'], '$location.value');
      if (values.isEmpty || values.any((v) => v is! String)) {
        error('$location.value', 'Expected at least one choice, all strings');
      }
    }
    const defs = '$path.componentDefinitions';
    final holder = object(page['componentDefinitions'], defs);
    only(holder, defs, const {'version', 'importFiles', 'localComponentDefinitions'});
    version(holder, defs, 2);
    if (array(holder['importFiles'], '$defs.importFiles').isNotEmpty) {
      error('$defs.importFiles', 'Invalid component import list');
    }
    const local = '$defs.localComponentDefinitions';
    for (final (i, item) in array(holder['localComponentDefinitions'], local).indexed) {
      final row = object(item, '$local[$i]');
      final name = row['key'];
      if (name is! String || name.isEmpty || definitions.containsKey(name)) {
        error('$local[$i].key', 'Missing or duplicate component name');
        continue;
      }
      if (builtinTypes.contains(name)) {
        error('$local[$i].key', 'Definition shadows built-in widget $name');
        continue;
      }
      definitions[name] = object(row['value'], '$local[$i].value');
    }

    // Validate every definition once, including unused ones. Never expand repeats.
    final edges = <String, Set<String>>{};
    for (final entry in definitions.entries) {
      edges[entry.key] = components(entry.value, '$local[${entry.key}]');
    }
    final depths = <String, int>{};
    final active = <String>{};
    int visit(String name) {
      final cached = depths[name];
      if (cached != null) return cached;
      if (active.length >= 64 || !active.add(name)) {
        error('$local[$name]', 'Cyclic or too deeply nested component');
        return 0;
      }
      var depth = 1;
      for (final child in edges[name]!) {
        final next = 1 + visit(child);
        if (next > depth) depth = next;
      }
      active.remove(name);
      if (depth > 64) error('$local[$name]', 'Component depth exceeds 64');
      return depths[name] = depth;
    }

    for (final name in edges.keys) {
      visit(name);
    }

    final tabs = array(page['tabs'], '$path.tabs');
    if (tabs.isEmpty) error('$path.tabs', 'Expected at least one screen');
    for (final (i, value) in tabs.indexed) {
      final where = '$path.tabs[$i]';
      final tab = object(value, where);
      version(tab, where, 1);
      addPosition(screens, tab['fnKeyIndex'], tab['fnKeySubIndex'], 0, where);
      final name = tab['tabName'];
      if (name is! String || name.isEmpty) error('$where.tabName', 'Expected a screen name');
      for (final (j, rect) in array(tab['qlinkBoundsData'], '$where.qlinkBoundsData').indexed) {
        rectangle(rect, '$where.qlinkBoundsData[$j]');
      }
      components(
        object(tab['componentDefinition'], '$where.componentDefinition'),
        '$where.componentDefinition',
      );
    }
  }

  Set<String> components(Json definition, String path) {
    final children = <String>{};
    final defVersion = definition['version'];
    if (defVersion is! int || defVersion < 1 || defVersion > 4) {
      error('$path.version', 'Expected version 1, 2, 3 or 4');
    }
    if (definition.containsKey('repeats')) {
      final count = definition['repeats'];
      if (defVersion is! int || defVersion < 3 || count is! int || count < 1 || count > 20000) {
        error('$path.repeats', 'Repeats require version 3 or 4 and an integer count from 1 to 20000');
      }
    }
    if (definition.containsKey('hideQLinkBounds') && definition['hideQLinkBounds'] is! bool) {
      error('$path.hideQLinkBounds', 'Expected a boolean');
    }
    if (defVersion != 1 || definition.containsKey('actions')) {
      actions(definition['actions'], '$path.actions');
    }
    final background = object(definition['backgroundData'], '$path.backgroundData');
    version(background, '$path.backgroundData', 1);
    for (final state in ['focussed', 'unfocussed']) {
      final location = '$path.backgroundData.$state';
      final image = object(background[state], location);
      version(image, location, 1);
      final colour = image['colour'];
      if (colour is! String || !_colour.hasMatch(colour)) {
        error('$location.colour', 'Expected AARRGGBB colour');
      }
      if (!image.containsKey('image')) error('$location.image', 'Missing background image field');
      pictures(image, location);
    }
    for (final flag in ['ignoreMousePresses', 'disableCoarseDataWheel']) {
      if (defVersion == 1 && !definition.containsKey(flag)) continue;
      if (definition[flag] is! bool) error('$path.$flag', 'Expected a boolean');
    }
    for (final (i, value) in array(definition['componentsData'], '$path.componentsData').indexed) {
      final where = '$path.componentsData[$i]';
      final entry = object(value, where);
      only(entry, where, const {'version', 'componentData', 'handle remapping', 'bounds'});
      final entryVersion = entry['version'];
      if (entryVersion != 1 && entryVersion != 2) {
        error('$where.version', 'Expected version 1 or 2');
      }
      final bounds = object(entry['bounds'], '$where.bounds');
      rectangle(bounds['bounds'], '$where.bounds.bounds');
      const choices = {
        'boundsType': ['Absolute', 'Proportional'],
        'acceptsHWFocus': ['Yes', 'No', 'Children'],
        'showWhenDataModelInvalid': ['Show', 'Hide', 'HideOnInvalidName'],
        'whenVisible': ['Always', 'WhenFocussed', 'WhenNotFocussed'],
      };
      for (final choice in choices.entries) {
        if (!choice.value.contains(bounds[choice.key])) {
          error('$where.bounds.${choice.key}', 'Expected one of ${choice.value}');
        }
      }
      final handles = bounds['additionalInvalidatingHandles'];
      final boundsVersion = bounds['version'];
      if (boundsVersion != 1 && boundsVersion != 2) {
        error('$where.bounds.version', 'Expected version 1 or 2');
      }
      if ((boundsVersion == 2) != bounds.containsKey('additionalInvalidatingHandles')) {
        error(
          '$where.bounds.additionalInvalidatingHandles',
          'Only version 2 bounds require this array',
        );
      }
      if (bounds.containsKey('additionalInvalidatingHandles') &&
          (handles is! List || handles.any((h) => h is! String))) {
        error(
          '$where.bounds.additionalInvalidatingHandles',
          'Expected a flat array of handle strings',
        );
      }
      if (handles is List) {
        for (final (j, value) in handles.indexed) {
          if (value is String) binding(value, '$where.bounds.additionalInvalidatingHandles[$j]');
        }
      }
      final aliases = <String>{};
      if (entryVersion != 1 || entry.containsKey('handle remapping')) {
        final remap = object(entry['handle remapping'], '$where.handle remapping');
        only(remap, '$where.handle remapping', const {'version', 'map'});
        version(remap, '$where.handle remapping', 1);
        for (final (j, row) in array(remap['map'], '$where.handle remapping.map').indexed) {
          final location = '$where.handle remapping.map[$j]';
          final mapping = object(row, location);
          only(mapping, location, const {'key', 'value'});
          final key = mapping['key'];
          if (key is! String || key.isEmpty || !aliases.add(key)) {
            error('$location.key', 'Missing or duplicate alias');
          }
          binding(mapping['value'], '$location.value', wildcard: key is String && key.contains('*'));
        }
      }
      final cd = object(entry['componentData'], '$where.componentData');
      version(cd, '$where.componentData', 1);
      if (cd['name'] is! String) error('$where.componentData.name', 'Expected a component name');
      final type = cd['type'];
      final location = '$where.componentData.data';
      if (type is String && definitions.containsKey(type)) {
        children.add(type);
        if (aliases.isNotEmpty &&
            !aliases.contains('Data') &&
            bounds['showWhenDataModelInvalid'] == 'Hide') {
          error('$where.handle remapping.map', 'A hidden-on-invalid instance needs a Data alias');
        }
        if (cd.containsKey('data')) {
          final instance = object(cd['data'], location);
          version(instance, location, 1);
          binding(instance['handleName'], '$location.handleName');
        }
        continue;
      } else if (type is! String || !builtinTypes.contains(type)) {
        error('$where.componentData.type', 'Unknown component type $type');
      }
      final data = object(cd['data'], location);
      pictures(data, location);
      if (data['version'] is! int) error('$location.version', 'Expected an integer widget version');
      for (final key in data.keys) {
        if (key == 'handleName' || key.endsWith('Handle')) binding(data[key], '$location.$key');
      }
      if (data.containsKey('actions')) actions(data['actions'], '$location.actions', overlay: true);
      const requiredHandles = {
        'XYPad': ['xPositionHandle', 'yPositionHandle'],
        'Meter': ['peakHandle', 'rmsHandle', 'peakHoldHandle'],
        'Plotter': ['dataHandle'],
      };
      for (final field in requiredHandles[type] ?? const <String>[]) {
        if (!data.containsKey(field)) error('$location.$field', 'Missing widget handle');
      }
      if (const [
            'Button',
            'Label',
            'Slider',
            'Knob',
            'HaloDisplay',
            'Indicator',
            'ComboBox',
          ].contains(type) &&
          !data.containsKey('handleName')) {
        error('$location.handleName', 'Missing widget handle');
      }
      if (type == 'Label') {
        if (bounds['acceptsHWFocus'] != 'No') {
          error('$where.bounds.acceptsHWFocus', 'A label cannot take focus');
        }
        final text = data['type'] == 'Text';
        if (!const ['Text', 'Name', 'Value'].contains(data['type']) ||
            (text
                ? data['text'] is! String || data['handleName'] == ''
                : data.containsKey('text'))) {
          error(location, 'Only Text labels require text and a non-empty handle');
        }
        const order = ['version', 'textStyle', 'type', 'handleName', 'text'];
        if (data.keys.join('|') != order.take(text ? 5 : 4).join('|')) {
          error(location, 'Invalid SDK label key order');
        }
      }
      if (type == 'Button') {
        final id = data['buttonId'], count = data['numButtonsInGroup'];
        if (id is! int ||
            count is! int ||
            count < 1 ||
            (count == 1 ? id != 1 : id < 0 || id >= count)) {
          error(
            '$location.buttonId',
            'Expected integer buttonId 1 for a toggle or 0 to N-1 for a radio group',
          );
        }
      }
      if (type == 'Envelope' || type == 'EnvelopeOverlay' || type == 'HaloDisplay') {
        for (final key in ['lineWidth', 'handleLineWidth', 'handleLineWidthOnPressed']) {
          if (data.containsKey(key) && data[key] is! int) {
            error('$location.$key', 'Expected an integer token');
          }
        }
      }
    }
    return children;
  }
}
