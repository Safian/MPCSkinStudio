// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The MPC kit: the MPC's own widgets (SDK docs/ui-reference.md section 6, data in assets/sdk_widgets.json) and a
// new skin written from scratch. Port of tools/reference/skin_kit.py. Nothing here reads a plugin's skin.
import 'bridge_types.dart';
import 'lossless_json.dart';
import 'skin_files.dart';
import 'skin_store.dart';

/// One widget of the SDK widget list.
class SdkWidget {
  SdkWidget({
    required this.id,
    required this.group,
    required this.title,
    required this.note,
    required this.section,
    required this.status,
    required this.type,
    required this.width,
    required this.height,
    required this.radio,
    required this.focus,
    required this.whenVisible,
    required this.unbound,
    required this.handles,
    required this.data,
  });
  final String id, group, title, note, section, status, type, focus, whenVisible;
  final int width, height, radio;
  final bool unbound;
  final List<String>? handles;

  /// The documented example data, the shared text style already filled in.
  final Obj data;
}

/// The parsed widget list; [SdkKit.parse] reads the text of assets/sdk_widgets.json.
class SdkKit {
  SdkKit(this.widgets);
  final List<SdkWidget> widgets;

  factory SdkKit.parse(String text) {
    final doc = parseLossless(text);
    final style = get(doc, 'textStyle');
    final result = <SdkWidget>[];
    final ids = <String>{};
    for (final item in get(doc, 'widgets') as List) {
      final data = Obj();
      for (final pair in (get(item, 'data') as Obj).pairs) {
        data.pairs.add(
          Pair(
            pair.key,
            unraw(pair.value) == r'$textStyle' ? deepCopy(style) : deepCopy(pair.value),
            pair.keyRaw,
          ),
        );
      }
      final size = (get(item, 'size') as List).map((e) => unraw(e) as int).toList();
      final id = get(item, 'id');
      final radio = has(item, 'radio') ? get(item, 'radio') : 1;
      if (id is! String || id.trim().isEmpty || !ids.add(id)) {
        throw const CoreError('Missing or duplicate SDK widget ID');
      }
      if (size.length != 2 ||
          size.any((v) => v <= 0) ||
          radio is! int ||
          radio < 1 ||
          (radio > 1 && get(data, 'numButtonsInGroup') != radio)) {
        throw CoreError('Invalid size or radio group for SDK widget $id');
      }
      String str(String key, String fallback) =>
          has(item, key) ? get(item, key) as String : fallback;
      result.add(
        SdkWidget(
          id: id,
          group: get(item, 'group') as String,
          title: get(item, 'title') as String,
          note: get(item, 'note') as String,
          section: get(item, 'section') as String,
          status: get(item, 'status') as String,
          type: get(item, 'type') as String,
          width: size[0],
          height: size[1],
          radio: radio,
          focus: str('focus', 'No'),
          whenVisible: str('whenVisible', 'Always'),
          unbound: has(item, 'unbound') && get(item, 'unbound') == true,
          handles: has(item, 'handles')
              ? [for (final h in get(item, 'handles') as List) unraw(h) as String]
              : null,
          data: data,
        ),
      );
    }
    return SdkKit(result);
  }

  /// Local handle names of a widget that the entry's remapping binds to a host parameter.
  List<String> _aliases(SdkWidget item) {
    if (item.unbound) return [];
    final seen = <String>[];
    for (final key in item.handles ?? const ['handleName']) {
      final alias = has(item.data, key) ? get(item.data, key) : null;
      if (alias is String && alias != 'Invalid' && !seen.contains(alias)) seen.add(alias);
    }
    return seen;
  }

  /// New page entries for an SDK widget at [rect] (x, y, w, h). A radio group yields one button per choice, side by side.
  List<Obj> sdkEntries(String widgetId, Object? rect, Set<String> used, [Object? name]) {
    final matches = widgets.where((w) => w.id == widgetId);
    if (matches.isEmpty) throw const CoreError('Unknown base element');
    final item = matches.first;
    if (rect is! List ||
        rect.length != 4 ||
        rect.any((v) => v is! int) ||
        (rect[2] as int) <= 0 ||
        (rect[3] as int) <= 0) {
      throw const CoreError('Expected integer x/y/width/height with positive size');
    }
    final base = name is String && RegExp(r'^[A-Za-z0-9 ]{1,32}$').hasMatch(name)
        ? name
        : item.title.replaceAll(RegExp(r'[^A-Za-z0-9 ]'), '');
    final taken = {...used};
    final entries = <Obj>[];
    for (var step = 0; step < item.radio; step++) {
      var candidate = base;
      var number = 1;
      while (taken.contains(candidate)) {
        number++;
        candidate = '$base $number';
      }
      taken.add(candidate);
      final data = deepCopy(item.data) as Obj;
      if (item.radio > 1) {
        if (has(data, 'buttonId')) {
          replace(data, 'buttonId', step);
        } else {
          put(data, 'buttonId', step);
        }
      }
      final x = (rect[0] as int) + step * ((rect[2] as int) + 8);
      entries.add(
        fromPlain({
          'version': 2,
          'componentData': {'version': 1, 'name': candidate, 'type': item.type, 'data': data},
          'handle remapping': {
            'version': 1,
            'map': [
              for (final alias in _aliases(item)) {'key': alias, 'value': 'Parameter 0'},
            ],
          },
          'bounds': {
            'version': 2,
            'additionalInvalidatingHandles': [],
            'acceptsHWFocus': item.focus,
            'showWhenDataModelInvalid': 'Show',
            'whenVisible': item.whenVisible,
            'boundsType': 'Absolute',
            'bounds': '$x ${rect[1]} ${rect[2]} ${rect[3]}',
          },
        }) as Obj,
      );
    }
    return entries;
  }

  /// What the UI tab offers: the MPC's own widgets by group. Each item carries `template` for insertInstance and the node its thumbnail is drawn from.
  Json catalogue() {
    final groups = <String, List<Json>>{};
    for (final item in widgets) {
      groups.putIfAbsent(item.group, () => []).add({
        'id': 'sdk:${item.id}',
        'title': item.title,
        'note': item.note,
        'status': item.status,
        'section': item.section,
        'type': item.type,
        'size': [item.width, item.height],
        'radio': item.radio,
        'template': {'sdk': item.id},
        'aliases': _aliases(item),
        'nodes': [
          {
            'type': item.type,
            'rect': [0, 0, item.width, item.height],
            'data': plain(item.data),
            'preview': 'native-primitive',
            'handle': null,
          },
        ],
      });
    }
    return {
      'groups': [
        for (final e in groups.entries) {'title': e.key, 'items': e.value},
      ],
    };
  }
}

/// Writes an empty skin: `layout[i]` screens on tab i, named Screen 1..n. Two files (SDK ui-reference 3 and 8.1), no shared
/// definitions, no imports, no replacement strings, no pictures, every Q-Link unassigned (-1).
Future<Json> newSkin(SkinStore store, String output, {List<int> layout = const [1, 2]}) async {
  final root = storePath(output);
  if (await store.exists(root)) throw const CoreError('output already exists; use a new directory');
  Json background() => {'version': 1, 'colour': '00000000', 'image': ''};
  Json qlinks() => {for (var n = 1; n <= 16; n++) 'Q-Link $n': -1};
  final tabs = <Json>[], rows = <Json>[];
  var number = 0;
  for (var tab = 0; tab < layout.length; tab++) {
    for (var sub = 0; sub < layout[tab]; sub++) {
      number++;
      tabs.add({
        'version': 1,
        'tabName': 'Screen $number',
        'fnKeyIndex': tab,
        'fnKeySubIndex': sub,
        'componentDefinition': {
          'version': 2,
          'actions': [],
          'backgroundData': {'version': 1, 'focussed': background(), 'unfocussed': background()},
          'ignoreMousePresses': false,
          'disableCoarseDataWheel': false,
          'componentsData': [],
        },
        'qlinkBoundsData': [],
      });
      rows.add({'Tab': tab + 1, 'SubTab': sub + 1, 'Bank Direction': 'Row', 'Q-Links': qlinks()});
    }
  }
  Json info() => {'version': 1, 'type': 'CompleteDescription'};
  try {
    await writeDoc(store, storeJoin(root, nativeFiles[0]), {
      'pageData': {
        'version': 1,
        'componentDefinitions': {'version': 2, 'importFiles': [], 'localComponentDefinitions': []},
        'replacementStrings': [],
        'info': info(),
        'tabs': tabs,
      },
    });
    await writeDoc(store, storeJoin(root, nativeFiles[1]), {
      'version': 4,
      'info': info(),
      'Screen Mode Q-Links': {'version': 4, 'map': rows},
      'Program Mode Q-Links': qlinks(),
    });
  } catch (_) {
    await store.delete(root);
    rethrow;
  }
  return {'output': root, 'screens': number};
}
