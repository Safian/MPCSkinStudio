// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Revisioned reading of a skin in the native layout: the screens, the reusable component variants and the
// preview projection. Port of tools/reference/skin_document.py for a skin of no known plugin (plain mode):
// `selected`, `instance_factory`, `project`, `definition_catalogue`. Nothing plugin-specific is read.
import 'dart:math' as math;

import 'bridge_types.dart';
import 'lossless_json.dart';
import 'skin_files.dart';
import 'skin_store.dart';
import 'skin_structure.dart';

part 'shared_dials.dart';

final protectedName = RegExp(r'marker|sentinel|overlay instance', caseSensitive: false);

const generatedComponentPrefix = 'StudioGroup_';
final generatedComponentIdentifier = RegExp(
  '^$generatedComponentPrefix'
  r'\d+(?:(?:_own| copy )\d+)*$',
);

/// The screen `tab`/`screen` of a document: its TUI entry and Q-Link row, with the files they live in.
class Selected {
  Selected(this.path, this.doc, this.tab, this.qpath, this.qdoc, this.q);
  final String path;
  final Obj doc;
  final Obj tab;
  final String qpath;
  final Obj? qdoc;
  final Obj? q;
}

Future<Selected> selectedScreen(SkinStore store, String source, int tab, int screen) async {
  if (tab < 0 || screen < 0) throw const CoreError('Invalid screen position');
  final root = storePath(source);
  await requireNative(store, root);
  final path = storeJoin(root, nativeFiles[0]), qpath = storeJoin(root, nativeFiles[1]);
  final doc = await readDoc(store, path) as Obj;
  final qdoc = await readQLinks(store, qpath);
  final tabs = get(get(doc, 'pageData'), 'tabs') as List;
  final matches = [
    for (final t in tabs)
      if (get(t, 'fnKeyIndex') == tab && get(t, 'fnKeySubIndex') == screen) t as Obj,
  ];
  if (matches.length != 1) throw const CoreError('Missing or ambiguous screen.');
  if (qdoc == null) return Selected(path, doc, matches.single, qpath, null, null);
  final rows = get(get(qdoc, 'Screen Mode Q-Links'), 'map') as List;
  final qmatches = [
    for (final r in rows)
      if (get(r, 'Tab') == tab + 1 && get(r, 'SubTab') == screen + 1) r as Obj,
  ];
  if (qmatches.length == 1) {
    return Selected(path, doc, matches.single, qpath, qdoc, qmatches.single);
  }
  throw const CoreError('Missing or ambiguous screen/Q-Link row');
}

/// (tab, screen, TUI entry) of every screen, in file order.
Future<List<(int, int, Obj)>> screenDocuments(SkinStore store, String source) async {
  final root = storePath(source);
  await requireNative(store, root);
  final doc = await readDoc(store, storeJoin(root, nativeFiles[0]));
  return [
    for (final t in get(get(doc, 'pageData'), 'tabs') as List)
      ((get(t, 'fnKeyIndex') as num).toInt(), (get(t, 'fnKeySubIndex') as num).toInt(), t as Obj),
  ];
}

/// An entry may be cloned and edited when it is an absolute, unprotected instance (no owner rules apply to a plain skin).
bool canClone(Object? entry) {
  final data = get(entry, 'componentData');
  return get(get(entry, 'bounds'), 'boundsType') == 'Absolute' &&
      !protectedName.hasMatch(get(data, 'name') as String);
}

bool canClonePlain(Map<String, dynamic> entry) {
  final data = entry['componentData'] as Map<String, dynamic>;
  return (entry['bounds'] as Map<String, dynamic>)['boundsType'] == 'Absolute' &&
      !protectedName.hasMatch(data['name'] as String);
}

Obj uniqueInstance(Obj entry, List<Object?> entries) {
  final copy = deepCopy(entry) as Obj;
  final data = get(copy, 'componentData') as Obj;
  final base = get(data, 'name') as String;
  final used = {for (final item in entries) get(get(item, 'componentData'), 'name') as String};
  var number = 1;
  var name = '$base copy $number';
  while (used.contains(name)) {
    number++;
    name = '$base copy $number';
  }
  replace(data, 'name', name);
  return copy;
}

Future<Json> copyInstance(
  SkinStore store,
  String source,
  String expected,
  int tab,
  int screen,
  int index,
) async {
  final (rev, snapshot) = await documentSnapshot(store, source);
  if (rev != expected) throw const CoreError('Stale document revision');
  final selection = await selectedScreen(snapshot, source, tab, screen);
  final entries = get(get(selection.tab, 'componentDefinition'), 'componentsData') as List;
  if (index < 0 || index >= entries.length || !canClone(entries[index])) {
    throw const CoreError('Choose an editable layer to copy.');
  }
  final entry = entries[index];
  final component = get(entry, 'componentData');
  return {'entry': dumps(entry), 'name': get(component, 'name'), 'type': get(component, 'type')};
}

Future<Json> inspect(SkinStore store, String source) async {
  final root = storePath(source);
  final (rev, snapshot) = await documentSnapshot(store, root);
  await requireNative(snapshot, root);
  final tabs = get(
    get(await readDoc(snapshot, storeJoin(root, nativeFiles[0])), 'pageData'),
    'tabs',
  ) as List;
  return {
    'format': 'native',
    'screens': [
      for (final t in tabs)
        {
          'name': get(t, 'tabName'),
          'tab': (get(t, 'fnKeyIndex') as num).toInt(),
          'screen': (get(t, 'fnKeySubIndex') as num).toInt(),
        },
    ],
    'revision': rev,
  };
}

/// Discover the reusable native instance variants, with their source identity.
Future<Json> instanceFactory(SkinStore store, String source, {bool generic = false}) async {
  final root = storePath(source);
  final (rev, snapshot) = await documentSnapshot(store, root);
  final variants = <String, Json>{};
  for (final (ti, si, tab) in await screenDocuments(snapshot, root)) {
    final entries = get(get(tab, 'componentDefinition'), 'componentsData') as List;
    for (var index = 0; index < entries.length; index++) {
      final entry = entries[index];
      if (!canClone(entry)) continue;
      final data = get(entry, 'componentData');
      final rect = parseRect(get(get(entry, 'bounds'), 'bounds') as String);
      if (rect.length != 4 || !rect.every((v) => v.isFinite) || math.min(rect[2], rect[3]) <= 0) {
        continue;
      }
      final kind = get(data, 'type') as String;
      final shape = '$kind|${rect[2]}|${rect[3]}';
      final key = generic ? '$shape|$ti|$si|$index' : shape;
      final fields = generic && has(data, 'data') ? get(data, 'data') : null;
      variants.putIfAbsent(
        key,
        () => {
          'type': kind,
          'name': get(data, 'name'),
          'tab': ti,
          'screen': si,
          'index': index,
          'page': get(tab, 'tabName'),
          'rect': List<double>.of(rect),
          'revision': rev,
          if (generic) ...{
            'bindings': has(entry, 'handle remapping')
                ? plain(get(entry, 'handle remapping'))
                : <String, dynamic>{},
            'handle': has(fields, 'handleName') ? get(fields, 'handleName') : null,
          },
        },
      );
    }
  }
  final rows = variants.values.toList()
    ..sort((a, b) {
      final byType = (a['type'] as String).compareTo(b['type'] as String);
      if (byType != 0) return byType;
      final wa = (a['rect'] as List<double>), wb = (b['rect'] as List<double>);
      final byWidth = wa[2].compareTo(wb[2]);
      if (byWidth != 0) return byWidth;
      final byHeight = wa[3].compareTo(wb[3]);
      if (byHeight != 0 || !generic) return byHeight;
      for (final key in const ['tab', 'screen', 'index']) {
        final order = (a[key] as int).compareTo(b[key] as int);
        if (order != 0) return order;
      }
      return 0;
    });
  return {'revision': rev, 'variants': rows};
}

final _parameterHandle = RegExp(r'^(?:WithName\[(.*)\]/)?Parameter (\d+)$');

int? directParameter(Object? handle) {
  if (handle is! String) return null;
  final match = _parameterHandle.firstMatch(handle);
  return match == null ? null : int.tryParse(match[2]!);
}

/// WithName changes the local caption only. The underlying parameter is
/// still used for values, replacement strings, Q-Links and preview gestures.
String? nativeCaption(Object? handle) => handle is String
    ? RegExp(r'^WithName\[(.*)\]/(?:Data|Parameter \d+)$').firstMatch(handle)?.group(1)
    : null;

Json? _labelSpec(
  String kind,
  Json data,
  String? resolved,
  int? parameter,
  List<dynamic>? replacement,
) {
  if (parameter == null || (kind != 'Label' && kind != 'ComboBox')) return null;
  if (kind == 'Label' && data['type'] == 'Name') {
    final caption = nativeCaption(resolved);
    if (caption == null || caption.isEmpty) return null;
    return {'kind': 'Name', 'parameter': parameter, 'text': caption};
  }
  if (kind != 'ComboBox' && data['type'] != 'Value') return null;
  if (replacement == null || replacement.isEmpty) return null;
  return {
    'kind': 'Value',
    'parameter': parameter,
    'min': 0,
    'max': replacement.length - 1,
    'scale': 'stepped',
    'choices': replacement,
  };
}

/// The preview form of a visibility handle: a plugin parameter or a UI-local state, with the steps that show the control.
Json? previewGate(String expression) {
  final indexed = RegExp(r'^IndexedEnabling/(\d+)/(\d+)/(?:Parameter (\d+)|(Local/\d+/\w+))$')
      .firstMatch(expression);
  final ranged = RegExp(r'^RangedEnabling/(\d+)/(\d+)/(\d+)/(?:Parameter (\d+)|(Local/\d+/\w+))$')
      .firstMatch(expression);
  int lo, hi, steps;
  String? param, local;
  if (indexed != null) {
    lo = int.parse(indexed[1]!);
    steps = int.parse(indexed[2]!);
    hi = lo;
    param = indexed[3];
    local = indexed[4];
  } else if (ranged != null) {
    lo = int.parse(ranged[1]!);
    hi = int.parse(ranged[2]!);
    steps = int.parse(ranged[3]!);
    param = ranged[4];
    local = ranged[5];
  } else {
    return null;
  }
  if (steps < 1 || lo < 0 || !(lo <= hi && hi < steps)) return null;
  return {
    if (param != null) 'parameter': int.parse(param) else 'local': local,
    'min': lo,
    'max': hi,
    'steps': steps,
  };
}

List<double> nativeArtboard(Map<String, dynamic> tabData) {
  final initial = tabData['initialSize'];
  return initial is String ? parseRect(initial) : [0, 0, 1280, 628];
}

Map<String, int> definitionUses(Json page, Map<String, Json> definitions) {
  // Direct references in native tabs and definitions, without recursively inflating counts for repeated instances.
  final uses = <String, int>{};
  void count(String name) => uses[name] = (uses[name] ?? 0) + 1;
  for (final definition in [
    ...definitions.values,
    for (final t in page['tabs'] as List)
      (t as Map<String, dynamic>)['componentDefinition'] as Map<String, dynamic>,
  ]) {
    for (final entry in (definition['componentsData'] as List? ?? const [])) {
      final kindName =
          ((entry as Map<String, dynamic>)['componentData'] as Map<String, dynamic>?)?['type'];
      count('$kindName');
      if (kindName is String &&
          kindName.contains(' ') &&
          definitions.containsKey(kindName.split(' ').last)) {
        count(kindName.split(' ').last); // "NativeActive foo" instances use definition foo
      }
    }
  }
  return uses;
}

Map<String, Obj> localDialDefinitions(Obj doc) => {
  for (final item in get(
    get(get(doc, 'pageData'), 'componentDefinitions'),
    'localComponentDefinitions',
  ) as List)
    if (generatedComponentIdentifier.hasMatch(get(item, 'key') as String))
      get(item, 'key') as String: get(item, 'value') as Obj,
};

/// Protect custom backgrounds, including those present in only one focus state.
bool hasEmptyBackground(Object? tab) {
  if (!has(tab, 'componentDefinition')) return false;
  final definition = get(tab, 'componentDefinition');
  if (!has(definition, 'backgroundData')) return false;
  final background = get(definition, 'backgroundData');
  for (final state in const ['focussed', 'unfocussed']) {
    if (!has(background, state)) return false;
    final block = get(background, state);
    if (!has(block, 'image') || get(block, 'image') != '') return false;
  }
  return true;
}

/// The preview projection of one screen: every node with its resolved geometry, handles and gates.
Future<Json> project(
  SkinStore store,
  String source,
  int tab,
  int screen, {
  bool generic = false,
}) async {
  final root = storePath(source);
  final (rev, snapshot) = await documentSnapshot(store, root);
  final selection = await selectedScreen(snapshot, root, tab, screen);
  final merged = await loadSkinTui(
    snapshot,
    selection.path,
    parsedTui: selection.doc,
    requireListed: !generic,
  );
  merged.throwFirst();
  final page = merged.page;
  final sources = merged.sources;
  final definitions = <String, Map<String, dynamic>>{};
  for (final definition
      in (page['componentDefinitions'] as Map<String, dynamic>)['localComponentDefinitions']
          as List) {
    final name = (definition as Map<String, dynamic>)['key'] as String;
    if (definitions.containsKey(name)) throw CoreError('Duplicate definition $name');
    definitions[name] = definition['value'] as Map<String, dynamic>;
  }
  final choices = <String, List<dynamic>>{};
  for (final row in (page['replacementStrings'] as List? ?? const [])) {
    if (row is Map && row['value'] is List) choices[row['key'] as String] = row['value'] as List;
  }
  final uses = definitionUses(page, definitions);
  final tabData = plain(selection.tab) as Map<String, dynamic>;
  final rect = nativeArtboard(tabData);
  final topEntries = get(get(selection.tab, 'componentDefinition'), 'componentsData') as List;
  final nodes = <Json>[];
  final linkable = matchingDials(topEntries, localDialDefinitions(selection.doc), uses);
  bool topEditable(int owner) => canClone(topEntries[owner]);

  void walk(
    List<dynamic> entries,
    List<double> parent,
    List<String> stack,
    List<List<(String, String)>> remaps,
    List<String> gates,
    String prefix, {
    int? topIndex,
    int? repeat,
    int base = 0,
  }) {
    for (var index = 0; index < entries.length; index++) {
      final entry = entries[index] as Map<String, dynamic>;
      if (nodes.length >= 20000) throw const CoreError('Expanded preview node budget exceeded');
      final cd = entry['componentData'] as Map<String, dynamic>,
          bounds = entry['bounds'] as Map<String, dynamic>;
      final name = cd['name'] as String, kind = cd['type'] as String;
      final box = resolveRect(parent, bounds);
      if (box.length != 4 || !box.every((v) => v.isFinite)) {
        throw const CoreError('Invalid preview bounds');
      }
      final nodeId = '$prefix/$index';
      final rmap = [
        for (final m
            in (((entry['handle remapping'] as Map<String, dynamic>?)?['map']) as List? ??
                const []))
          ((m as Map<String, dynamic>)['key'] as String, m['value'] as String),
      ];
      String increment(String value) => repeat != null ? applyIncrement(value, repeat) : value;
      final remap = [
        ...remaps,
        [for (final (k, v) in rmap) (k, increment(v))],
      ];
      final allGates = [
        ...gates,
        for (final g in (bounds['additionalInvalidatingHandles'] as List? ?? const []))
          applyRemap(increment(g as String), remap),
      ];
      final data = (cd['data'] as Map<String, dynamic>?) ?? <String, dynamic>{};
      final fontHeight =
          (((data['textStyle'] as Map<String, dynamic>?)?['font'])
              as Map<String, dynamic>?)?['height'];
      final fontEm = fontHeight is num ? fontHeight / fontHeightPerEm : null;
      final handle = data['handleName'];
      final resolved = handle is String ? applyRemap(increment(handle), remap) : null;
      final parameter = directParameter(resolved);
      final replacement =
          choices[resolved] ?? (parameter == null ? null : choices['Parameter $parameter']);
      final previewGates = [for (final g in allGates) previewGate(g)];
      int? resolvedParameter(String key) {
        final value = data[key];
        return value is String ? directParameter(applyRemap(increment(value), remap)) : null;
      }

      final isTop = topIndex == null;
      final owner = isTop ? index : topIndex;
      // A child of a shared local definition: editing it changes every instance of that definition.
      final shared =
          !isTop &&
          definitions.containsKey(stack.last) &&
          bounds['boundsType'] == 'Absolute' &&
          !protectedName.hasMatch(name);
      final editableTop = isTop && topEditable(owner);
      nodes.add({
        'id': nodeId,
        'name': name,
        'type': kind,
        'rect': List<double>.of(box),
        'source': isTop ? nativeFiles[0] : (sources[stack.last] ?? nativeFiles[0]),
        'topIndex': owner,
        'editable': editableTop,
        'localRect': isTop || shared ? parseRect(bounds['bounds'] as String) : null,
        'definitionOwner': isTop ? null : stack.last,
        'definitionIndex': isTop ? null : base + index,
        'definitionEditable': shared,
        'definitionInstances': shared ? uses[stack.last] ?? 0 : null,
        'data': data,
        'bounds': bounds,
        'gates': allGates,
        'fontEm': fontEm,
        'directBindingEditable': false,
        'handle': resolved,
        'previewParameter': parameter,
        'labelSpec': _labelSpec(kind, data, resolved, parameter, replacement),
        'choices': kind == 'MenuOverlay' ? replacement : null,
        'previewMeterPeak': resolvedParameter('peakHandle'),
        'previewMeterRms': resolvedParameter('rmsHandle'),
        if (definitions[kind]?['actions'] case final List actions when actions.isNotEmpty)
          'previewActions': [
            for (final action in actions.whereType<Json>())
              if (action['handleName'] is String)
                {
                  ...action,
                  'resolved': applyRemap(increment(action['handleName'] as String), remap),
                },
          ],
        if (replacement != null && definitions.containsKey(kind)) 'previewOptions': replacement,
        'previewGates': [
          for (final g in previewGates)
            if (g != null) g,
        ],
        'unsupportedGates': previewGates.where((g) => g == null).length,
        'bindings': [
          for (final (k, v) in rmap)
            {
              'alias': k,
              'value': v,
              'editable': editableTop && RegExp(r'^Parameter [0-9]+$').hasMatch(v),
            },
        ],
        'definition': definitions.containsKey(kind) ? kind : null,
        'definitionSource': sources[kind],
        if (isTop && linkable.containsKey(index)) 'matchingDials': linkable[index],
        'definitionReferences': definitions.containsKey(kind) ? uses[kind] ?? 0 : null,
        'definitionBackground': definitions.containsKey(kind)
            ? definitions[kind]!['backgroundData']
            : null,
        'preview': definitions.containsKey(kind)
            ? 'group'
            : builtinTypes.contains(kind)
            ? 'native-primitive'
            : 'unsupported',
      });
      if (!definitions.containsKey(kind)) continue;
      if (stack.contains(kind) || stack.length >= 64) {
        throw CoreError('Cyclic/deep definition $kind');
      }
      final definition = definitions[kind]!;
      final children = (definition['componentsData'] as List? ?? const []);
      final reps = definition['repeats'];
      if (reps is int && reps > 0) {
        if (reps > 20000) throw const CoreError('Preview repeat budget exceeded');
        for (var r = 0; r < reps; r++) {
          for (var i = 0; i < children.length; i++) {
            final child = children[i] as Map<String, dynamic>;
            final cb = child['bounds'] as Map<String, dynamic>;
            final width = parseRect(cb['bounds'] as String)[2];
            final step = cb['boundsType'] == 'Proportional' ? width * box[2] : width;
            walk(
              [child],
              [box[0] + r * step, box[1], box[2], box[3]],
              [...stack, kind],
              remap,
              allGates,
              '$nodeId/repeat$r/$i',
              topIndex: owner,
              repeat: r,
              base: i,
            );
          }
        }
      } else {
        walk(children, box, [...stack, kind], remap, allGates, nodeId, topIndex: owner);
      }
    }
  }

  walk(
    ((tabData['componentDefinition'] as Map<String, dynamic>)['componentsData']) as List,
    rect,
    [],
    [],
    [],
    'root',
  );
  final overlays = <String, List<Json>>{};
  final overlayList = _overlayNames([tabData, ...definitions.values], definitions).toList()..sort();
  for (final name in overlayList) {
    final start = nodes.length;
    walk(
      (definitions[name]!['componentsData'] as List? ?? const []),
      rect,
      [name],
      [],
      [],
      'overlay:$name',
      topIndex: -1,
    );
    overlays[name] = nodes.sublist(start);
    nodes.removeRange(start, nodes.length);
  }
  final used = <int>{};
  for (final node in [...nodes, for (final rows in overlays.values) ...rows]) {
    for (final key in const ['previewParameter', 'previewMeterPeak', 'previewMeterRms']) {
      final value = node[key];
      if (value != null) used.add(value as int);
    }
    for (final g in node['previewGates'] as List) {
      if ((g as Map).containsKey('parameter')) used.add(g['parameter'] as int);
    }
  }
  final defaults = <String, double>{
    for (final index in (used.where((i) => i >= 0 && i < plainCount).toList()..sort()))
      '$index': 0.0,
  };
  return {
    'revision': rev,
    'tab': tab,
    'screen': screen,
    'name': get(selection.tab, 'tabName'),
    'rect': List<double>.of(rect),
    'assetRoot': root,
    'background': (tabData['componentDefinition'] as Map<String, dynamic>)['backgroundData'],
    'editablePage': true,
    'emptyBackgrounds': (get(get(selection.doc, 'pageData'), 'tabs') as List)
        .where(hasEmptyBackground)
        .length,
    'nodes': nodes,
    'overlays': overlays,
    'defaults': defaults,
    'qlinks': selection.q == null ? null : plain(selection.q),
    'qlinkDirections': selection.q == null ? const <String>[] : qlinkDirections,
    'palette': <String, dynamic>{},
    'fidelity': 'static-projection',
    'fixtureRegions': <dynamic>[],
  };
}

/// Definitions that a `Show Overlay` action opens; the host draws only what their skin art shows.
Set<String> _overlayNames(Object? value, Map<String, dynamic> definitions, [Set<String>? found]) {
  found ??= {};
  if (value is Map) {
    if (value['handler'] == 'Show Overlay' &&
        value['additionalData'] is String &&
        definitions.containsKey(value['additionalData'])) {
      found.add(value['additionalData'] as String);
    }
    for (final item in value.values) {
      _overlayNames(item, definitions, found);
    }
  } else if (value is List) {
    for (final item in value) {
      _overlayNames(item, definitions, found);
    }
  }
  return found;
}

/// Every shared component definition of the skin: name, source file, children and how many page instances use it.
Future<Json> definitionCatalogue(SkinStore store, String source) async {
  final root = storePath(source);
  final (rev, snapshot) = await documentSnapshot(store, root);
  await requireNative(snapshot, root);
  final merged = await loadSkinTui(snapshot, storeJoin(root, nativeFiles[0]), requireListed: true);
  merged.throwFirst();
  final used = <String, int>{};
  for (final tab in merged.page['tabs'] as List) {
    for (final entry in tab['componentDefinition']['componentsData'] as List) {
      final kind = entry['componentData']['type'] as String;
      used[kind] = (used[kind] ?? 0) + 1;
    }
  }
  final rows = <Json>[];
  for (final item
      in (merged.page['componentDefinitions'] as Map<String, dynamic>)['localComponentDefinitions']
          as List) {
    final key = (item as Map<String, dynamic>)['key'] as String;
    final children =
        ((item['value'] as Map<String, dynamic>)['componentsData'] as List? ?? const []);
    rows.add({
      'name': key,
      'file': merged.sources[key] ?? nativeFiles[0],
      'instances': used[key] ?? 0,
      'children': [
        for (final c in children)
          {
            'name': ((c as Map<String, dynamic>)['componentData'] as Map<String, dynamic>)['name'],
            'type': c['componentData']['type'],
            'bounds': (c['bounds'] as Map<String, dynamic>)['bounds'],
          },
      ],
    });
  }
  rows.sort((a, b) {
    final byUse = (b['instances'] as int).compareTo(a['instances'] as int);
    return byUse != 0 ? byUse : (a['name'] as String).compareTo(b['name'] as String);
  });
  return {'revision': rev, 'definitions': rows};
}

/// The plain parameter list: `Parameter 0` .. `Parameter 4095`, no name, range or block of any plugin.
List<Json> plainParameterRows() => [
  for (var i = 0; i < plainCount; i++)
    {
      'index': i,
      'block': 'plugin',
      'symbol': 'Parameter $i',
      'name': 'Parameter $i',
      'metadata': null,
    },
];

List<Json> resolveParameters(Json args, List<Json> rows) {
  if (!args.containsKey('indices')) return rows;
  final indices = args['indices'];
  if (indices is! List || indices.any((i) => i is! int || i < 0 || i >= rows.length)) {
    throw const CoreError('Unknown host parameter index');
  }
  return [for (final i in indices) rows[i as int]];
}
