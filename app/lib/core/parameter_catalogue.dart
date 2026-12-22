// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:typed_data';

import 'bridge_types.dart';
import 'skin_store.dart';
import '../synthyboy_offline.dart';
import 'studio_log.dart';

/// Host indices are authoritative. DSP parameter order is not a host map.
class ParameterCatalogue {
  const ParameterCatalogue._(
    this.name,
    this.rows,
    this.reference, [
    this.channel,
    this.pages = const {},
  ]);
  final String? channel;
  final Json pages;
  String? pageKey(Json page) {
    if (pages.isEmpty) return null;
    final names = (page['nodes'] as List? ?? const [])
        .whereType<Json>()
        .map((n) => n['name'])
        .toSet();
    if (pages.isNotEmpty) {
      final known = rows.map((row) => row['index']).toSet();
      if ((page['nodes'] as List? ?? const []).whereType<Json>().any(
        (n) => n['previewParameter'] is int && !known.contains(n['previewParameter']),
      )) {
        return null;
      }
    }
    final matches = pages.keys.where((key) => names.contains(pages[key]['marker']));
    return matches.length == 1 ? matches.first : null;
  }

  static Json? reading(Object? raw) {
    if (raw is! List ||
        raw.length != 3 ||
        raw[0] is! num ||
        raw[1] is! String ||
        raw[2] is! String) {
      return null;
    }
    final value = (raw[0] as num).toDouble();
    if (!value.isFinite || value < 0 || value > 1) return null;
    return {'value': value, 'name': raw[1], 'display': raw[2]};
  }

  final String name;
  final List<Json> rows;
  final bool reference;
  static const none = ParameterCatalogue._('Unbound', [], false);
  static const bundled = ParameterCatalogue._('Reference', [], true);

  static ParameterCatalogue parse(Object? data) {
    if (data == null) return none;
    if (data is Json && data['type'] == 'reference') return bundled;
    if (data is! Json || data['type'] != 'host') {
      throw const BridgeException('Unknown project parameter catalogue.');
    }
    return fromHost(data);
  }

  static Json? _metadata(Object? value) {
    if (value == null) return null;
    if (value is! Json) throw const BridgeException('Invalid parameter metadata.');
    final lo = value['min'], hi = value['max'], initial = value['default'];
    final interval = value['interval'] ?? 0;
    final options = value['choices'], unit = value['unit'];
    if (lo is! num ||
        hi is! num ||
        !lo.isFinite ||
        !hi.isFinite ||
        lo > hi ||
        initial is! num ||
        !initial.isFinite ||
        initial < lo ||
        initial > hi ||
        interval is! num ||
        interval < 0 ||
        !interval.isFinite ||
        (interval > 0 && !((hi - lo) / interval).isFinite) ||
        (unit != null && unit is! String) ||
        (options != null &&
            (options is! List || options.isEmpty || options.any((item) => item is! String)))) {
      throw const BridgeException('Invalid host range, default, interval or choice list.');
    }
    return {
      'min': lo,
      'max': hi,
      'default': initial,
      'interval': interval,
      if (value['silent'] == true) 'silent': true,
      if (value['pan'] == true) 'pan': true,
      if (value['showUnit'] == false) 'showUnit': false,
      if (value['decimals'] is int && value['decimals'] >= 0 && value['decimals'] <= 8)
        'decimals': value['decimals'],
      if (value['scale'] == 'exp_skew' &&
          value['skew'] is num &&
          value['skew'] > 0 &&
          value['skew'].isFinite) ...{
        'scale': 'exp_skew',
        'skew': value['skew'],
      },
      if (options != null) 'choices': options,
      if (unit != null) 'unit': unit,
    };
  }

  static ParameterCatalogue fromHost(Object? data, {String fallback = 'Imported'}) {
    final raw = data is Json ? data['parameters'] : data;
    final title = data is Json ? data['name'] ?? fallback : fallback;
    if (title is! String ||
        title.trim().isEmpty ||
        title.length > 128 ||
        raw is! List ||
        raw.isEmpty ||
        raw.length > 4096) {
      throw const BridgeException(
        'Choose a host catalogue with a parameters list and explicit host indices.',
      );
    }
    final seen = <int>{};
    final rows = <Json>[];
    for (final item in raw) {
      if (item is! Json) throw const BridgeException('Invalid host parameter.');
      final index = item['index'];
      final name = item['name'];
      final symbol = item['symbol'] ?? 'Parameter $index';
      if (index is! int ||
          index < 0 ||
          index >= 4096 ||
          !seen.add(index) ||
          name is! String ||
          name.trim().isEmpty ||
          name.length > 256 ||
          symbol is! String ||
          symbol.trim().isEmpty ||
          symbol.length > 256) {
        throw const BridgeException(
          'Each parameter needs a unique host index (0–4095) and a name.',
        );
      }
      rows.add({
        'index': index,
        'name': name.trim(),
        'symbol': symbol.trim(),
        'block': 'plugin',
        if (reading(item['reading']) != null) 'reading': item['reading'],
        'metadata': _metadata(item['metadata']),
      });
    }
    rows.sort((a, b) => (a['index'] as int).compareTo(b['index'] as int));
    final pages = data is Json ? data['pages'] : null;
    final channel = data is Json ? data['channel'] : null;
    if (channel != null &&
        (channel is! String || !RegExp(r'^[A-Za-z0-9_-]{1,64}$').hasMatch(channel))) {
      throw const BridgeException('Invalid preview channel.');
    }
    if (pages != null &&
        (pages is! Json ||
            pages.entries.any(
              (e) =>
                  !RegExp(r'^[a-zA-Z0-9_-]{1,64}$').hasMatch(e.key) ||
                  e.value is! Json ||
                  e.value['marker'] is! String ||
                  e.value['values'] is! Json,
            ))) {
      throw const BridgeException('Invalid preview page.');
    }
    if (pages is Json) {
      for (final page in pages.values.cast<Json>()) {
        final ranges = page['ranges'];
        if (ranges == null) continue;
        if (ranges is! Json) throw const BridgeException('Invalid preview ranges.');
        for (final key in ranges.keys.toList()) {
          ranges[key] = _metadata(ranges[key]);
        }
      }
    }
    return ParameterCatalogue._(
      title.trim(),
      rows,
      false,
      channel as String?,
      pages as Json? ?? const {},
    );
  }

  /// Derive a read-only parameter catalogue directly from native skin files
  /// (`TUI.json`, imported `defs_*.json`, and optional `Q-Links.json`) so
  /// previewing a skin does not depend on any plugin-side Studio integration.
  static ParameterCatalogue fromSkin(Map<String, Uint8List> files, {String name = 'Skin'}) {
    final watch = Stopwatch()..start();
    final indices = <int>{};
    final dataNames = <int, String>{};
    final fallbackNames = <int, String>{};
    final choices = <int, List<String>>{};
    final paramRef = RegExp(r'\bParameter (\d+)\b');
    final exactParam = RegExp(r'^Parameter (\d+)$');

    int? parseIndex(String? raw) {
      if (raw == null) return null;
      final id = int.tryParse(raw);
      return id != null && id >= 0 && id < 4096 ? id : null;
    }

    void walkNode(Object? node) {
      if (node is List) {
        for (final item in node) {
          walkNode(item);
        }
        return;
      }
      if (node is! Map) return;
      final componentData = node['componentData'];
      final remapping = node['handle remapping'];
      if (componentData is Map && remapping is Map) {
        final rawLabel = componentData['name'];
        final label = rawLabel is String ? rawLabel.trim() : '';
        final entries = remapping['map'];
        if (entries is List) {
          for (final entry in entries) {
            if (entry is! Map) continue;
            final key = entry['key'];
            final value = entry['value'];
            if (value is! String) continue;
            for (final match in paramRef.allMatches(value)) {
              final id = parseIndex(match.group(1));
              if (id == null) continue;
              indices.add(id);
              if (label.isNotEmpty) {
                if (key == 'Data') {
                  dataNames.putIfAbsent(id, () => label);
                } else {
                  fallbackNames.putIfAbsent(id, () => label);
                }
              }
            }
          }
        }
      } else if (remapping is Map) {
        // handle remapping without a sibling componentData: collect indices only.
        final entries = remapping['map'];
        if (entries is List) {
          for (final entry in entries) {
            if (entry is! Map) continue;
            final value = entry['value'];
            if (value is! String) continue;
            for (final match in paramRef.allMatches(value)) {
              final id = parseIndex(match.group(1));
              if (id != null) indices.add(id);
            }
          }
        }
      }
      // Direct parameter handle fields on componentData['data'].
      if (componentData is Map) {
        final data = componentData['data'];
        if (data is Map) {
          for (final entry in data.entries) {
            final key = entry.key;
            if (key is String &&
                (key == 'handleName' || key.endsWith('Handle'))) {
              final value = entry.value;
              if (value is String) {
                for (final match in paramRef.allMatches(value)) {
                  final id = parseIndex(match.group(1));
                  if (id != null) indices.add(id);
                }
              }
            }
          }
        }
      }
      final bounds = node['bounds'];
      if (bounds is Map) {
        final handles = bounds['additionalInvalidatingHandles'];
        if (handles is List) {
          for (final handle in handles) {
            if (handle is! String) continue;
            for (final match in paramRef.allMatches(handle)) {
              final id = parseIndex(match.group(1));
              if (id != null) indices.add(id);
            }
          }
        }
      }
      for (final value in node.values) {
        walkNode(value);
      }
    }

    Object? decodeJson(Uint8List? bytes) {
      if (bytes == null) return null;
      try {
        return jsonDecode(utf8.decode(bytes));
      } catch (_) {
        return null;
      }
    }

    final tui = decodeJson(files['TUI.json']);
    if (tui is Map) {
      final pageData = tui['pageData'];
      if (pageData is Map) {
        final replacements = pageData['replacementStrings'];
        if (replacements is List) {
          for (final entry in replacements) {
            if (entry is! Map) continue;
            final key = entry['key'];
            final value = entry['value'];
            if (key is! String || value is! List || value.isEmpty) continue;
            final match = exactParam.firstMatch(key);
            final id = parseIndex(match?.group(1));
            if (id == null) continue;
            final options = value.whereType<String>().toList();
            if (options.length == value.length) {
              indices.add(id);
              choices.putIfAbsent(id, () => options);
            }
          }
        }
      }
      walkNode(tui);
    }

    for (final entry in files.entries) {
      if (entry.key == 'TUI.json' ||
          entry.key == 'Q-Links.json' ||
          !entry.key.endsWith('.json') ||
          entry.key.contains('/')) {
        continue;
      }
      walkNode(decodeJson(entry.value));
    }

    final qlinks = decodeJson(files['Q-Links.json']);
    if (qlinks is Map) {
      void collectQLinks(Object? map) {
        if (map is! Map) return;
        for (final value in map.values) {
          if (value is int && value >= 0 && value < 4096) indices.add(value);
        }
      }

      final screenMode = qlinks['Screen Mode Q-Links'];
      if (screenMode is Map && screenMode['map'] is List) {
        for (final row in screenMode['map'] as List) {
          if (row is Map) collectQLinks(row['Q-Links']);
        }
      }
      collectQLinks(qlinks['Program Mode Q-Links']);
    }

    // Plugin captions (`WithName[CUTOFF]/Parameter 304`) are the names the live
    // plugin reports, so they win over component names.
    final captionNames = <int, String>{};
    final captionRef = RegExp(r'WithName\[([^\]]+)\]/Parameter (\d+)');
    for (final entry in files.entries) {
      if (!entry.key.endsWith('.json') || entry.key.contains('/')) continue;
      final text = utf8.decode(entry.value, allowMalformed: true);
      for (final match in captionRef.allMatches(text)) {
        final id = parseIndex(match.group(2));
        final caption = match.group(1)!.trim();
        if (id != null && caption.isNotEmpty) captionNames.putIfAbsent(id, () => caption);
      }
    }
    if (indices.isEmpty) return none;
    final sorted = indices.toList()..sort();
    final rows = <Json>[];
    for (final id in sorted) {
      var label = captionNames[id] ?? dataNames[id] ?? fallbackNames[id] ?? 'Parameter $id';
      if (label.length > 256) label = label.substring(0, 256);
      final options = choices[id];
      final offline = options == null ? SynthyBoyOffline.metadata(id, label) : null;
      final metadata = offline ?? (options != null
          ? <String, dynamic>{
              'min': 0,
              'max': options.length > 1 ? options.length - 1 : 0,
              'default': 0,
              'interval': options.length > 1 ? 1 : 0,
              'choices': options,
            }
          : <String, dynamic>{'min': 0, 'max': 1, 'default': 0.5, 'interval': 0});
      rows.add({
        'index': id,
        'name': label,
        'symbol': 'Parameter $id',
        'block': 'plugin',
        'metadata': metadata,
      });
    }
    final title = name.trim().isEmpty
        ? 'Skin'
        : name.trim().length > 128
        ? name.trim().substring(0, 128)
        : name.trim();
    final emptyChoices = [
      for (final entry in choices.entries)
        if (entry.value.any((item) => item.trim().isEmpty)) entry.key,
    ]..sort();
    StudioLog.info(
      'catalogue',
      'fromSkin($title): ${rows.length} params, ${choices.length} choice lists'
          '${emptyChoices.isEmpty ? '' : ', empty-entry choices: $emptyChoices'}',
      durationMs: watch.elapsedMilliseconds,
    );
    return ParameterCatalogue._(title, rows, false);
  }

  static Future<ParameterCatalogue> fromStore(
    SkinStore store,
    String root, {
    required String name,
  }) async {
    final files = <String, Uint8List>{};
    final normalRoot = storePath(root);
    for (final filePath in await store.list(normalRoot)) {
      final rel = filePath.startsWith('$normalRoot/')
          ? filePath.substring(normalRoot.length + 1)
          : filePath;
      if (rel.contains('/') || !rel.endsWith('.json')) continue;
      final bytes = await store.read(filePath);
      if (bytes != null) files[rel] = bytes;
    }
    return fromSkin(files, name: name);
  }

  ParameterCatalogue syncWithSkin(ParameterCatalogue derived) {
    if (reference) return this;
    if (pages.isEmpty) return derived;
    final existing = {for (final row in rows) row['index'] as int: row};
    final derivedMap = {for (final row in derived.rows) row['index'] as int: row};
    final indices = derivedMap.keys.toList()..sort();
    final merged = <Json>[
      for (final id in indices) existing[id] ?? derivedMap[id]!,
    ];
    return ParameterCatalogue._(name, merged, false, channel, pages);
  }

  Json? get record => reference
      ? {'type': 'reference'}
      : rows.isEmpty
      ? null
      : {
          'type': 'host',
          'name': name,
          'parameters': rows,
          if (channel != null) 'channel': channel,
          if (pages.isNotEmpty) 'pages': pages,
        };

  Future<void> save(SkinStore store, Json project) async {
    final skin = storePath(project['path'] as String);
    if (!skin.endsWith('/skin')) throw const BridgeException('Invalid project folder.');
    final path = storeJoin(skin.substring(0, skin.length - 5), 'project.json');
    final bytes = await store.read(path);
    if (bytes == null) throw const BridgeException('Missing project manifest.');
    final current = jsonDecode(utf8.decode(bytes)) as Json;
    if (current['id'] != project['id'] || current['format'] != 'native') {
      throw const BridgeException('The project changed. Refresh the list.');
    }
    current['parameterCatalogue'] = record;
    await store.write(path, utf8.encode('${jsonEncode(current)}\n'));
  }
}
