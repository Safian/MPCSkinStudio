// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';
import 'dart:math';

import 'package:crypto/crypto.dart';
import 'package:path/path.dart' as p;

import 'bridge_types.dart';
import 'skin_files.dart' show revision;
import 'skin_store.dart';

typedef DesktopAiDispatch = Future<dynamic> Function(String method, Json args);

/// Read-only capability retrieval and bounded, revisioned draft staging.
class DesktopAi {
  DesktopAi(this.store, this.dispatch, {this.referenceRoot});

  final SkinStore store;
  final DesktopAiDispatch dispatch;
  final String? referenceRoot;

  Future<Json> call(String method, Json args) async {
    try {
      final registry = await _registry(args);
      switch (method) {
        case 'aiRegistry':
          return registry;
        case 'aiContext':
          return _context(registry, args);
        case 'aiDraft':
        case 'aiNewScreens':
          if (args['catalogueDigest'] != registry['digest']) {
            throw const BridgeException('Capability catalogue or document changed.');
          }
          final result = await _stage(method, args, registry);
          return {...result, 'catalogueDigest': registry['digest']};
        default:
          throw BridgeException('Unknown AI operation: $method');
      }
    } on BridgeException {
      rethrow;
    } catch (error) {
      throw BridgeException(error.toString());
    }
  }

  static const _fixtures = {'oscui', 'lfoui', 'envui', 'filterui'};
  static const _sources = [
    'shell-mpc/ui/AGENTS.md',
    'components/AGENTS.md',
    'docs/ui-components/README.md',
  ];

  Future<Json> _data(String relative) async {
    final file = File(p.joinAll([referenceRoot!, ...relative.split('/')]));
    if (!await file.exists()) return {};
    return jsonDecode(await file.readAsString()) as Json;
  }

  Future<List<Json>> _sections(String root) async {
    final folder = Directory(p.join(root, 'docs', 'ui-components', 'screens'));
    final names = <String>[
      ..._sources,
      if (await folder.exists())
        ...(await folder
              .list(followLinks: false)
              .where((file) => file is File && p.extension(file.path) == '.md')
              .map((file) => 'docs/ui-components/screens/${p.basename(file.path)}')
              .toList()
          ..sort()),
    ];
    final sections = <Json>[];
    for (final name in names) {
      final file = File(p.joinAll([root, ...name.split('/')]));
      if (!await file.exists()) continue;
      final parts = (await file.readAsString()).split(RegExp(r'(?=^#{1,3} )', multiLine: true));
      for (final part in parts) {
        if (part.trim().isNotEmpty) {
          sections.add({'source': name, 'text': part.trim()});
        }
      }
    }
    return sections;
  }

  Future<Json> _registry(Json args) async {
    final source = args['source'] as String?;
    final generic = args['adapter'] == 'generic';
    final selection = {if (source != null) 'source': source, if (generic) 'adapter': 'generic'};
    final data = <String, dynamic>{};
    if (generic) {
      if (source == null) throw const BridgeException('Open a skin first.');
      final report = await dispatch('openGeneric', selection) as Json;
      data.addAll({
        'adapter': 'generic',
        'revision': report['revision'],
        'parameters': report['parameters'] ?? <Json>[],
        'screens': report['screens'] ?? <Json>[],
        'assets': report['assets'] ?? <Json>[],
        'gpu': [
          for (final view in _rows(report['gpu']))
            {
              for (final k in ['id', 'screen', 'rect', 'parameters', 'placement'])
                if (view.containsKey(k)) k: view[k],
            },
        ],
        'colors': <String>[],
        'native': report['definitions'] ?? <Json>[],
      });
    } else {
      final native = _rows(await dispatch('catalogue', const {}));
      final hasReference = referenceRoot != null && native.isNotEmpty;
      const overlaySource = 'shell-mpc/overlay/overlay_layout.json';
      final layout = hasReference ? await _data(overlaySource) : <String, dynamic>{};
      final colors = await dispatch('colourRoles', const {}) as Json;
      data.addAll({
        'native': [
          for (final row in native)
            {
              'id': 'native:${row['id']}',
              'metadata': row['metadata'],
              'source': 'components/native/${row['id']}/catalog.json',
            },
        ],
        'gpu': [
          for (final view in _rows(layout['views']))
            {
              'id': 'gpu:${view['name']}',
              'kind': view['kind'],
              'tab': view['tab'],
              'region': view['region'],
              'placement': 'fixed',
              'preview': _fixtures.contains(view['kind']) ? 'component-fixture' : 'placeholder',
              'source': overlaySource,
            },
        ],
        'screen': layout['screen'],
        'tabOriginY': layout['tabOriginY'],
        'parameters': hasReference ? await dispatch('resolveParameters', const {}) : <Json>[],
        'colors': colors.keys.toList()..sort(),
        'sizes': hasReference ? (await _data('components/sizes.json'))['sizes'] : null,
        'sections': hasReference ? await _sections(referenceRoot!) : <Json>[],
      });
    }
    if (source != null) {
      final factory = await dispatch('componentFactory', selection) as Json;
      final actual = await revision(store, source);
      if (factory['revision'] != actual || (generic && data['revision'] != actual)) {
        throw const BridgeException('Catalogue changed while reading.');
      }
      data['factory'] = factory;
    }
    data['digest'] = sha256.convert(utf8.encode(jsonEncode(_canonical(data)))).toString();
    return data;
  }

  static Object? _canonical(Object? data) {
    if (data is Map) {
      final keys = data.keys.cast<String>().toList()..sort();
      return {for (final key in keys) key: _canonical(data[key])};
    }
    if (data is List) return data.map(_canonical).toList();
    return data;
  }

  static List<Json> _rows(Object? data) => data is List ? data.whereType<Json>().toList() : [];

  static final _word = RegExp(r'[\p{L}\p{N}_]+', unicode: true);
  static Set<String> _words(String text) =>
      _word.allMatches(text.toLowerCase()).map((word) => word.group(0)!).toSet();

  Json _context(Json registry, Json args) {
    final words = _words(args['query'] as String);
    List<Json> relevant(Object? input, int limit) {
      final rows = _rows(input);
      final scores = [
        for (final (index, row) in rows.indexed)
          (row: row, index: index, score: _words(jsonEncode(row)).intersection(words).length),
      ];
      scores.sort((a, b) {
        final score = b.score.compareTo(a.score);
        return score != 0 ? score : a.index.compareTo(b.index);
      });
      return [for (final row in scores.take(limit)) row.row];
    }

    final factory = registry['factory'] as Json?;
    final variants = _rows(factory?['variants']);
    if (registry['adapter'] == 'generic') {
      final screens = _rows(registry['screens'])
        ..sort((a, b) {
          final tab = (a['tab'] as int).compareTo(b['tab'] as int);
          return tab == 0 ? (a['screen'] as int).compareTo(b['screen'] as int) : tab;
        });
      final start = args['start'];
      final offset = start is Json
          ? screens.indexWhere((screen) => _position(screen) == _position(start))
          : -1;
      final selection = screens.skip(max(0, offset)).take(8).toList();
      final keys = selection.map(_position).toSet();
      final full = args['full'] == true;
      return {
        'adapter': 'generic',
        'digest': registry['digest'],
        'screens': screens,
        if (full) 'refactorScreens': selection,
        'parameters': relevant(registry['parameters'], 60),
        'variants': full
            ? variants.where((v) => keys.contains(_position(v))).toList()
            : relevant(variants, 40),
        'gpu': registry['gpu'],
        'colors': registry['colors'],
        'native': registry['native'],
        'coverage': 'Observed parameter references only; plugin DSP, ranges and unexposed functions are unknown.',
      };
    }
    final sections = _rows(registry['sections']);
    final required = sections
        .where((s) => (s['source'] as String).endsWith('ui/AGENTS.md'))
        .toList();
    return {
      'digest': registry['digest'],
      'native': [
        for (final row in _rows(registry['native']))
          {'id': row['id'], 'title': (row['metadata'] as Json?)?['title'], 'source': row['source']},
      ],
      for (final key in ['gpu', 'screen', 'tabOriginY', 'colors']) key: registry[key],
      'parameters': [
        for (final row in relevant(registry['parameters'], 30))
          {
            for (final key in ['index', 'block', 'symbol', 'name']) key: row[key],
          },
      ],
      'variants': relevant(variants, 15),
      'sections': [
        ...required,
        for (final row in relevant(sections.where((s) => !required.contains(s)).toList(), 5))
          {
            ...row,
            'text': (row['text'] as String).substring(0, min((row['text'] as String).length, 1800)),
          },
      ],
    };
  }

  static (Object?, Object?) _position(Json row) => (row['tab'], row['screen']);

  Future<Json> _stage(String method, Json args, Json registry) async {
    final source = args['source'] as String;
    final output = args['output'] as String;
    final baseRevision = args['revision'] as String;
    if (await revision(store, source) != baseRevision) {
      throw const BridgeException('Stale AI proposal revision.');
    }
    final sourcePath = storePath(source);
    final outputPath = storePath(output);
    if (storeWithin(sourcePath, outputPath) ||
        storeWithin(outputPath, sourcePath) ||
        await store.exists(output)) {
      throw const BridgeException('Choose a new draft folder outside the source skin.');
    }
    final generic = args['adapter'] == 'generic';
    final mode = <String, dynamic>{if (generic) 'adapter': 'generic'};
    final newScreens = method == 'aiNewScreens';
    final batches = newScreens ? _screens(args['screens']) : _batches(args, registry);
    final token = Random.secure().nextInt(1 << 32).toRadixString(16);
    final scratch = '$outputPath.staging-$token';
    if (await store.exists(scratch)) {
      throw const BridgeException('Draft staging folder already exists.');
    }
    var current = source;
    var currentRevision = baseRevision;
    Json newScreenResult = {};
    var step = 0;

    Future<Json> apply(String operation, Json fields) async {
      final target = storeJoin(scratch, '${step++}');
      final result = await dispatch(operation, {
        'source': current,
        'output': target,
        'revision': currentRevision,
        ...mode,
        ...fields,
      }) as Json;
      if (current != source) await store.delete(current);
      current = target;
      currentRevision = result['revision'] as String;
      return result;
    }

    try {
      if (newScreens) {
        newScreenResult = await apply('createScreens', {'screens': batches});
      } else {
        for (final batch in batches) {
          final edits = _rows(batch['edits']);
          final native = edits.where((e) => e['op'] != 'setGpuBounds').toList();
          if (native.isNotEmpty) {
            await apply('applyEdits', {
              'tab': batch['tab'],
              'screen': batch['screen'],
              'edits': native,
            });
          }
          final gpu = edits.where((e) => e['op'] == 'setGpuBounds').toList();
          if (gpu.isNotEmpty) {
            final page = _rows(registry['screens']).firstWhere(
              (screen) => _position(screen) == _position(batch),
              orElse: () => throw const BridgeException('Unknown GPU screen.'),
            );
            for (final edit in gpu) {
              await apply('editGpuPlacement', {
                'view': edit['view'],
                'screen': page['name'],
                'rect': edit['rect'],
              });
            }
          }
        }
      }
      final report = await dispatch('validate', {'source': current, ...mode}) as Json;
      final diagnostics = _rows(report['diagnostics']);
      final errors = diagnostics.where((d) => d['severity'] == 'error').map((d) => d['message']);
      if (errors.isNotEmpty) {
        final details = errors.join('; ');
        throw BridgeException(
          'AI draft failed validation: ${details.substring(0, min(details.length, 1500))}',
        );
      }
      if (await revision(store, source) != baseRevision ||
          await revision(store, current) != currentRevision) {
        throw const BridgeException('Source changed during AI draft.');
      }
      await store.copyTree(current, output);
      return {
        'output': output,
        'revision': currentRevision,
        'baseRevision': baseRevision,
        'diagnostics': diagnostics,
        'installable': false,
        'batches': batches,
        if (newScreens) 'screens': newScreenResult['screens'],
      };
    } finally {
      if (await store.exists(scratch)) await store.delete(scratch);
    }
  }

  static const _fields = <String, Set<String>>{
    'setBounds': {'index', 'rect'},
    'setBinding': {'index', 'alias', 'parameter'},
    'setLabelText': {'index', 'text'},
    'setLabelColour': {'index', 'role'},
    'setQLink': {'slot', 'parameter'},
    'setQLinkDirection': {'direction'},
    'setPaletteRole': {'role', 'value'},
    'setPalettePreset': {'preset'},
    'insertInstance': {'template', 'rect'},
    'duplicateInstance': {'index', 'rect'},
    'removeInstance': {'index'},
    'reorderInstance': {'index', 'target'},
  };
  static const _genericFields = <String, Set<String>>{
    'setLabelColourValue': {'index', 'colour'},
    'setBackgroundColour': {'colour'},
    'setDirectBinding': {'index', 'parameter'},
    'setGpuBounds': {'view', 'rect'},
  };
  static const _structural = {
    'insertInstance',
    'duplicateInstance',
    'removeInstance',
    'reorderInstance',
  };
  static const _visual = {
    'setBounds',
    'setLabelText',
    'setLabelColourValue',
    'setBackgroundColour',
    'setGpuBounds',
  };

  static bool _keys(Json row, Set<String> expected) =>
      row.length == expected.length && expected.every(row.containsKey);

  List<Json> _batches(Json args, Json registry) {
    final generic = args['adapter'] == 'generic';
    final preserve = args['preserveFunctions'] == true;
    final raw = args['batches'];
    final limit = generic && preserve ? 64 : 8;
    if (raw is! List || raw.isEmpty || raw.length > limit) {
      throw BridgeException('Expected 1–$limit screen batches.');
    }
    final variants = _rows((registry['factory'] as Json?)?['variants'])
        .map((v) => (v['tab'], v['screen'], v['index']))
        .toSet();
    final positions = <(Object?, Object?)>{};
    final result = <Json>[];
    var total = 0;
    for (final (i, batch) in raw.indexed) {
      if (batch is! Json || !_keys(batch, {'tab', 'screen', 'edits'})) {
        throw const BridgeException('Invalid screen batch fields.');
      }
      final (tab, screen) = _position(batch);
      if (tab is! int || screen is! int || tab < 0 || screen < 0 || !positions.add((tab, screen))) {
        throw const BridgeException('Invalid or repeated screen batch.');
      }
      final edits = batch['edits'];
      if (edits is! List || edits.isEmpty) {
        throw const BridgeException('Expected edits.');
      }
      total += edits.length;
      if (total > (generic && preserve ? 2048 : 64)) {
        throw const BridgeException('Too many AI edits.');
      }
      final gpu = <String>{};
      final next = <Json>[];
      for (final edit in edits) {
        if (edit is! Json || edit['op'] is! String) {
          throw const BridgeException('Invalid edit.');
        }
        final op = edit['op'] as String;
        if (preserve && !_visual.contains(op)) {
          throw const BridgeException(
            'Visual refactor must preserve functional bindings and controls.',
          );
        }
        final fields = _fields[op] ?? (generic ? _genericFields[op] : null);
        if (fields == null || !_keys(edit, {'op', ...fields})) {
          throw const BridgeException('Unsupported AI edit or fields.');
        }
        if (op == 'setGpuBounds') {
          final view = edit['view'];
          if (view is! String || !gpu.add(view)) {
            throw const BridgeException('Invalid or repeated GPU edit.');
          }
        }
        if (_structural.contains(op) && (edits.length != 1 || i != raw.length - 1)) {
          throw const BridgeException('One structural edit is allowed as the final batch.');
        }
        if (op == 'insertInstance') {
          final ref = edit['template'];
          if (ref is! Json ||
              !_keys(ref, {'tab', 'screen', 'index'}) ||
              ref.values.any((v) => v is! int) ||
              !variants.contains((ref['tab'], ref['screen'], ref['index']))) {
            throw const BridgeException('Unknown factory variant.');
          }
        }
        next.add({...edit, if (edit.containsKey('rect')) 'rect': aiPixelRect(edit['rect'])});
      }
      result.add({...batch, 'edits': next});
    }
    return result;
  }

  List<dynamic> _screens(Object? screens) {
    if (screens is! List) {
      throw const BridgeException('Expected AI draft screens.');
    }
    return [
      for (final screen in screens)
        if (screen is Json && screen['placements'] is List)
          {
            ...screen,
            'placements': [
              for (final placement in screen['placements'] as List)
                if (placement is Json && placement.containsKey('rect'))
                  {...placement, 'rect': aiPixelRect(placement['rect'])}
                else
                  placement,
            ],
          }
        else
          screen,
    ];
  }
}

/// Python proposals used nearest pixel with even halves. Keep the same
/// geometry for existing model responses and draft previews.
List<int> aiPixelRect(Object? rect) {
  if (rect is! List || rect.length != 4 || rect.any((v) => v is! num || !v.isFinite)) {
    throw const BridgeException('Expected four finite numbers for an AI draft rectangle.');
  }
  int nearest(num value) {
    if (value is int) return value;
    final floor = value.floor();
    final fraction = value - floor;
    return fraction < .5 || (fraction == .5 && floor.isEven) ? floor : floor + 1;
  }

  final pixels = rect.cast<num>().map(nearest).toList();
  if (pixels[2] <= 0 || pixels[3] <= 0) {
    throw const BridgeException(
      'AI draft rectangle must be at least one pixel wide and high after rounding.',
    );
  }
  return pixels;
}
