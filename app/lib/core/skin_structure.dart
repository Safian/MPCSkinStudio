// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The structural helpers of scripts/validate_synthyboy_skin.py that the document operations rely on: merging a
// skin's imported definition files, rectangle and handle arithmetic. No SynthyBoy validator rule is ported.
import 'lossless_json.dart';
import 'skin_files.dart';
import 'skin_store.dart';

/// Every component type of the SDK (`x-proven-component-types` and `x-unproven-component-types` of schemas/skin-tui.schema.json).
const builtinTypes = {
  'Label',
  'Image',
  'Button',
  'Knob',
  'Meter',
  'Focus',
  'MenuOverlay',
  'NumericOverlay',
  'Slider',
  'Separator',
  'ComboBox',
  'KnobOverlay',
  'TextEditOverlay',
  'Envelope',
  'EnvelopeOverlay',
  'XYPad',
  'Plotter',
  'HaloDisplay',
  'Indicator',
  'Path',
  'GuiButton',
  'GuiComboBox',
  'GuiKnob',
  'EditNumberSlider',
  'Decorator',
};

/// The font choices of `definitions.textStyle.font` in schemas/skin-tui.schema.json.
const fontNames = ['Titillium Web', 'Roboto', 'Nexa'];
const fontStyles = ['Regular', 'SemiBold', 'Bold', 'Light', 'Medium'];

/// `Bank Direction` of schemas/skin-qlinks.schema.json.
const qlinkDirections = ['Column', 'ColumnBottomUp', 'Row', 'RowTopDown'];

/// The TUI font height that the MPC host draws as 1 px of em (components/sizes.json `font.host.height.per.em`).
const fontHeightPerEm = 1.521;
const maxPlacedElements = 12;

/// Skin parameters the host accepts: `Parameter 0` .. `Parameter 4095`.
const plainCount = 4096;

List<double> parseRect(String text) {
  final parts = text.trim().split(RegExp(r'\s+'));
  return [for (final part in parts) double.parse(part)];
}

List<double> resolveRect(List<double> parent, Map<String, dynamic> bounds) {
  final [px, py, pw, ph] = parent;
  final [bx, by, bw, bh] = parseRect(bounds['bounds'] as String);
  if (bounds['boundsType'] == 'Proportional') return [px + bx * pw, py + by * ph, bw * pw, bh * ph];
  return [px + bx, py + by, bw, bh];
}

String applyIncrement(String text, int index) {
  return text.replaceAllMapped(RegExp(r'\{Increment:([^}]+)\}'), (match) {
    final attrs = <String, String>{};
    for (final part in match.group(1)!.split(',')) {
      final cut = part.indexOf('=');
      if (cut < 0) throw const CoreError('Invalid handle increment');
      attrs[part.substring(0, cut)] = part.substring(cut + 1);
    }
    final base = int.parse(attrs['Base']!);
    final step = int.parse(attrs['Step'] ?? '1');
    final offset = int.parse(attrs['Offset'] ?? '0');
    final value = base + index * step + offset;
    return (value < 0 ? 0 : value).toString();
  });
}

String applyRemap(String handle, List<List<(String, String)>> stack) {
  var resolved = handle;
  for (final rmap in stack.reversed) {
    if (rmap.isEmpty) continue;
    var matched = false;
    for (final (key, value) in rmap) {
      if (resolved == key) {
        resolved = value;
        matched = true;
        break;
      }
    }
    if (matched) continue;
    for (final (key, value) in rmap) {
      if (key.contains('*')) {
        final cut = key.indexOf('*');
        final prefix = key.substring(0, cut), suffix = key.substring(cut + 1);
        if (resolved.startsWith(prefix) &&
            resolved.endsWith(suffix) &&
            resolved.length >= prefix.length + suffix.length) {
          final middle = resolved.substring(prefix.length, resolved.length - suffix.length);
          resolved = value.replaceAll('*', middle);
          matched = true;
          break;
        }
      }
    }
    if (matched) continue;
    final slash = resolved.lastIndexOf('/');
    if (slash >= 0) {
      final mod = resolved.substring(0, slash), base = resolved.substring(slash + 1);
      for (final (key, value) in rmap) {
        if (base == key) {
          resolved = '$mod/$value';
          break;
        }
      }
    }
  }
  return resolved;
}

/// A skin's TUI document with its imported definition files merged in (`read_imports` / `load_skin_tui`).
class MergedTui {
  MergedTui(this.doc, this.sources, this.errors);

  /// The plain document; `pageData.componentDefinitions.localComponentDefinitions` is the union of every definition.
  final Map<String, dynamic> doc;

  /// Definition name -> the file it lives in.
  final Map<String, String> sources;

  /// Findings as (path, message), first to last.
  final List<(String, String)> errors;

  Map<String, dynamic> get page => doc['pageData'] as Map<String, dynamic>;

  /// Raises the first finding in the form the Python tools show it.
  void throwFirst() {
    if (errors.isNotEmpty) throw CoreError(errorTuple(errors.first.$1, errors.first.$2));
  }
}

Future<MergedTui> loadSkinTui(
  SkinStore store,
  String tuiPath, {
  bool requireListed = true,
  Obj? parsedTui,
  Object? Function(Object?) projectDocument = plain,
}) async {
  final errors = <(String, String)>[];
  final tui = storePath(tuiPath);
  final folder = tui.substring(0, tui.lastIndexOf('/'));
  final tuiName = tui.substring(tui.lastIndexOf('/') + 1);
  // The caller may already have the lossless, duplicate-checked TUI for this
  // snapshot. Merge into a fresh plain copy, never into its editable source.
  Object? projectText(String text) {
    final value = parseLossless(text);
    duplicateKeys(value, [], errors);
    return projectDocument(value);
  }

  final Object? document;
  if (parsedTui != null) {
    document = projectDocument(parsedTui);
  } else {
    final bytes = await store.read(tui);
    if (bytes == null) throw CoreError('Missing or unsafe file: $tui');
    document = projectText(decodeUtf8(bytes, tui));
  }
  final sources = <String, String>{};
  Map<String, dynamic>? definitions;
  List<dynamic>? merged;
  Object? names;
  if (document is Map<String, dynamic>) {
    final page = document['pageData'];
    final holder = page is Map<String, dynamic> ? page['componentDefinitions'] : null;
    if (holder is Map<String, dynamic> &&
        holder.containsKey('importFiles') &&
        holder['localComponentDefinitions'] is List) {
      definitions = holder;
      names = holder['importFiles'];
      merged = [...holder['localComponentDefinitions'] as List];
    }
  }
  if (definitions == null || merged == null || document is! Map<String, dynamic>) {
    return MergedTui(
      document is Map<String, dynamic> ? document : <String, dynamic>{},
      sources,
      errors,
    );
  }
  for (final item in merged) {
    if (item is Map && item['key'] is String) sources[item['key'] as String] = tuiName;
  }
  if (names is! List || !names.every((n) => n is String)) {
    return MergedTui(document, sources, errors);
  }
  const importPath = r'$.pageData.componentDefinitions.importFiles';
  for (final name in names.cast<String>()) {
    if (name.isEmpty ||
        name.contains('/') ||
        name.contains('\\') ||
        name.contains(':') ||
        const ['.', '..', 'Q-Links.json'].contains(name) ||
        name == tuiName) {
      errors.add((importPath, "import file '$name' must be a flat file name at the skin root"));
      continue;
    }
    final target = storeJoin(folder, name);
    final bytes = await store.read(target);
    if (bytes == null) {
      errors.add((
        importPath,
        "import file '$name' is missing (the host would silently drop its definitions)",
      ));
      continue;
    }
    final imported = projectText(decodeUtf8(bytes, target));
    var ok = false;
    if (imported is Map<String, dynamic> &&
        imported.length == 1 &&
        imported.containsKey('componentDefinitions')) {
      final wrapped = imported['componentDefinitions'];
      ok =
          wrapped is Map<String, dynamic> &&
          wrapped['version'] == 2 &&
          wrapped['importFiles'] is List &&
          (wrapped['importFiles'] as List).isEmpty &&
          wrapped['localComponentDefinitions'] is List;
    }
    if (!ok) {
      errors.add((
        name,
        'import file must have the wrapped shape {"componentDefinitions": {"version": 2, "importFiles": [], "localComponentDefinitions": [...]}}',
      ));
      continue;
    }
    final wrapped =
        (imported as Map<String, dynamic>)['componentDefinitions'] as Map<String, dynamic>;
    final list = wrapped['localComponentDefinitions'] as List;
    for (final item in list) {
      if (item is Map && item['key'] is String) sources[item['key'] as String] = name;
    }
    merged.addAll(list);
  }
  if (requireListed) {
    final strays = [
      for (final file in await store.list(folder))
        if (!storeRelative(folder, file).contains('/') &&
            storeRelative(folder, file).startsWith('defs_') &&
            storeRelative(folder, file).endsWith('.json'))
          storeRelative(folder, file),
    ]..sort();
    for (final stray in strays) {
      if (!names.contains(stray)) {
        errors.add((
          stray,
          'skin definitions file is not listed in TUI.json importFiles (the host would ignore it)',
        ));
      }
    }
  }
  definitions['localComponentDefinitions'] = merged;
  definitions['importFiles'] = <dynamic>[];
  return MergedTui(document, sources, errors);
}

/// Every value of a plain document in depth-first order (`validator.walk`).
Iterable<Object?> walkValues(Object? value) sync* {
  yield value;
  if (value is Map) {
    for (final child in value.values) {
      yield* walkValues(child);
    }
  } else if (value is List) {
    for (final child in value) {
      yield* walkValues(child);
    }
  }
}
