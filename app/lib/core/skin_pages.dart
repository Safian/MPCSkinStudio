// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Screen structure: creating screens and restructuring tabs and screens as one transaction over the TUI and Q-Link
// files. Port of `create` and `restructure` of tools/reference/skin_screens.py for a skin of no known plugin.
import 'dart:math' as math;

import 'bridge_types.dart';
import 'lossless_json.dart';
import 'skin_document.dart';
import 'skin_files.dart';
import 'skin_store.dart';
import 'skin_structure.dart';

/// Each supplied document must be complete before adding screens.
(Obj, Obj?) _checkComplete(Object? tui, Object? qlinks) {
  final page = get(tui, 'pageData');
  if (get(get(page, 'info'), 'type') != 'CompleteDescription' ||
      (qlinks != null && get(get(qlinks, 'info'), 'type') != 'CompleteDescription')) {
    throw const CoreError('Adding screens requires CompleteDescription');
  }
  return (page as Obj, qlinks == null ? null : get(qlinks, 'Screen Mode Q-Links') as Obj);
}

bool _sameKeys(Map<dynamic, dynamic> map, Set<String> keys) =>
    map.length == keys.length && keys.every(map.containsKey);

bool _after(Object? a, Object? b, int x, int y) {
  final p = (a as num).toInt(), q = (b as num).toInt();
  return p > x || (p == x && q > y);
}

Future<Json> createScreens(
  SkinStore store,
  String source,
  String output,
  String expected,
  Object? screens, {
  bool front = false,
  bool generic = false,
}) async {
  final root = storePath(source);
  if (await revision(store, root) != expected) throw const CoreError('Stale document revision');
  if (screens is! List || screens.isEmpty || screens.length > 8) {
    throw const CoreError('Expected 1–8 new screens');
  }
  if (front) {
    if (screens.length != 1) throw const CoreError('Move one new tab to the front at a time.');
    await _navigationGate(store, root);
  }
  final factory = {
    for (final v in (await instanceFactory(store, root, generic: generic))['variants'] as List)
      '${v['tab']}|${v['screen']}|${v['index']}',
  };
  final originals = await screenDocuments(store, root);
  if (originals.isEmpty) throw const CoreError('A complete source layout is required');
  final positions = {for (final (t, s, _) in originals) (t, s)};
  final names = {for (final (_, _, t) in originals) (get(t, 'tabName') as String).toLowerCase()};
  final (baseTab, baseScreen, _) = originals.first;
  final base = await selectedScreen(store, root, baseTab, baseScreen);
  final rect =
      (await project(store, root, baseTab, baseScreen, generic: generic))['rect'] as List<double>;
  final width = rect[2], height = rect[3];
  final result = <Json>[];

  Future<void> generate(String stage) async {
    await copyResources(store, root, stage);
    if (await revision(store, stage) != expected) {
      throw const CoreError('Source changed during staging');
    }
    final tuiPath = storeJoin(stage, nativeFiles[0]), qPath = storeJoin(stage, nativeFiles[1]);
    final tui = await readDoc(store, tuiPath), qdoc = await readQLinks(store, qPath);
    final (page, qmap) = _checkComplete(tui, qdoc);
    final rows = qmap == null ? null : get(qmap, 'map') as List<Object?>;
    final tabs = get(page, 'tabs') as List<Object?>;
    for (final spec in screens) {
      if (spec is! Map || !_sameKeys(spec, {'name', 'tab', 'placements', 'qlinks'})) {
        throw const CoreError('Invalid new screen fields');
      }
      final name = spec['name'], tab = spec['tab'];
      if (name is! String ||
          name.trim().isEmpty ||
          name.trim().length > 64 ||
          name.runes.any((c) => c < 32) ||
          name != name.trim() ||
          names.contains(name.toLowerCase())) {
        throw const CoreError('Screen name must be unique and nonempty');
      }
      final latest = positions.map((e) => e.$1).reduce(math.max);
      if (tab is! int ||
          tab < 0 ||
          tab > latest + 1 ||
          (tab <= latest && !positions.any((e) => e.$1 == tab))) {
        throw const CoreError('Use an existing tab or append the next tab');
      }
      if (tab > 98) throw const CoreError('Tab index exceeds compiler limit');
      final inTab = [
        for (final (t, s) in positions)
          if (t == tab) s,
      ];
      final screen = (inTab.isEmpty ? -1 : inTab.reduce(math.max)) + 1;
      if (screen > 7) throw const CoreError('This tab already has eight screens');
      final t = deepCopy(base.tab) as Obj;
      replace(t, 'tabName', name);
      final cd = get(t, 'componentDefinition') as Obj;
      replace(cd, 'actions', <Object?>[]);
      if (has(t, 'qlinkBoundsData')) replace(t, 'qlinkBoundsData', <Object?>[]);
      // Preserve only the canonical list panel infrastructure, if present.
      final entries = get(cd, 'componentsData') as List<Object?>;
      final panel = [
        for (final e in entries)
          if (get(get(e, 'componentData'), 'type') == 'nativeListPanel') e,
      ];
      entries.clear();
      final placements = spec['placements'];
      if (placements is! List || placements.length > 64) {
        throw const CoreError('Expected at most 64 placements');
      }
      for (final placement in placements) {
        if (placement is! Map || !_sameKeys(placement, {'template', 'rect'})) {
          throw const CoreError('Invalid placement');
        }
        final ref = placement['template'];
        if (ref is! Map ||
            !_sameKeys(ref, {'tab', 'screen', 'index'}) ||
            ref.values.any((v) => v is! int) ||
            !factory.contains('${ref['tab']}|${ref['screen']}|${ref['index']}')) {
          throw const CoreError('Unknown factory variant');
        }
        final origin = await selectedScreen(store, root, ref['tab'] as int, ref['screen'] as int);
        final original = (get(
          get(origin.tab, 'componentDefinition'),
          'componentsData',
        ) as List)[ref['index'] as int];
        if (!canClone(original)) throw const CoreError('Protected factory variant');
        final entry = uniqueInstance(original as Obj, entries);
        final r = placement['rect'];
        if (r is! List ||
            r.length != 4 ||
            r.any((v) => v is! int) ||
            (r[2] as int) <= 0 ||
            (r[3] as int) <= 0) {
          throw const CoreError('Invalid placement rectangle');
        }
        final [x, y, w, h] = r.cast<int>();
        if (x < 0 || y < 0 || x + w > width || y + h > height) {
          throw const CoreError('Placement exceeds the native artboard');
        }
        replace(get(entry, 'bounds') as Obj, 'bounds', r.join(' '));
        entries.add(entry);
      }
      entries.addAll(panel);
      if (rows == null) {
        final assignments = spec['qlinks'];
        if (assignments is! List || assignments.isNotEmpty) {
          throw const CoreError('This skin has no Q-Links.json.');
        }
      } else {
        final q = deepCopy(base.q) as Obj;
        final links = get(q, 'Q-Links') as Obj;
        for (final pair in [...links.pairs]) {
          replace(links, pair.key, -1);
        }
        final assignments = spec['qlinks'];
        if (assignments is! List || assignments.length > links.length) {
          throw const CoreError('Invalid Q-Link assignments');
        }
        final slots = <int>{};
        for (final item in assignments) {
          if (item is! Map || !_sameKeys(item, {'slot', 'parameter'})) {
            throw const CoreError('Invalid Q-Link assignment');
          }
          final slot = item['slot'], parameter = item['parameter'];
          if (slot is! int ||
              slot < 1 ||
              slot > links.length ||
              slots.contains(slot) ||
              parameter is! int ||
              (parameter != -1 && (parameter < 0 || parameter >= plainCount))) {
            throw const CoreError('Invalid Q-Link assignment');
          }
          slots.add(slot);
          replace(links, 'Q-Link $slot', parameter);
        }
        replace(q, 'Tab', tab + 1);
        replace(q, 'SubTab', screen + 1);
        var qi = rows.indexWhere(
          (old) => _after(get(old, 'Tab'), get(old, 'SubTab'), tab + 1, screen + 1),
        );
        if (qi < 0) qi = rows.length;
        rows.insert(qi, q);
      }
      replace(t, 'fnKeyIndex', tab);
      replace(t, 'fnKeySubIndex', screen);
      // Insert after the preceding positions; never reorder an existing occurrence or change its function-key identity.
      var ti = tabs.indexWhere(
        (old) => _after(get(old, 'fnKeyIndex'), get(old, 'fnKeySubIndex'), tab, screen),
      );
      if (ti < 0) ti = tabs.length;
      tabs.insert(ti, t);
      positions.add((tab, screen));
      names.add(name.toLowerCase());
      result.add({'tab': tab, 'screen': screen, 'name': name});
    }
    if (front) {
      final last = result.single['tab'] as int;
      if (result.single['screen'] != 0 || last <= baseTab || positions.any((e) => e.$1 > last)) {
        throw const CoreError('A dashboard moved to the front must be a new tab.');
      }
      for (final item in tabs.cast<Obj>()) {
        final index = get(item, 'fnKeyIndex') as int;
        replace(item, 'fnKeyIndex', index == last ? 0 : index + 1);
      }
      tabs.insert(0, tabs.removeLast());
      if (rows != null) {
        for (final row in rows.cast<Obj>()) {
          final index = get(row, 'Tab') as int;
          replace(row, 'Tab', index == last + 1 ? 1 : index + 1);
        }
        rows.insert(0, rows.removeLast());
      }
      result.single['tab'] = 0;
    }
    await writeDoc(store, tuiPath, tui);
    if (qdoc != null) await writeDoc(store, qPath, qdoc);
  }

  await publish(store, output, root, generate);
  return {
    'output': storePath(output),
    'revision': await revision(store, output),
    'baseRevision': expected,
    'screens': result,
    'diagnostics': <Json>[],
    'installable': false,
  };
}

/// The plugin may own navigation; positional handles make a restructuring unsafe.
Future<void> _navigationGate(SkinStore store, String root) async {
  final merged = await loadSkinTui(store, storeJoin(root, nativeFiles[0]), requireListed: false);
  final unsafe = walkValues(merged.page)
      .any((v) => v is String && RegExp(r'PageIndex |TabLimited/').hasMatch(v));
  if (merged.errors.isNotEmpty || unsafe) {
    throw const CoreError(
      'Page restructuring is unsafe for positional handles or actions; append instead',
    );
  }
}

// A position must identify at most one screen and one row before a map can safely be built.
void _checkPositions(List<Object?> tabs, List<Object?> rows) {
  void check(List<Object?> items, String x, String y, String kind) {
    final seen = <(int, int)>{};
    for (final item in items) {
      final a = get(item, x), b = get(item, y);
      if (a is! int || b is! int || !seen.add((a, b))) {
        throw CoreError('Invalid or duplicate $kind position: ($a, $b)');
      }
    }
  }

  check(tabs, 'fnKeyIndex', 'fnKeySubIndex', 'screen');
  check(rows, 'Tab', 'SubTab', 'Q-Link');
}

/// Reorder the layout and its Q-Link rows as one transaction: rename, remove, move a screen or a tab, move an instance.
Future<Json> restructure(
  SkinStore store,
  String source,
  String output,
  String expected,
  Object? operation,
) async {
  final root = storePath(source);
  await requireNative(store, root);
  if (await revision(store, root) != expected) throw const CoreError('Stale screen revision');
  await _navigationGate(store, root);
  const ops = {
    'renameScreen',
    'removeScreen',
    'moveScreen',
    'moveTab',
    'removeTab',
    'moveInstance',
  };
  if (operation is! Map || !ops.contains(operation['op'])) {
    throw const CoreError('Unsupported page edit');
  }
  final op = operation['op'] as String;
  final ti = operation['tab'], si = operation['screen'];
  if (ti is! int || si is! int || math.min(ti, si) < 0) {
    throw const CoreError('Invalid source position');
  }
  final result = <Json>[];

  Future<void> generate(String stage) async {
    await copyResources(store, root, stage);
    final tuiPath = storeJoin(stage, nativeFiles[0]), qPath = storeJoin(stage, nativeFiles[1]);
    final tui = await readDoc(store, tuiPath), qdoc = await readQLinks(store, qPath);
    final tabs = get(get(tui, 'pageData'), 'tabs') as List<Object?>;
    final qrows = qdoc == null
        ? <Object?>[]
        : get(get(qdoc, 'Screen Mode Q-Links'), 'map') as List<Object?>;
    _checkPositions(tabs, qrows);
    final mapping = {
      for (final q in qrows)
        '${(get(q, 'Tab') as num).toInt() - 1},${(get(q, 'SubTab') as num).toInt() - 1}': q as Obj,
    };
    final groups = <List<(Obj, Obj?)>>[];
    final tabIndices = {for (final t in tabs) (get(t, 'fnKeyIndex') as num).toInt()}.toList()
      ..sort();
    for (final tab in tabIndices) {
      final inTab = [
        for (final t in tabs)
          if (get(t, 'fnKeyIndex') == tab) t as Obj,
      ]..sort((a, b) => (get(a, 'fnKeySubIndex') as num).compareTo(get(b, 'fnKeySubIndex') as num));
      groups.add([
        for (final t in inTab) (t, mapping['$tab,${(get(t, 'fnKeySubIndex') as num).toInt()}']),
      ]);
    }
    if (ti >= groups.length || si >= groups[ti].length) throw const CoreError('Unknown screen');
    var selected = groups[ti][si];
    final first = selected;
    if (op == 'renameScreen') {
      final name = operation['name'];
      if (name is! String ||
          name.trim().isEmpty ||
          name.trim().length > 64 ||
          name != name.trim() ||
          name.runes.any((c) => c < 32) ||
          groups.any(
            (group) => group.any(
              (e) =>
                  (get(e.$1, 'tabName') as String).toLowerCase() == name.toLowerCase() &&
                  !identical(e.$1, first.$1),
            ),
          )) {
        throw const CoreError('Screen name must be unique and nonempty');
      }
      replace(first.$1, 'tabName', name);
    } else if (op == 'removeScreen') {
      groups[ti].removeAt(si);
    } else if (op == 'removeTab') {
      groups.removeAt(ti);
    } else if (op == 'moveTab') {
      final target = operation['targetTab'];
      if (target is! int || target < 0 || target >= groups.length) {
        throw const CoreError('Invalid target tab');
      }
      groups.insert(target, groups.removeAt(ti));
    } else {
      final target = operation['targetTab'], sub = operation['targetScreen'];
      if (target is! int ||
          sub is! int ||
          target < 0 ||
          target >= groups.length ||
          sub < 0 ||
          sub >= groups[target].length) {
        throw const CoreError('Invalid target screen');
      }
      final dest = groups[target][sub];
      if (op == 'moveScreen') {
        if (target != ti && groups[target].length >= 8) throw const CoreError('Target tab is full');
        groups[ti].removeAt(si);
        groups[target].insert(sub, first);
      } else {
        if (identical(first.$1, dest.$1)) throw const CoreError('Choose another screen');
        final entries =
            get(get(first.$1, 'componentDefinition'), 'componentsData') as List<Object?>;
        final index = operation['index'];
        if (index is! int || index < 0 || index >= entries.length || !canClone(entries[index])) {
          throw const CoreError('Protected or unknown instance');
        }
        final destEntries =
            get(get(dest.$1, 'componentDefinition'), 'componentsData') as List<Object?>;
        var entry = entries[index] as Obj;
        final taken = get(get(entry, 'componentData'), 'name');
        if (destEntries.any((item) => get(get(item, 'componentData'), 'name') == taken)) {
          entry = uniqueInstance(entry, destEntries);
        }
        destEntries.add(entry);
        entries.removeAt(index);
        selected = dest;
      }
    }
    final kept = groups.where((g) => g.isNotEmpty).toList();
    if (kept.isEmpty) throw const CoreError('Keep at least one screen');
    tabs.clear();
    qrows.clear();
    for (var tindex = 0; tindex < kept.length; tindex++) {
      for (var sindex = 0; sindex < kept[tindex].length; sindex++) {
        final (t, q) = kept[tindex][sindex];
        replace(t, 'fnKeyIndex', tindex);
        replace(t, 'fnKeySubIndex', sindex);
        tabs.add(t);
        if (q != null) {
          replace(q, 'Tab', tindex + 1);
          replace(q, 'SubTab', sindex + 1);
          qrows.add(q);
        }
        if (identical(t, selected.$1)) {
          result.add({'tab': tindex, 'screen': sindex, 'name': get(t, 'tabName')});
        }
      }
    }
    await writeDoc(store, tuiPath, tui);
    if (qdoc != null) await writeDoc(store, qPath, qdoc);
  }

  await publish(store, output, root, generate);
  return {
    'output': storePath(output),
    'revision': await revision(store, output),
    'screens': result,
    'installable': false,
  };
}

const maxScreensPerTab = 8;

/// Bring an imported native skin into the editor's tab/screen split (port of `normalise_layout` of skin_screens.py):
/// screens in order with contiguous indices, at most [maxScreensPerTab] per tab (a longer tab continues in a new one),
/// exactly one Q-Link row per screen. A skin that already fits, or whose actions depend on screen positions, is left alone.
Future<String> normaliseLayout(SkinStore store, String skin) async {
  final root = storePath(skin);
  final tuiPath = storeJoin(root, nativeFiles[0]), qPath = storeJoin(root, nativeFiles[1]);
  if (await store.read(tuiPath) == null) return 'not a native skin';
  final tui = await readDoc(store, tuiPath);
  final tabs = get(get(tui, 'pageData'), 'tabs') as List<Object?>;
  if (tabs.isEmpty) return 'no screens';
  final hasQ = await store.read(qPath) != null;
  final qdoc = hasQ ? await readDoc(store, qPath) : null;
  final qrows = hasQ ? get(get(qdoc, 'Screen Mode Q-Links'), 'map') as List<Object?> : <Object?>[];
  _checkPositions(tabs, qrows);
  int num_(Object? t, String key) => (get(t, key) as num).toInt();
  final order = List<int>.generate(tabs.length, (i) => i)
    ..sort((a, b) {
      final c = num_(tabs[a], 'fnKeyIndex').compareTo(num_(tabs[b], 'fnKeyIndex'));
      if (c != 0) return c;
      final d = num_(tabs[a], 'fnKeySubIndex').compareTo(num_(tabs[b], 'fnKeySubIndex'));
      return d != 0 ? d : a.compareTo(b);
    });
  final groups = <(int, List<int>)>[];
  for (final i in order) {
    if (groups.isNotEmpty && groups.last.$1 == num_(tabs[i], 'fnKeyIndex')) {
      groups.last.$2.add(i);
    } else {
      groups.add((num_(tabs[i], 'fnKeyIndex'), [i]));
    }
  }
  final placed = <List<int>>[
    for (final g in groups)
      for (var start = 0; start < g.$2.length; start += maxScreensPerTab)
        g.$2.sublist(start, math.min(start + maxScreensPerTab, g.$2.length)),
  ];
  final mapping = {
    for (final q in qrows) '${num_(q, 'Tab') - 1},${num_(q, 'SubTab') - 1}': q as Obj,
  };
  final target = <int, (int, int)>{
    for (var t = 0; t < placed.length; t++)
      for (var s = 0; s < placed[t].length; s++) placed[t][s]: (t, s),
  };
  final wanted = {for (final e in target.values) '${e.$1},${e.$2}'};
  final inOrder = [for (var i = 0; i < tabs.length; i++) i].every(
    (i) =>
        order[i] == i && target[i] == (num_(tabs[i], 'fnKeyIndex'), num_(tabs[i], 'fnKeySubIndex')),
  );
  final rowsOk =
      !hasQ ||
      (mapping.length == qrows.length &&
          mapping.length == wanted.length &&
          mapping.keys.every(wanted.contains));
  if (inOrder && rowsOk) return "already in the editor's tab/screen split";
  try {
    await _navigationGate(store, root);
  } on CoreError {
    return 'left as imported: its actions depend on screen positions';
  }
  final sample = qrows.isEmpty ? null : qrows.first as Obj;
  final newTabs = <Object?>[], newRows = <Object?>[];
  for (var t = 0; t < placed.length; t++) {
    for (var s = 0; s < placed[t].length; s++) {
      final tab = tabs[placed[t][s]] as Obj;
      final old = '${num_(tab, 'fnKeyIndex')},${num_(tab, 'fnKeySubIndex')}';
      replace(tab, 'fnKeyIndex', t);
      replace(tab, 'fnKeySubIndex', s);
      newTabs.add(tab);
      if (!hasQ) continue;
      var row = mapping[old];
      if (row == null) {
        row = sample == null
            ? fromPlain({
                'Tab': t + 1,
                'SubTab': s + 1,
                'Bank Direction': 'Row',
                'Q-Links': {for (var n = 1; n <= 16; n++) 'Q-Link $n': -1},
              }) as Obj
            : deepCopy(sample) as Obj;
        if (sample != null) {
          final links = get(row, 'Q-Links') as Obj;
          for (var n = 1; n <= 16; n++) {
            replace(links, 'Q-Link $n', -1);
          }
        }
      }
      replace(row, 'Tab', t + 1);
      replace(row, 'SubTab', s + 1);
      newRows.add(row);
    }
  }
  tabs
    ..clear()
    ..addAll(newTabs);
  if (hasQ) {
    qrows
      ..clear()
      ..addAll(newRows);
    if (qdoc != null) await writeDoc(store, qPath, qdoc);
  }
  await writeDoc(store, tuiPath, tui);
  return '${newTabs.length} screens on ${placed.length} tabs';
}
