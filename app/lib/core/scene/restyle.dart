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
    return {
      'pages': pages,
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

  /// `keep`, `tint` (dark to [from], light to [to]), `material` (fill with [material]), `window` (dark glass
  /// [from]) or `knob` (redraw a rotating film strip as [look] with the arc colour [to]).
  final String action;
  final String? material, from, to, look;

  bool matches(String name) => _glob(pattern).hasMatch(name);

  static const actions = {'keep', 'tint', 'material', 'window', 'knob'};
}

class RestyleSpec {
  RestyleSpec(this.note, this.colors, this.theme, this.pictures, [this.inks = const []]);

  /// Applied before [colors].
  final List<InkRule> inks;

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
    return RestyleSpec(
      '${json['note'] ?? ''}',
      colours('colors', keys: true),
      colours('theme'),
      rules,
      inks,
    );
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
          final next = inks.where((rule) => rule.from == now).firstOrNull?.to ?? spec.colors[now];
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
    if (!has(hashes, e.key) || identical(e.value, before[e.key])) continue;
    replace(hashes, e.key, sha256.convert(e.value).toString());
    changed = true;
  }
  return changed ? {...after, 'manifest.json': Uint8List.fromList(dumpsBytes(tree))} : after;
}

Object? _shape(Object? node) => node is Map
    ? {for (final e in node.entries) e.key: _isColourKey('${e.key}') ? '' : _shape(e.value)}
    : node is List
    ? [for (final item in node) _shape(item)]
    : node;

/// Files whose structure differs: anything but colour values and picture pixels. Empty when nothing was lost.
List<String> structureChanges(SkinFiles before, SkinFiles after) {
  final findings = <String>[
    for (final name in before.keys)
      if (!after.containsKey(name)) '$name is gone',
    for (final name in after.keys)
      if (!before.containsKey(name)) '$name is new',
  ];
  for (final name in before.keys) {
    final next = after[name];
    // The theme file holds colours only by intent and the manifest holds hashes of the changed files.
    if (next == null || name.endsWith('colors.json') || name == 'manifest.json') continue;
    if (name.endsWith('.json')) {
      String shape(Uint8List bytes) => jsonEncode(_shape(jsonDecode(utf8.decode(bytes))));
      if (shape(before[name]!) != shape(next)) findings.add('$name changed more than colours');
    }
  }
  return findings;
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
      differences.sort();
      return differences[(differences.length * .98).floor().clamp(0, differences.length - 1)];
    }

    if (e.background || RestyleSpec.protectedPicture.hasMatch(e.picture ?? '')) {
      scores.add(null);
    } else if (e.ink == null && picture == null) {
      scores.add(null);
    } else {
      scores.add(math.max(measure(plain), measure(every)));
    }
    final targets = e.gated ? [every] : [plain, every];
    for (final target in targets) {
      if (e.background && e.fill != null) _fill(target, e.fill!, e.x, e.y, e.width, e.height);
      if (picture != null && (e.background || e.kind == 'Image')) {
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
