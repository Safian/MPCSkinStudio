// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';

import 'bridge_types.dart';
import 'lossless_json.dart';
import 'plugin_export_layout.dart';
import 'skin_document.dart';
import 'skin_files.dart';
import 'skin_folder_export.dart';
import 'skin_store.dart';
import 'skin_structure.dart';
import 'skin_validation.dart' as validation;

const parameterFile = 'studio-parameters.json';
const _imageFields = {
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

Map<int, Json> _declared(List<int> bytes) {
  if (bytes.length > 2 * 1024 * 1024) throw const CoreError('Oversized parameter catalogue.');
  final value = jsonDecode(utf8.decode(bytes));
  if (value is! Json ||
      value.length != 1 ||
      value['parameters'] is! List ||
      (value['parameters'] as List).length > 20000) {
    throw const CoreError('Expected a parameters list with explicit indices and names.');
  }
  final rows = <int, Json>{};
  for (final item in value['parameters'] as List) {
    if (item is! Json || item.keys.any((key) => !const {'index', 'name', 'group'}.contains(key))) {
      throw const CoreError('Expected index, name and optional group.');
    }
    final index = item['index'], name = item['name'], group = item['group'] ?? 'Declared';
    if (index is! int ||
        index < 0 ||
        rows.containsKey(index) ||
        name is! String ||
        name.trim().isEmpty ||
        name.trim().length > 256 ||
        group is! String ||
        group.trim().isEmpty ||
        group.trim().length > 128) {
      throw const CoreError('Invalid or duplicate declared parameter.');
    }
    rows[index] = {
      'index': index,
      'name': name,
      'block': group,
      'symbol': 'Parameter $index',
      'metadata': {'source': parameterFile, 'status': 'userDeclared'},
      'occurrences': <Json>[],
    };
  }
  return rows;
}

Map<int, Json> _observed(Json page, Object? qlinks) {
  final rows = <int, Json>{};
  void add(Object? value, Json origin) {
    if (value is! int || value < 0) return;
    final row = rows.putIfAbsent(
      value,
      () => {
        'index': value,
        'name': 'Parameter $value',
        'symbol': 'Parameter $value',
        'block': 'Observed',
        'metadata': null,
        'occurrences': <Json>[],
      },
    );
    final occurrences = row['occurrences'] as List<Json>;
    if (!occurrences.any((other) => jsonEncode(other) == jsonEncode(origin))) {
      occurrences.add(origin);
    }
  }

  void handle(Object? value, Json origin) {
    if (value is! String) return;
    final operand = RegExp(r'(?:^|/)Parameter (\d+)$').firstMatch(value);
    if (operand != null) add(int.tryParse(operand[1]!), origin);
  }

  void scan(Object? node, Json origin) {
    for (final part in walkValues(node).whereType<Json>()) {
      for (final entry in part.entries) {
        if (entry.key == 'handleName' || entry.key.endsWith('Handle')) handle(entry.value, origin);
        if (entry.key == 'additionalInvalidatingHandles' && entry.value is List) {
          for (final value in entry.value as List) {
            handle(value, origin);
          }
        }
      }
      final mapping = part['handle remapping'];
      if (mapping is Json && mapping['map'] is List) {
        for (final remap in (mapping['map'] as List).whereType<Json>()) {
          handle(remap['value'], origin);
        }
      }
    }
  }

  for (final tab in (page['tabs'] as List? ?? const []).whereType<Json>()) {
    final origin = {
      'tab': tab['fnKeyIndex'],
      'screen': tab['fnKeySubIndex'],
      'page': tab['tabName'],
    };
    final definition = tab['componentDefinition'];
    if (definition is! Json) continue;
    scan(definition['actions'], origin);
    final controls = definition['componentsData'];
    if (controls is! List) continue;
    for (final (i, entry) in controls.indexed) {
      if (entry is! Json || entry['componentData'] is! Json) continue;
      final data = entry['componentData'] as Json;
      scan(entry, {...origin, 'index': i, 'control': data['name'], 'type': data['type']});
    }
  }
  final definitions = page['componentDefinitions'];
  if (definitions is Json && definitions['localComponentDefinitions'] is List) {
    for (final def in (definitions['localComponentDefinitions'] as List).whereType<Json>()) {
      scan(def['value'], {'definition': def['key']});
    }
  }
  if (qlinks is Json) {
    final screenMode = qlinks['Screen Mode Q-Links'];
    if (screenMode is Json && screenMode['map'] is List) {
      for (final row in (screenMode['map'] as List).whereType<Json>()) {
        final tab = row['Tab'], screen = row['SubTab'], assignments = row['Q-Links'];
        if (tab is! int || screen is! int || assignments is! Json) continue;
        assignments.forEach(
          (slot, index) => add(index, {'tab': tab - 1, 'screen': screen - 1, 'slot': slot}),
        );
      }
    }
    final program = qlinks['Program Mode Q-Links'];
    if (program is Json) {
      program.forEach((slot, index) => add(index, {'mode': 'program', 'slot': slot}));
    }
  }
  return rows;
}

Future<Json> inspectGeneric(SkinStore store, String input, {bool editing = false}) async {
  final source = storePath(input);
  final expected = await revision(store, source);
  final format = await layoutFormat(store, source);
  var nativeStore = store;
  var native = source;
  if (format == 'modular') {
    final memory = MemorySkinStore();
    native = '/native';
    for (final entry in nativePluginLayout(await readLayout(store, source)).entries) {
      await memory.write(storeJoin(native, entry.key), entry.value);
    }
    nativeStore = memory;
  }
  final merged = await loadSkinTui(
    nativeStore,
    storeJoin(native, nativeFiles.first),
    requireListed: false,
  );
  final page = merged.page;
  final description = (page['info'] as Json?)?['type'];
  final screens = <Json>[
    for (final tab in (page['tabs'] as List? ?? const []).whereType<Json>())
      if (tab['tabName'] is String && tab['fnKeyIndex'] is int && tab['fnKeySubIndex'] is int)
        {
          'name': tab['tabName'],
          'tab': tab['fnKeyIndex'],
          'screen': tab['fnKeySubIndex'],
          'version': tab['version'],
          'rootType': switch (tab['version']) {
            1 => 'inline',
            2 || 3 => 'named',
            _ => 'unknown',
          },
          'rect': nativeArtboard(tab),
        },
  ];

  final assets = <String>{};
  for (final part in walkValues(page).whereType<Json>()) {
    for (final key in _imageFields) {
      final image = part[key];
      if (image is String && image.isNotEmpty) assets.add(image);
    }
  }
  final files = {for (final path in await nativeStore.list(native)) storeRelative(native, path)};
  final checked = await validation.validate(nativeStore, native, generic: true);
  final structural = (checked['diagnostics'] as List).cast<Json>();
  final qpath = storeJoin(native, nativeFiles.last);
  final qlinksPresent = files.contains(nativeFiles.last);
  final Object? qlinks = qlinksPresent ? plain(await readDoc(nativeStore, qpath)) : null;
  final rows = _observed(page, qlinks);
  final diagnostics = <Json>[
    for (final error in structural) {...error, 'code': 'source.structure'},
    if (!qlinksPresent)
      {
        'code': 'qlink.missing',
        'severity': 'warning',
        'path': nativeFiles.last,
        'message': 'No Q-Link file. Q-Link editing is unavailable.',
      },
  ];
  try {
    final bytes = await nativeStore.read(storeJoin(native, parameterFile));
    if (bytes != null) {
      for (final entry in _declared(bytes).entries) {
        rows[entry.key] = {
          ...entry.value,
          'occurrences': rows[entry.key]?['occurrences'] ?? <Json>[],
        };
      }
    }
  } on Exception catch (error) {
    diagnostics.add({
      'code': 'parameter.metadata',
      'severity': 'error',
      'path': parameterFile,
      'message': '$error',
    });
  }
  final editable =
      screens.isNotEmpty &&
      description == 'CompleteDescription' &&
      screens.every((screen) => screen['rootType'] == 'inline') &&
      diagnostics.every((d) => d['severity'] != 'error');
  if (editing && !editable) {
    throw const CoreError(
      'Generic editing requires a compatible complete inline layout. Inspect it read-only first.',
    );
  }
  if (await revision(store, source) != expected) {
    throw const CoreError('Source changed during inspection.');
  }
  final ordered = rows.keys.toList()..sort();
  return {
    'adapter': 'generic',
    'format': format,
    'revision': expected,
    'description': description,
    'screens': screens,
    'qlinksPresent': qlinksPresent,
    'definitions': [
      for (final entry in merged.sources.entries) {'id': entry.key, 'source': entry.value},
    ],
    'assets': [
      for (final name in assets.toList()..sort()) {'path': name, 'available': files.contains(name)},
    ],
    'parameters': [for (final index in ordered) rows[index]!],
    'gpu': <Json>[],
    'diagnostics': diagnostics,
    'installable': false,
    'availability': editing ? 'draftOnly' : 'readOnly',
    'structure': editable ? 'valid' : 'unverified',
    'genericSchema': editable ? 'valid' : 'unverified',
    'referenceSchema': {'status': 'unverified', 'diagnostics': structural},
  };
}

Future<Json> importParameterCatalogue(SkinStore store, Json args) async {
  final source = args['source'] as String;
  final output = args['output'] as String;
  final expected = args['revision'] as String;
  final report = await inspectGeneric(store, source, editing: true);
  if (report['revision'] != expected) throw const CoreError('Stale catalogue source.');
  final bytes = await store.read(args['metadata'] as String);
  if (bytes == null) throw const CoreError('Choose an existing parameter catalogue.');
  _declared(bytes);
  await publish(store, output, source, (stage) async {
    await copyResources(store, source, stage);
    if (await revision(store, stage) != expected) {
      throw const CoreError('Source changed during staging.');
    }
    await store.write(
      storeJoin(stage, report['format'] == 'modular' ? 'resources/$parameterFile' : parameterFile),
      bytes,
    );
    await inspectGeneric(store, stage, editing: true);
    if (await revision(store, source) != expected) {
      throw const CoreError('Source changed during catalogue import.');
    }
  });
  return {
    'output': output,
    'revision': await revision(store, output),
    'baseRevision': expected,
    'diagnostics': report['diagnostics'],
    'installable': false,
  };
}
