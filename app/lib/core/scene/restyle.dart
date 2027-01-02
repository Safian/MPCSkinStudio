// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Restyling an existing skin: the inventory of what it shows, the style spec the agent writes, the colour edits,
// and the checks that nothing got lost or unreadable. Only colours and picture pixels may change.
import 'dart:convert';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:crypto/crypto.dart';

import '../lossless_json.dart';
import '../skin_structure.dart' show applyRemap;

/// The files of a skin folder by name (TUI.json, imported definitions, colors.json, pictures).
typedef SkinFiles = Map<String, Uint8List>;

/// A decoded picture, straight RGBA.
class Pixels {
  Pixels(this.width, this.height, [Uint8List? data]) : data = data ?? Uint8List(width * height * 4);
  final int width, height;
  final Uint8List data;
}

/// The folder of TUI.json within [files], with its slash; picture names are relative to it.
String skinFolder(SkinFiles files) {
  final tuis = files.keys.where((n) => n == 'TUI.json' || n.endsWith('/TUI.json'));
  if (tuis.length != 1) throw const CoreError('A skin has exactly one TUI.json');
  return tuis.single.substring(0, tuis.single.length - 'TUI.json'.length);
}

/// The pictures of a skin by the names its layout uses.
Iterable<(String, String)> skinPictures(SkinFiles files) {
  final folder = skinFolder(files);
  return [
    for (final path in files.keys)
      if (path.startsWith(folder) && path.endsWith('.png')) (path.substring(folder.length), path),
  ];
}

String? _colorsPath(SkinFiles files) =>
    ['colors.json', '${skinFolder(files)}colors.json'].where(files.containsKey).firstOrNull;

class RestyleElement {
  RestyleElement(
    this.page,
    this.component,
    this.kind,
    this.x,
    this.y,
    this.width,
    this.height,
    this.gated,
  );
  final String page, component, kind;
  final int x, y, width, height;
  final bool gated;

  /// The selector positions the part needs to show, as (selector, first, last).
  List<(String, int, int)> gates = const [];

  /// Whether the part shows in the fullest state: every selector where it reveals the most.
  bool shown = true;

  /// `aarrggbb` of the text this element writes, when it writes one.
  String? ink;

  /// What it writes, or `<name>` / `<value>` for a text filled at run time.
  String text = '';

  /// The picture it shows, with its frame count.
  String? picture;
  int frames = 1;

  /// A fill colour instead of or under a picture.
  String? fill;

  /// Whether this is a component's or page's background rather than a part of it.
  bool background = false;

  String get where => '$page / $component / $kind at $x,$y ${width}x$height';
}

Map<String, Object?> _json(SkinFiles files, String name) {
  final bytes = files[name];
  if (bytes == null) throw CoreError('The skin has no $name');
  final value = jsonDecode(utf8.decode(bytes));
  if (value is! Map<String, Object?>) throw CoreError('$name is not a JSON object');
  return value;
}

/// Every part of every page in paint order, all states included, then the definitions no page places.
class SkinInventory {
  SkinInventory._(this.pages, this.elements);

  final List<String> pages;
  final List<RestyleElement> elements;

  static SkinInventory read(SkinFiles files) {
    final folder = skinFolder(files);
    final page = _json(files, '${folder}TUI.json')['pageData'] as Map;
    final holder = page['componentDefinitions'] as Map? ?? const {};
    final definitions = <String, Map>{};
    void collect(Object? list) {
      for (final item in (list as List? ?? const [])) {
        definitions[(item as Map)['key'] as String] = item['value'] as Map;
      }
    }

    for (final name in (holder['importFiles'] as List? ?? const []).cast<String>()) {
      collect(
        (_json(files, '$folder$name')['componentDefinitions'] as Map)['localComponentDefinitions'],
      );
    }
    collect(holder['localComponentDefinitions']);

    final elements = <RestyleElement>[];
    final placed = <String>{};
    final pages = <String>[];
    void walk(
      String pageName,
      String component,
      Map definition,
      List<int> box,
      bool gated,
      List<(String, int, int)> needs,
      List<List<(String, String)>> remaps,
      int depth,
    ) {
      if (depth > 12) throw const CoreError('Components nest too deeply');
      final background = (definition['backgroundData'] as Map?)?['unfocussed'] as Map?;
      if (background != null) {
        final under =
            RestyleElement(pageName, component, 'Background', box[0], box[1], box[2], box[3], gated)
              ..background = true
              ..fill = background['colour'] as String?
              ..picture = _name(background['image'])
              ..gates = needs;
        if (under.picture != null || _visible(under.fill)) elements.add(under);
      }
      for (final part in (definition['componentsData'] as List? ?? const [])) {
        final data = (part as Map)['componentData'] as Map;
        final bounds = part['bounds'] as Map;
        final own = '${bounds['bounds']}'.trim().split(RegExp(r'\s+')).map(double.parse).toList();
        if (bounds['boundsType'] == 'Proportional') {
          for (var i = 0; i < 4; i++) {
            own[i] *= box[2 + i % 2];
          }
        }
        final x = box[0] + own[0].round(), y = box[1] + own[1].round();
        final width = own[2].round(), height = own[3].round();
        final type = data['type'] as String;
        final gates = (bounds['additionalInvalidatingHandles'] as List? ?? const []).cast<String>();
        final under = gated || gates.isNotEmpty;
        final stack = [
          ...remaps,
          [
            for (final m in ((part['handle remapping'] as Map?)?['map'] as List? ?? const []))
              ('${(m as Map)['key']}', '${m['value']}'),
          ],
        ];
        final required = [...needs, for (final gate in gates) ?_range(applyRemap(gate, stack))];
        if (definitions.containsKey(type)) {
          placed.add(type);
          walk(
            pageName,
            type,
            definitions[type]!,
            [x, y, width, height],
            under,
            required,
            stack,
            depth + 1,
          );
          continue;
        }
        if (type == 'Focus' || bounds['whenVisible'] == 'WhenFocussed') continue;
        final look = data['data'] as Map? ?? const {};
        final element = RestyleElement(pageName, component, type, x, y, width, height, under)
          ..gates = required;
        final style = look['textStyle'] as Map?;
        if (style != null && (type == 'Label' || look['knobType'] == 'ValueSlider')) {
          element.ink = style['colour'] as String?;
          element.text = look['type'] == 'Text'
              ? '${look['text']}'
              : '<${'${look['type'] ?? 'value'}'.toLowerCase()}>';
        }
        element.picture = _name(
          look['filmStrip'] ?? look['offImage'] ?? look['image'] ?? look['foregroundImage'],
        );
        if (look['filmStrip'] != null || look['imageType'] == 'FilmStrip') {
          element.frames = (look['numFrames'] as num? ?? 1).toInt();
        }
        elements.add(element);
      }
    }

    for (final tab in page['tabs'] as List) {
      final name = (tab as Map)['tabName'] as String;
      pages.add(name);
      walk(
        name,
        '',
        tab['componentDefinition'] as Map,
        [0, 0, 1280, 628],
        false,
        const [],
        const [],
        0,
      );
    }
    for (final entry in definitions.entries) {
      if (!placed.contains(entry.key)) {
        walk(
          'overlay ${entry.key}',
          entry.key,
          entry.value,
          [0, 0, 1280, 628],
          false,
          const [],
          const [],
          0,
        );
      }
    }
    _showFullest(elements);
    return SkinInventory._(pages, elements);
  }

  static final _enabling = RegExp(
    r'^(?:IndexedEnabling/(\d+)|RangedEnabling/(\d+)/(\d+))/\d+/(.+)$',
  );

  static (String, int, int)? _range(String gate) {
    final match = _enabling.firstMatch(gate);
    if (match == null) return null;
    final first = int.parse(match[1] ?? match[2]!);
    return (match[4]!, first, int.parse(match[1] ?? match[3]!));
  }

  static void _showFullest(List<RestyleElement> elements) {
    final counts = <String, Map<int, int>>{};
    for (final e in elements) {
      for (final (selector, first, last) in e.gates) {
        final positions = counts.putIfAbsent(selector, () => {});
        for (var i = first; i <= last && i - first < 128; i++) {
          positions.update(i, (n) => n + 1, ifAbsent: () => 1);
        }
      }
    }
    final chosen = <String, int>{
      for (final c in counts.entries)
        c.key: c.value.entries
            .reduce((a, b) => b.value > a.value || b.value == a.value && b.key < a.key ? b : a)
            .key,
    };
    for (final e in elements) {
      e.shown = e.gates.every((g) => chosen[g.$1]! >= g.$2 && chosen[g.$1]! <= g.$3);
    }
  }

  static String? _name(Object? value) => value is String && value.isNotEmpty ? value : null;
  static bool _visible(String? colour) =>
      colour != null && colour.length == 8 && !colour.startsWith('00');

  /// What the agent needs to write a spec: colours by use and pictures by role, largest groups first.
  Map<String, Object?> summary() {
    final inks = <String, int>{}, fills = <String, int>{};
    final pictures = <String, Map<String, Object?>>{};
    for (final e in elements) {
      if (e.ink != null) inks.update('#${e.ink!.substring(2)}', (n) => n + 1, ifAbsent: () => 1);
      if (_visible(e.fill)) {
        fills.update('#${e.fill!.substring(2)}', (n) => n + 1, ifAbsent: () => 1);
      }
      final name = e.picture;
      if (name == null) continue;
      // Generated names differ by numbers and hashes only; one line per family.
      final family = name.replaceAll(RegExp(r'[0-9a-f]{8,}|\d+'), '*');
      final role = e.background
          ? 'background'
          : e.frames > 1
          ? 'strip'
          : e.kind.toLowerCase();
      final row = pictures.putIfAbsent('$family $role', () {
        return {
          'family': family,
          'role': role,
          'size': '${e.width}x${e.height}',
          'uses': 0,
          'first': '${e.page} at ${e.x},${e.y}',
        };
      });
      row['uses'] = (row['uses']! as int) + 1;
    }
    List<Object?> top(Iterable<Map<String, Object?>> rows, int count) =>
        (rows.toList()..sort((a, b) => (b['uses']! as int) - (a['uses']! as int)))
            .take(count)
            .toList();
    // Where the controls and texts of the first pages are, to place decoration around them.
    final layout = {
      for (final page in pages.take(6))
        page: {
          for (final e in elements)
            if (e.page == page && e.shown && !e.background && (e.picture != null || e.ink != null))
              '${e.kind} ${e.x},${e.y},${e.width},${e.height}',
        }.toList(),
    };
    return {
      'pages': pages,
      'layout': layout,
      'textColours': top([
        for (final e in inks.entries) {'colour': e.key, 'uses': e.value},
      ], 40),
      'fillColours': top([
        for (final e in fills.entries) {'colour': e.key, 'uses': e.value},
      ], 30),
      'pictures': top(pictures.values, 300),
    };
  }
}

/// How one group of pictures is repainted. The picture keeps its size and transparency.
/// A text colour changed only inside the components whose names match [component].
class InkRule {
  InkRule(this.component, this.from, this.to);

  /// A component name pattern with `*`.
  final String component;
  final String from, to;

  bool matches(String name) => _glob(component).hasMatch(name);
}

RegExp _glob(String pattern) => RegExp('^${pattern.split('*').map(RegExp.escape).join('.*')}\$');

class PictureRule {
  PictureRule(this.pattern, this.action, {this.material, this.from, this.to, this.look});

  /// A file name pattern with `*`.
  final String pattern;

  /// `veil` (a switched off veil in the colour of the bare ground under it), `keep`, `tint` (dark to [from],
  /// light to [to]), `material` (fill with [material]), `window` (dark glass
  /// [from]), `knob` (redraw a rotating film strip as [look] with the arc colour [to]) or `key` (put a key
  /// body of colour [from] under a label, the label in [to]).
  final String action;
  final String? material, from, to, look;

  bool matches(String name) => _glob(pattern).hasMatch(name);

  static const actions = {'keep', 'tint', 'material', 'window', 'knob', 'key', 'veil'};
}

/// Fixed decoration (windows, plates, names, screws) painted behind the controls of the pages matching
/// [pages]. [elements] are scene elements.
class Backdrop {
  Backdrop(this.pages, this.elements);

  final String pages;
  final List<Map<String, Object?>> elements;

  bool matches(String page) => _glob(pages).hasMatch(page);

  /// `surface` copies a rectangle of another page's background picture; the rest are scene elements.
  static const kinds = {'plate', 'display', 'grille', 'screw', 'text', 'section', 'surface'};
}

/// What the model says it did about one requested fault.
class Fix {
  Fix(this.fault, this.done, this.how, this.changed, [this.pages = const []]);

  /// Pages on which the result of the fix can be seen.
  final List<String> pages;

  /// Number of the fault, from 1.
  final int fault;
  final bool done;
  final String how;

  /// Names or patterns of what was changed: pictures, components, theme tokens, colours or pages.
  final List<String> changed;
}

class RestyleSpec {
  RestyleSpec(this.note, this.colors, this.theme, this.pictures, [this.inks = const []]);

  /// Applied before [colors].
  final List<InkRule> inks;

  /// The first matching one is painted on a page.
  List<Backdrop> backdrops = const [];
  List<Fix> fixes = const [];

  final String note;

  /// Skin colour `#rrggbb` to its replacement, applied to every colour of the layout files.
  final Map<String, String> colors;

  /// Tokens of the plugin's colors.json, which colour what it draws at run time.
  final Map<String, String> theme;

  /// The first matching rule wins.
  final List<PictureRule> pictures;

  static final _hex = RegExp(r'^#[0-9a-fA-F]{6}$');

  static RestyleSpec parse(Map<String, Object?> json) {
    Map<String, String> colours(String key, {bool keys = false}) {
      final value = json[key] ?? const <String, Object?>{};
      if (value is! Map) throw CoreError('$key must be an object');
      final result = <String, String>{};
      for (final e in value.entries) {
        if (!_hex.hasMatch('${e.value}') || keys && !_hex.hasMatch('${e.key}')) {
          throw CoreError('$key: "${e.key}": "${e.value}" is not a #rrggbb colour');
        }
        result[keys ? '${e.key}'.toLowerCase() : '${e.key}'] = '${e.value}'.toLowerCase();
      }
      return result;
    }

    final rules = <PictureRule>[];
    for (final raw in (json['pictures'] as List? ?? const [])) {
      final r = raw as Map;
      final action = r['action'];
      if (r['pattern'] is! String || !PictureRule.actions.contains(action)) {
        throw CoreError(
          'A picture rule needs a pattern and one of ${PictureRule.actions.join(', ')}',
        );
      }
      for (final key in const ['from', 'to']) {
        if (r[key] != null && !_hex.hasMatch('${r[key]}')) throw CoreError('$key must be #rrggbb');
      }
      rules.add(
        PictureRule(
          r['pattern'] as String,
          action as String,
          material: r['material'] as String?,
          from: r['from'] as String?,
          to: r['to'] as String?,
          look: r['look'] as String?,
        ),
      );
    }
    final inks = <InkRule>[];
    for (final raw in (json['inks'] as List? ?? const [])) {
      final r = raw as Map;
      final from = '${r['from']}', to = '${r['to']}';
      if (r['component'] is! String || !_hex.hasMatch(from) || !_hex.hasMatch(to)) {
        throw const CoreError(
          'An ink rule needs a component pattern and "from" and "to" as #rrggbb',
        );
      }
      inks.add(InkRule(r['component'] as String, from.toLowerCase(), to.toLowerCase()));
    }
    final backdrops = <Backdrop>[];
    for (final raw in (json['backdrops'] as List? ?? const [])) {
      final r = raw as Map;
      final elements = [
        for (final e in (r['elements'] as List? ?? const [])) (e as Map).cast<String, Object?>(),
      ];
      if (r['pages'] is! String || elements.any((e) => !Backdrop.kinds.contains(e['kind']))) {
        throw CoreError(
          'A backdrop needs a page pattern and elements of ${Backdrop.kinds.join(', ')}',
        );
      }
      backdrops.add(Backdrop(r['pages'] as String, elements));
    }
    final fixes = [
      for (final raw in (json['fixes'] as List? ?? const []))
        if (raw is Map && raw['fault'] is int)
          Fix(
            raw['fault'] as int,
            raw['done'] == true,
            '${raw['how'] ?? ''}',
            [for (final c in (raw['changed'] as List? ?? const [])) '$c'],
            [for (final p in (raw['pages'] as List? ?? const [])) '$p'],
          ),
    ];
    final spec = RestyleSpec(
      '${json['note'] ?? ''}',
      colours('colors', keys: true),
      colours('theme'),
      rules,
      inks,
    );
    return spec
      ..backdrops = backdrops
      ..fixes = fixes;
  }

  PictureRule? ruleFor(String name) {
    // The plugin reads these pixels to find the page; they are not art.
    if (protectedPicture.hasMatch(name)) return null;
    for (final rule in pictures) {
      if (rule.matches(name)) return rule.action == 'keep' ? null : rule;
    }
    return null;
  }

  static final protectedPicture = RegExp('marker|sentinel|instance', caseSensitive: false);
}

bool _isColourKey(String key) => key == 'colour' || key.endsWith('Colour');

/// Applies the colour edits of [spec] to the layout files and colors.json. Pictures are repainted elsewhere.
SkinFiles recolour(SkinFiles files, RestyleSpec spec) {
  final out = {...files};
  var changed = false;
  void visit(Object? node, List<InkRule> inks) {
    if (node is Obj) {
      // A component definition: {"key": name, "value": body}.
      if (has(node, 'key') && has(node, 'value') && get(node, 'key') is String) {
        final name = get(node, 'key') as String;
        inks = [
          for (final rule in spec.inks)
            if (rule.matches(name)) rule,
        ];
      }
      for (final pair in node.pairs) {
        final value = unraw(pair.value);
        if (_isColourKey(pair.key) && value is String && value.length == 8) {
          final now = '#${value.substring(2).toLowerCase()}';
          // A rule may name the colour as it is in the skin or as "colors" rewrites it.
          final next =
              inks.where((rule) => rule.from == now).firstOrNull?.to ??
              inks.where((rule) => rule.from == spec.colors[now]).firstOrNull?.to ??
              spec.colors[now];
          if (next != null) {
            pair.value = '${value.substring(0, 2)}${next.substring(1)}';
            changed = true;
          }
        } else {
          visit(pair.value, inks);
        }
      }
    } else if (node is List) {
      for (final item in node) {
        visit(item, inks);
      }
    }
  }

  final folder = skinFolder(files), colors = _colorsPath(files);
  if (spec.theme.isNotEmpty && colors == null) {
    throw const CoreError('theme: the skin has no colors.json');
  }
  for (final name in files.keys) {
    final layout =
        name.startsWith(folder) && name.endsWith('.json') && !name.endsWith('Q-Links.json');
    if (!layout && name != colors) continue;
    changed = false;
    final tree = parseLossless(utf8.decode(files[name]!));
    if (name == colors) {
      for (final e in spec.theme.entries) {
        final tokens = get(tree, 'colors') as Obj;
        if (!has(tokens, e.key)) throw CoreError('theme: the skin has no token ${e.key}');
        replace(tokens, e.key, e.value);
        changed = true;
      }
    } else {
      visit(tree, const []);
    }
    // An untouched file keeps its bytes.
    if (changed) out[name] = Uint8List.fromList(dumpsBytes(tree));
  }
  return out;
}

/// A skin package lists a hash per file; the changed files get theirs again.
SkinFiles rehash(SkinFiles before, SkinFiles after) {
  final bytes = after['manifest.json'];
  if (bytes == null) return after;
  final tree = parseLossless(utf8.decode(bytes));
  if (!has(tree, 'files')) return after;
  final hashes = get(tree, 'files') as Obj;
  var changed = false;
  for (final e in after.entries) {
    if (!before.containsKey(e.key)) {
      put(hashes, e.key, sha256.convert(e.value).toString());
      changed = true;
      continue;
    }
    if (!has(hashes, e.key) || identical(e.value, before[e.key])) continue;
    replace(hashes, e.key, sha256.convert(e.value).toString());
    changed = true;
  }
  return changed ? {...after, 'manifest.json': Uint8List.fromList(dumpsBytes(tree))} : after;
}

/// The name prefix of the background pictures a restyle adds.
const backdropPrefix = 'backdrop_';

/// A copy of a veil definition with its own picture is named after it: `<definition>@<12 hex digits>`.
final _variant = RegExp(r'^(.+)@[0-9a-f]{12}$');

/// [tree] without the veil copies a restyle added, so that it compares with the skin it came from.
Object? _withoutVariants(Object? tree) {
  if (tree is Map) {
    return {
      for (final e in tree.entries)
        e.key: e.key == 'type' && e.value is String
            ? (e.value as String).replaceFirstMapped(_variant, (m) => m[1]!)
            : _withoutVariants(e.value),
    };
  }
  if (tree is! List) return tree;
  bool isCopy(Object? item) {
    final key = item is Map ? item['key'] : null;
    final base = key is String ? _variant.firstMatch(key)?.group(1) : null;
    return base != null &&
        tree.any(
          (other) =>
              other is Map &&
              other['key'] == base &&
              _sameShape(other['value'], (item as Map)['value']),
        );
  }

  return [
    for (final item in tree)
      if (!isCopy(item)) _withoutVariants(item),
  ];
}

bool _sameShape(Object? a, Object? b) {
  if (a is Map) {
    if (b is! Map || a.length != b.length) return false;
    return a.keys.every((key) {
      if (!b.containsKey(key)) return false;
      final now = b[key];
      if (_isColourKey('$key')) return now is String;
      // A background picture may only give way to a backdrop.
      if (key == 'image' &&
          now is String &&
          (now.startsWith(backdropPrefix) || now.startsWith(veilPrefix))) {
        return a[key] is String;
      }
      return _sameShape(a[key], now);
    });
  }
  if (a is List) {
    return b is List &&
        a.length == b.length &&
        Iterable<int>.generate(a.length).every((i) => _sameShape(a[i], b[i]));
  }
  return a == b;
}

/// Files whose structure differs: anything but colour values and picture pixels. Empty when nothing was lost.
List<String> structureChanges(SkinFiles before, SkinFiles after) {
  final findings = <String>[
    for (final name in before.keys)
      if (!after.containsKey(name)) '$name is gone',
    for (final name in after.keys)
      if (!before.containsKey(name) &&
          !name.split('/').last.startsWith(backdropPrefix) &&
          !name.split('/').last.startsWith(veilPrefix))
        '$name is new',
  ];
  for (final name in before.keys) {
    final next = after[name];
    // The theme file holds colours only by intent and the manifest holds hashes of the changed files.
    if (next == null || name.endsWith('colors.json') || name == 'manifest.json') continue;
    if (name.endsWith('.json')) {
      Object? tree(Uint8List bytes) => jsonDecode(utf8.decode(bytes));
      if (!_sameShape(tree(before[name]!), _withoutVariants(tree(next)))) {
        findings.add('$name changed more than colours');
      }
    }
  }
  return findings;
}

Map<String, Object?> _tokens(SkinFiles files) {
  final path = _colorsPath(files);
  return path == null ? const {} : _json(files, path)['colors'] as Map<String, Object?>;
}

/// Names of what differs between two versions of a skin.
Set<String> changedThings(SkinFiles before, SkinFiles after, RestyleSpec spec) {
  final changed = <String>{
    for (final (name, path) in skinPictures(after))
      if (!identical(before[path], after[path])) name,
  };
  final old = SkinInventory.read(before), next = SkinInventory.read(after);
  if (old.elements.length == next.elements.length) {
    for (var i = 0; i < old.elements.length; i++) {
      final a = old.elements[i], b = next.elements[i];
      if (a.ink != b.ink) changed.addAll([b.component, '#${a.ink?.substring(2)}']);
      if (a.fill != b.fill) changed.addAll([b.page, '#${a.fill?.substring(2)}']);
      if (a.picture != b.picture) changed.add(b.page);
    }
  }
  final was = _tokens(before);
  for (final e in _tokens(after).entries) {
    if (was[e.key] != e.value) changed.add(e.key);
  }
  return changed;
}

/// A requested fault that has no fix behind it, and rules that changed nothing.
List<String> requestFindings(
  List<String> faults,
  RestyleSpec spec,
  SkinFiles before,
  SkinFiles after,
) {
  final changed = changedThings(before, after, spec);
  bool touched(String pattern) {
    final glob = _glob(pattern.toLowerCase());
    return changed.any((name) => glob.hasMatch(name.toLowerCase()));
  }

  final findings = <String>[
    for (var n = 1; n <= faults.length; n++)
      ...() {
        final fix = spec.fixes.where((f) => f.fault == n).firstOrNull;
        if (fix == null) return ['fault $n has no answer in "fixes": ${faults[n - 1]}'];
        if (!fix.done) return ['fault $n is not fixed (${fix.how}): ${faults[n - 1]}'];
        final missing = fix.changed.where((c) => !touched(c)).toList();
        if (fix.changed.isEmpty || missing.isNotEmpty) {
          return [
            'fault $n is reported fixed, but nothing changed in '
                '${missing.isEmpty ? 'anything' : missing.join(', ')}: ${faults[n - 1]}',
          ];
        }
        return const <String>[];
      }(),
  ];
  final names = [for (final (name, _) in skinPictures(before)) name];
  for (final rule in spec.pictures) {
    if (rule.action != 'keep' && !names.any(rule.matches)) {
      findings.add('the picture rule "${rule.pattern}" matches no picture');
    }
  }
  final inventory = SkinInventory.read(before);
  final idle = <String>{};
  for (final rule in spec.inks) {
    if (!inventory.elements.any((e) {
      if (e.ink == null || !rule.matches(e.component)) return false;
      final now = '#${e.ink!.substring(2).toLowerCase()}';
      return now == rule.from || spec.colors[now] == rule.from;
    })) {
      idle.add('"${rule.component}" ${rule.from}');
    }
  }
  if (idle.isNotEmpty) {
    findings.add(
      'these ink rules find no text, remove or correct them ("component" is a name in "layout", "from" a '
      'colour in "textColours"): ${idle.take(20).join(', ')}',
    );
  }
  return findings;
}

/// Backdrop texts that run into a control or a text of the skin.
List<String> coveredFindings(SkinInventory inventory, RestyleSpec spec) {
  final findings = <String>{};
  for (final page in inventory.pages) {
    final backdrop = spec.backdrops.where((b) => b.matches(page)).firstOrNull;
    for (final text in backdrop?.elements ?? const <Map<String, Object?>>[]) {
      if (text['kind'] != 'text') continue;
      final center = text['center'] as List, size = text['size'] as num;
      final width = '${text['text']}'.length * size * .62, height = size * 1.2;
      final left = (center[0] as num) - width / 2, top = (center[1] as num) - height / 2;
      for (final e in inventory.elements) {
        if (e.page == page &&
            e.shown &&
            !e.background &&
            (e.ink != null || e.frames > 1) &&
            left < e.x + e.width &&
            left + width > e.x &&
            top < e.y + e.height &&
            top + height > e.y) {
          findings.add('the backdrop text "${text['text']}" runs into ${e.where}');
          break;
        }
      }
    }
  }
  return findings.toList();
}

/// A text the plugin draws in a theme colour on a ground of another.
class ThemePair {
  const ThemePair(this.ink, this.ground, this.label);
  final String ink, ground, label;
}

double _luminance(int r, int g, int b) {
  double linear(int v) {
    final x = v / 255;
    return x <= .04045 ? x / 12.92 : math.pow((x + .055) / 1.055, 2.4).toDouble();
  }

  return .2126 * linear(r) + .7152 * linear(g) + .0722 * linear(b);
}

/// WCAG contrast ratio of two `#rrggbb` colours.
double contrast(String a, String b) {
  double of(String c) => _luminance(
    int.parse(c.substring(1, 3), radix: 16),
    int.parse(c.substring(3, 5), radix: 16),
    int.parse(c.substring(5, 7), radix: 16),
  );
  final x = of(a), y = of(b);
  return (math.max(x, y) + .05) / (math.min(x, y) + .05);
}

List<String> themeFindings(SkinFiles files, List<ThemePair> pairs, {double minimum = 3}) {
  final path = _colorsPath(files);
  if (pairs.isEmpty || path == null) return const [];
  final colors = _json(files, path)['colors'] as Map;
  return [
    for (final pair in pairs)
      if (colors[pair.ink] is String && colors[pair.ground] is String)
        if (contrast(colors[pair.ink] as String, colors[pair.ground] as String) < minimum)
          '${pair.label}: ${pair.ink} on ${pair.ground} is hard to read',
  ];
}

Pixels _blank() => Pixels(1280, 628);

const _cell = 32;

/// A page as its fills and pictures paint it, without texts.
Pixels _shapes(SkinInventory inventory, String page, Map<String, Pixels> pictures) {
  final target = _blank();
  for (final e in inventory.elements) {
    if (e.page != page || !e.shown) continue;
    final fill = e.fill;
    if (e.background && fill != null) _fill(target, fill, e.x, e.y, e.width, e.height);
    final picture = e.picture == null ? null : pictures[e.picture];
    if (picture != null) {
      composite(target, picture, e.x, e.y, e.width, e.height, frames: e.frames);
    }
  }
  return target;
}

/// How many pixels of each cell lie on an edge stronger than [step].
List<int> _edges(Pixels page, double step) {
  final across = (page.width / _cell).ceil();
  final counts = List.filled(across * (page.height / _cell).ceil(), 0);
  final luma = Float32List(page.width * page.height);
  for (var i = 0; i < luma.length; i++) {
    final t = i * 4;
    luma[i] = _grey(page.data[t], page.data[t + 1], page.data[t + 2]) * page.data[t + 3] / 255;
  }
  for (var y = 0; y < page.height - 1; y++) {
    for (var x = 0; x < page.width - 1; x++) {
      final i = y * page.width + x;
      if ((luma[i] - luma[i + 1]).abs() > step || (luma[i] - luma[i + page.width]).abs() > step) {
        counts[(y ~/ _cell) * across + x ~/ _cell]++;
      }
    }
  }
  return counts;
}

/// Shapes that were there and are flat now: a window, a button body, an engraved line or a baked name. Edges
/// may turn from dark on light to light on dark; they may not disappear.
List<String> lostDetail(
  SkinInventory before,
  Map<String, Pixels> was,
  SkinInventory after,
  Map<String, Pixels> now,
) {
  final across = (1280 / _cell).ceil();
  final lost = <String, (int, String)>{};
  for (final page in before.pages) {
    final old = _edges(_shapes(before, page, was), 24);
    final next = _edges(_shapes(after, page, now), 12);
    for (var i = 0; i < old.length; i++) {
      // A tenth of the cell was drawn and less than a third of that is left.
      if (old[i] < _cell * _cell ~/ 20 || next[i] * 3 >= old[i]) continue;
      final x = i % across * _cell + _cell ~/ 2, y = i ~/ across * _cell + _cell ~/ 2;
      RestyleElement? top;
      for (final e in after.elements) {
        if (e.page == page &&
            e.shown &&
            (e.picture != null || e.fill != null) &&
            x >= e.x &&
            x < e.x + e.width &&
            y >= e.y &&
            y < e.y + e.height) {
          top = e;
        }
      }
      final name = top?.picture ?? '${top?.component} fill';
      final entry = lost[name];
      lost[name] = ((entry?.$1 ?? 0) + 1, entry?.$2 ?? '$page at $x,$y');
    }
  }
  final sorted = lost.entries.toList()..sort((a, b) => b.value.$1 - a.value.$1);
  return [
    for (final e in sorted)
      'shape lost: ${e.key} shows flat where there were edges (${e.value.$1} places, first ${e.value.$2})',
  ];
}

const _labelStep = 70.0;

/// How far the baked label of each button or picture stands from the ground under it; null where there is no
/// label drawn on transparency.
List<double?> _labels(SkinInventory inventory, Map<String, Pixels> pictures) {
  final scores = <double?>[];
  var page = '';
  var ground = _blank();
  for (final e in inventory.elements) {
    if (e.page != page) {
      page = e.page;
      ground = _blank();
    }
    final picture = e.picture == null ? null : pictures[e.picture];
    double? score;
    if (e.shown &&
        !e.background &&
        picture != null &&
        (e.kind == 'Button' || e.kind == 'Image') &&
        !RestyleSpec.protectedPicture.hasMatch(e.picture!) &&
        // Tiny ornaments carry no words.
        e.width * e.height >= 600 &&
        e.width * e.height <= 40000) {
      final frameHeight = picture.height ~/ e.frames, top = frameHeight * (e.frames ~/ 2);
      var ink = 0.0;
      var count = 0, total = 0;
      final under = <double>[];
      for (var y = math.max(0, e.y); y < math.min(628, e.y + e.height); y++) {
        for (var x = math.max(0, e.x); x < math.min(1280, e.x + e.width); x++) {
          total++;
          final row = top + (y - e.y) * frameHeight ~/ e.height;
          final s = (row * picture.width + (x - e.x) * picture.width ~/ e.width) * 4;
          if (picture.data[s + 3] < 160) continue;
          final t = (y * 1280 + x) * 4;
          ink += _grey(picture.data[s], picture.data[s + 1], picture.data[s + 2]);
          under.add(
            _grey(ground.data[t], ground.data[t + 1], ground.data[t + 2]) *
                ground.data[t + 3] /
                255,
          );
          count++;
        }
      }
      // A label covers a small part of its box; a solid face is not one.
      if (count > 20 && count * 5 < total * 2) {
        under.sort();
        score = (ink / count - under[count ~/ 2]).abs();
      }
    }
    scores.add(score);
    if (!e.shown) continue;
    final fill = e.fill;
    if (e.background && fill != null) _fill(ground, fill, e.x, e.y, e.width, e.height);
    if (picture != null && (e.background || e.kind == 'Image')) {
      composite(ground, picture, e.x, e.y, e.width, e.height, frames: e.frames);
    }
  }
  return scores;
}

/// Baked labels that became hard to read.
List<String> labelFindings(
  SkinInventory before,
  Map<String, Pixels> was,
  SkinInventory after,
  Map<String, Pixels> now,
) {
  final old = _labels(before, was), next = _labels(after, now);
  final found = <String, (int, RestyleElement, double)>{};
  for (var i = 0; i < next.length; i++) {
    final a = old[i], b = next[i];
    if (a == null || b == null || b >= _labelStep || b >= a * .8) continue;
    final e = after.elements[i];
    found[e.picture!] = ((found[e.picture]?.$1 ?? 0) + 1, found[e.picture]?.$2 ?? e, b);
  }
  return [
    for (final (count, e, score) in found.values)
      'label hard to read: ${e.picture} differs from its ground by only ${score.round()} of 255 '
          '($count times, first ${e.where})',
  ];
}

/// A page that has a surface of its own keeps it: a large new plate never looks like the other pages.
List<String> surfaceFindings(SkinInventory before, RestyleSpec spec) {
  final findings = <String>[];
  for (final page in before.pages) {
    final painted = before.elements.any((e) => e.page == page && e.background && e.picture != null);
    final backdrop = spec.backdrops.where((b) => b.matches(page)).firstOrNull;
    if (!painted || backdrop == null) continue;
    for (final element in backdrop.elements) {
      final rect = element['rect'] as List?;
      if (element['kind'] == 'plate' &&
          rect != null &&
          (rect[2] as num) * (rect[3] as num) > 20000) {
        findings.add(
          'page $page already has a surface: repair it with a "surface" element copied from a page that looks '
          'right, not with the plate "${element['id']}"',
        );
      }
    }
  }
  return findings;
}

/// Shares of near black, middle and near white pixels.
List<double> _tones(Pixels picture) {
  final tones = [0.0, 0.0, 0.0];
  for (var i = 0; i < picture.data.length; i += 4) {
    final luma = _grey(picture.data[i], picture.data[i + 1], picture.data[i + 2]);
    tones[luma < 60
        ? 0
        : luma < 160
        ? 1
        : 2]++;
  }
  final total = picture.data.length / 4;
  return [for (final t in tones) t / total];
}

/// A result whose first page has a wholly different balance of dark and light than the example picture.
List<String> referenceFindings(
  SkinInventory inventory,
  Map<String, Pixels> pictures,
  List<Pixels> references,
) {
  if (references.isEmpty || inventory.pages.isEmpty) return const [];
  final page = _tones(_shapes(inventory, inventory.pages.first, pictures));
  var best = 2.0;
  late List<double> closest;
  for (final reference in references) {
    final tones = _tones(reference);
    final distance = [for (var i = 0; i < 3; i++) (tones[i] - page[i]).abs()].reduce(math.max);
    if (distance < best) {
      best = distance;
      closest = tones;
    }
  }
  if (best <= .2) return const [];
  String share(List<double> t) =>
      '${(t[0] * 100).round()}% dark, ${(t[1] * 100).round()}% middle, ${(t[2] * 100).round()}% light';
  return [
    'far from the example picture: page ${inventory.pages.first} is ${share(page)}, the example is '
        '${share(closest)}',
  ];
}

/// The prefix of the veil pictures the restyle makes for large switched off areas.
const veilPrefix = 'veil_';

/// A dark picture of this area that ends above the controls is the ground of a graph.
const _graphArea = 150000, _graphBottom = 408;

/// What lies bare on each page: its background, the plates and value windows of its components and its graph
/// grounds, without any control on it.
Map<String, Pixels> pageGrounds(SkinInventory inventory, Map<String, Pixels> pictures) {
  final grounds = <String, Pixels>{};
  for (final e in inventory.elements) {
    final picture = e.picture == null ? null : pictures[e.picture];
    if (e.component.isEmpty && e.background) {
      final ground = grounds[e.page] ??= _blank();
      final fill = e.fill;
      if (fill != null) _fill(ground, fill, e.x, e.y, e.width, e.height);
      if (picture != null) {
        composite(ground, picture, e.x, e.y, e.width, e.height, frames: e.frames);
      }
    } else if (e.background && picture != null && _isGroundArt(e, picture)) {
      // What a component lays behind its parts: a plate or a value window, not the face of a control.
      composite(grounds[e.page] ??= _blank(), picture, e.x, e.y, e.width, e.height);
    } else if (e.kind == 'Image' &&
        picture != null &&
        !e.picture!.contains('veil') &&
        e.width * e.height >= _graphArea &&
        e.y + e.height <= _graphBottom &&
        _isDark(picture)) {
      composite(grounds[e.page] ??= _blank(), picture, e.x, e.y, e.width, e.height);
    }
  }
  return grounds;
}

/// A large plate, or a picture that is mostly see-through (windows in an otherwise bare component).
bool _isGroundArt(RestyleElement e, Pixels picture) {
  if (e.width * e.height >= _graphArea) return true;
  var opaque = 0;
  for (var i = 3; i < picture.data.length; i += 4) {
    if (picture.data[i] > 127) opaque++;
  }
  return opaque * 5 < picture.width * picture.height * 2;
}

bool _isDark(Pixels picture) {
  var dark = 0, seen = 0;
  for (var i = 0; i < picture.data.length; i += 64) {
    if (picture.data[i + 3] < 128) continue;
    seen++;
    if (_grey(picture.data[i], picture.data[i + 1], picture.data[i + 2]) < 110) dark++;
  }
  return seen > 0 && dark * 2 > seen;
}

/// A switched off veil must fade the controls only: over bare ground it may show neither as a box nor as a slab.
List<String> veilFindings(SkinInventory inventory, Map<String, Pixels> pictures) {
  final grounds = pageGrounds(inventory, pictures);
  final seen = <String>{};
  final found = <String, (int, String)>{};
  for (final e in inventory.elements) {
    final name = e.picture;
    final picture = name == null ? null : pictures[name];
    final ground = grounds[e.page];
    // A definition no page places has no ground to be seen on.
    if (name == null || !name.contains('veil') || picture == null || ground == null) continue;
    if (e.page.startsWith('overlay ')) continue;
    if (!seen.add('${e.page} $name ${e.x} ${e.y} ${e.width} ${e.height}')) continue;
    var changed = 0, total = 0;
    var worst = 0.0;
    for (var y = math.max(0, e.y); y < math.min(628, e.y + e.height); y += 2) {
      for (var x = math.max(0, e.x); x < math.min(1280, e.x + e.width); x += 2) {
        final t = (y * 1280 + x) * 4;
        final s =
            ((y - e.y) * picture.height ~/ e.height * picture.width +
                (x - e.x) * picture.width ~/ e.width) *
            4;
        if (ground.data[t + 3] == 0) continue;
        final under = _grey(ground.data[t], ground.data[t + 1], ground.data[t + 2]);
        final over = _grey(picture.data[s], picture.data[s + 1], picture.data[s + 2]);
        final step = ((over - under) * picture.data[s + 3] / 255).abs();
        total++;
        // Beyond the grain of a brushed surface: an eye reads it as an edge.
        if (step > 5) {
          changed++;
          worst = math.max(worst, step);
        }
      }
    }
    // A box that cuts a corner of another surface is not a block of its own.
    if (total == 0 || changed * 4 < total) continue;
    final what =
        '${(100 * changed / total).round()}% of the bare ground under it changes by up to ${worst.round()} of 255';
    found[name] = ((found[name]?.$1 ?? 0) + 1, found[name]?.$2 ?? '$what, first ${e.where}');
  }
  return [
    for (final MapEntry(key: name, value: (count, what)) in found.entries)
      'veil shows as a block: $name at $count places, $what. Use the "veil" action for it',
  ];
}

/// Typical step between a light pixel and the one under it: the strength of a surface's grain.
double _roughness(Pixels picture) {
  final steps = List.filled(256, 0);
  var total = 0;
  for (var y = 0; y < picture.height - 1; y++) {
    for (var x = 0; x < picture.width; x++) {
      final i = (y * picture.width + x) * 4, j = i + picture.width * 4;
      final a = _grey(picture.data[i], picture.data[i + 1], picture.data[i + 2]);
      final b = _grey(picture.data[j], picture.data[j + 1], picture.data[j + 2]);
      if (a < 110 || b < 110) continue;
      steps[(a - b).abs().round().clamp(0, 255)]++;
      total++;
    }
  }
  var seen = 0, step = 0;
  while (step < 255 && (seen += steps[step]) * 2 < total) {
    step++;
  }
  return step.toDouble();
}

/// A repainted faceplate with a much coarser grain than the example picture.
List<String> grainFindings(
  SkinInventory inventory,
  Map<String, Pixels> pictures,
  List<Pixels> references,
) {
  if (references.isEmpty) return const [];
  final wanted = references.map(_roughness).reduce(math.max);
  for (final e in inventory.elements) {
    final name = e.picture;
    if (!e.background || name == null || !name.startsWith(backdropPrefix)) continue;
    final picture = pictures[name];
    if (picture == null) continue;
    final found = _roughness(picture);
    if (found > math.max(4, wanted * 2 + 1)) {
      return [
        'the surface of page ${e.page} is much coarser than the example picture (grain ${found.round()} '
            'against ${wanted.round()}): use a smoother material such as "metal.satin" for large plates',
      ];
    }
  }
  return const [];
}

/// How much is wrong with a result: the places its findings name. Rules that match nothing change no pixel.
int findingScore(List<String> findings) {
  var score = 0;
  for (final finding in findings) {
    if (finding.contains('ink rule') || finding.contains('picture rule')) {
      score += 1;
    } else if (finding.startsWith('fault ') || finding.startsWith('far from')) {
      score += 100;
    } else {
      final places = RegExp(r'(\d+) (?:times|places)').firstMatch(finding);
      score += finding.startsWith('veil ')
          ? 500
          : places == null
          ? 20
          : int.parse(places[1]!);
    }
  }
  return score;
}

/// Source-over of [source] stretched to the box; with [frames] only the middle frame of a strip.
void composite(
  Pixels target,
  Pixels source,
  int x,
  int y,
  int width,
  int height, {
  int frames = 1,
}) {
  if (width <= 0 || height <= 0) return;
  final frameHeight = source.height ~/ frames, top = frameHeight * (frames ~/ 2);
  for (var j = math.max(0, -y); j < height && y + j < target.height; j++) {
    final row = top + j * frameHeight ~/ height;
    for (var i = math.max(0, -x); i < width && x + i < target.width; i++) {
      final s = (row * source.width + i * source.width ~/ width) * 4;
      final alpha = source.data[s + 3];
      if (alpha == 0) continue;
      final t = ((y + j) * target.width + x + i) * 4;
      for (var c = 0; c < 3; c++) {
        target.data[t + c] =
            (source.data[s + c] * alpha + target.data[t + c] * (255 - alpha)) ~/ 255;
      }
      target.data[t + 3] = alpha + target.data[t + 3] * (255 - alpha) ~/ 255;
    }
  }
}

void _fill(Pixels target, String argb, int x, int y, int width, int height) {
  final value = int.parse(argb, radix: 16);
  final pixel = Pixels(
    1,
    1,
    Uint8List.fromList([value >> 16 & 255, value >> 8 & 255, value & 255, value >> 24 & 255]),
  );
  composite(target, pixel, x, y, width, height);
}

double _grey(int r, int g, int b) => .299 * r + .587 * g + .114 * b;

/// How far each element stands out from what is painted under it (0..255), in inventory order; null when
/// there is nothing to measure.
List<double?> visibility(SkinInventory inventory, Map<String, Pixels> pictures) {
  final scores = <double?>[];
  var page = '';
  var plain = _blank(), every = _blank();
  for (final e in inventory.elements) {
    if (e.page != page) {
      page = e.page;
      plain = _blank();
      every = _blank();
    }
    final picture = e.picture == null ? null : pictures[e.picture];
    double measure(Pixels ground) {
      final under = <double>[], differences = <double>[];
      for (var y = math.max(0, e.y); y < math.min(628, e.y + e.height); y += 2) {
        for (var x = math.max(0, e.x); x < math.min(1280, e.x + e.width); x += 2) {
          final t = (y * 1280 + x) * 4;
          final alpha = ground.data[t + 3] / 255;
          final below = _grey(ground.data[t], ground.data[t + 1], ground.data[t + 2]) * alpha;
          under.add(below);
          if (e.ink != null || picture == null) continue;
          final frameHeight = picture.height ~/ e.frames;
          final row = frameHeight * (e.frames ~/ 2) + (y - e.y) * frameHeight ~/ e.height;
          final s = (row * picture.width + (x - e.x) * picture.width ~/ e.width) * 4;
          final over = picture.data[s + 3] / 255;
          // Only what is drawn counts: a thin pointer on a large clear square is still seen.
          if (over < .2) continue;
          final seen = _grey(picture.data[s], picture.data[s + 1], picture.data[s + 2]) * over;
          differences.add((seen + below * (1 - over) - below).abs());
        }
      }
      if (under.isEmpty) return 0;
      if (e.ink != null) {
        under.sort();
        final median = under[under.length ~/ 2];
        final value = int.parse(e.ink!, radix: 16);
        final alpha = (value >> 24 & 255) / 255;
        final ink = _grey(value >> 16 & 255, value >> 8 & 255, value & 255);
        return (ink * alpha + median * (1 - alpha) - median).abs();
      }
      if (differences.isEmpty) return 0;
      differences.sort();
      return differences[(differences.length * .9).floor().clamp(0, differences.length - 1)];
    }

    // A veil over bare ground is meant to be invisible (veilFindings).
    if (e.background ||
        (e.picture?.startsWith(veilPrefix) ?? false) ||
        RestyleSpec.protectedPicture.hasMatch(e.picture ?? '')) {
      scores.add(null);
    } else if (e.ink == null && picture == null) {
      scores.add(null);
    } else {
      scores.add(math.max(measure(plain), measure(every)));
    }
    final targets = e.gated ? [every] : [plain, every];
    for (final target in targets) {
      if (e.background && e.fill != null) _fill(target, e.fill!, e.x, e.y, e.width, e.height);
      // A knob's ring carries the body its pointer is drawn on.
      if (picture != null && (e.background || e.kind == 'Image' || e.kind == 'Knob')) {
        composite(target, picture, e.x, e.y, e.width, e.height, frames: e.frames);
      }
    }
  }
  return scores;
}

const _readable = 60.0, _noticeable = 25.0, _unreadable = 35.0;

/// Texts that barely differ from what is under them, one line per component and colour. Dimmed states are
/// meant to be faint, so only opaque colours count.
List<String> faintTexts(SkinInventory inventory, List<double?> scores) {
  final found = <String, (int, RestyleElement)>{};
  for (var i = 0; i < inventory.elements.length; i++) {
    final e = inventory.elements[i], score = scores[i];
    // A popup drawn alone has no ground to measure against.
    if (e.page.startsWith('overlay ')) continue;
    if (e.ink == null || !e.ink!.startsWith('ff') || score == null || score >= _unreadable) {
      continue;
    }
    final key = '${e.component} ${e.ink}';
    found[key] = ((found[key]?.$1 ?? 0) + 1, found[key]?.$2 ?? e);
  }
  return [
    for (final (count, e) in found.values)
      'component "${e.component}" writes ${e.text} in #${e.ink!.substring(2)} on a ground too close to it '
          '($count times, first ${e.where})',
  ];
}

/// What could be seen before and cannot be now, one line per component and kind.
List<String> visibilityFindings(
  SkinInventory before,
  List<double?> was,
  SkinInventory after,
  List<double?> now,
) {
  final lost = <String, (int, String)>{};
  for (var i = 0; i < after.elements.length; i++) {
    final e = after.elements[i], old = was[i], next = now[i];
    if (old == null || next == null) continue;
    final limit = e.ink != null ? _readable : _noticeable;
    if (old < limit || next >= limit) continue;
    final key = '${e.component} ${e.kind} ${e.text}';
    final entry = lost[key];
    lost[key] = (
      (entry?.$1 ?? 0) + 1,
      entry?.$2 ??
          '${e.where} ${e.text}: ${e.ink != null ? 'text colour #${e.ink!.substring(2)}' : e.picture}',
    );
  }
  return [for (final v in lost.values) 'hard to see, ${v.$1} times, first ${v.$2}'];
}
