// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
part of 'skin_document.dart';

/// Split a Studio dial into its visual template and per-instance handles.
/// Only the simple dial layouts produced by the Agent are eligible.
({Obj template, Obj mapping, String signature})? dialTemplate(Obj entry, Obj source) {
  final definition = deepCopy(source) as Obj;
  final parts = get(definition, 'componentsData') as List;
  if (parts.isEmpty ||
      parts.length > 3 ||
      !has(definition, 'actions') ||
      (get(definition, 'actions') as List).isNotEmpty ||
      has(definition, 'repeats')) {
    return null;
  }
  final handles = <String, String>{
    for (final m in get(get(entry, 'handle remapping'), 'map') as List)
      get(m, 'key') as String: get(m, 'value') as String,
  };
  String? caption, target;
  var knob = false, value = false;
  for (final part in parts) {
    final component = get(part, 'componentData') as Obj;
    if (!canClone(part) || !has(component, 'data')) return null;
    final data = get(component, 'data');
    if (data is! Obj || !has(data, 'handleName')) return null;
    final type = get(component, 'type');
    final rows = get(get(part, 'handle remapping'), 'map') as List;
    final role = type == 'Label' && has(data, 'type') ? get(data, 'type') : type;
    if (role == 'Text' && caption == null && !knob && rows.isEmpty) {
      caption = pop(data, 'text') as String;
      if (caption.isEmpty || caption.length > 40 || caption.contains(RegExp(r'[\[\]/]'))) {
        return null;
      }
      replace(data, 'type', 'Name');
      replace(data, 'handleName', 'Caption');
      replace(component, 'name', 'Caption');
      continue;
    }
    if (role == 'Knob' &&
        !knob &&
        const {'GenericNoLabel', 'FilmStrip'}.contains(get(data, 'knobType'))) {
      knob = true;
      replace(component, 'name', 'Dial');
    } else if (role == 'Value' && knob && !value) {
      value = true;
      replace(component, 'name', 'Value');
    } else {
      return null;
    }
    final handle = get(data, 'handleName');
    if (rows.isNotEmpty && (rows.length != 1 || get(rows.single, 'key') != handle)) return null;
    final resolved = handles[rows.isEmpty ? handle : get(rows.single, 'value')];
    if (resolved == null ||
        (resolved != 'Data' && directParameter(resolved) == null) ||
        (target != null && target != resolved)) {
      return null;
    }
    target = resolved;
    rows.clear();
    replace(data, 'handleName', 'Data');
  }
  if (!knob || target == null) return null;
  final mapping = fromPlain({
    'version': 1,
    'map': [
      {'key': 'Data', 'value': target},
      if (caption != null) {'key': 'Caption', 'value': 'WithName[$caption]/$target'},
    ],
  }) as Obj;
  return (template: definition, mapping: mapping, signature: dumps(definition));
}

/// Older Agent drafts contain independent groups with literal caption labels.
/// Offer linking only for matching, single-use local groups on this screen.
Map<int, List<int>> matchingDials(
  List entries,
  Map<String, Obj> definitions,
  Map<String, int> uses,
) {
  final matches = <String, List<int>>{};
  for (final (index, entry) in entries.indexed) {
    final owner = get(get(entry, 'componentData'), 'type') as String;
    if (!generatedComponentIdentifier.hasMatch(owner) ||
        uses[owner] != 1 ||
        !canClone(entry) ||
        !definitions.containsKey(owner)) {
      continue;
    }
    final parts = get(definitions[owner], 'componentsData') as List;
    if (parts.length != 3 ||
        get(get(parts.first, 'componentData'), 'type') != 'Label' ||
        get(get(parts[1], 'componentData'), 'type') != 'Knob' ||
        get(get(parts.last, 'componentData'), 'type') != 'Label' ||
        !RegExp(r'^Caption( [0-9]+)?$')
            .hasMatch(get(get(parts.first, 'componentData'), 'name') as String) ||
        !RegExp(r'^Value( [0-9]+)?$')
            .hasMatch(get(get(parts.last, 'componentData'), 'name') as String)) {
      continue;
    }
    if ((get(get(entry, 'handle remapping'), 'map') as List).any(
      (m) => !RegExp(r'^H[0-9]+$').hasMatch(get(m, 'key') as String),
    )) {
      continue;
    }
    final dial = dialTemplate(entry as Obj, definitions[owner]!);
    if (dial != null) (matches[dial.signature] ??= []).add(index);
  }
  return {
    for (final indices in matches.values)
      if (indices.length > 1)
        for (final i in indices) i: indices,
  };
}
