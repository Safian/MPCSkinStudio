// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:synthyboy_skin_studio/catalogue_preview.dart';

import 'dart:convert';

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/parameter_catalogue.dart';
import 'package:synthyboy_skin_studio/core/skin_core.dart';
import 'package:synthyboy_skin_studio/core/studio_log.dart';
import 'package:synthyboy_skin_studio/parameter_settings.dart';

void main() {
  test('host preview applies sparse defaults to overlays and preserves other values', () {
    final catalogue = ParameterCatalogue.fromHost([
      {
        'index': 42,
        'name': 'Pan',
        'metadata': {'min': -100, 'max': 100, 'default': 0},
      },
    ]);
    final node = <String, dynamic>{'previewParameter': 42};
    final other = <String, dynamic>{'previewParameter': 5};
    final page = <String, dynamic>{
      'nodes': [other],
      'overlays': {
        'setup': [node],
      },
      'defaults': {'5': 0.8},
    };
    applyCataloguePreview(page, catalogue);
    expect(page['defaults'], {'5': 0.8, '42': 0.5});
    expect(node['hostName'], 'Pan');
    expect(other.containsKey('hostPreview'), isFalse);
  });

  test('sparse host indices survive project save and unbinding leaves skin alone', () async {
    final store = MemorySkinStore();
    const file = 'projects/demo/project.json';
    final record = <String, dynamic>{
      'id': 'demo',
      'format': 'native',
      'kind': 'archive',
      'name': 'Original',
    };
    await store.write(file, utf8.encode(jsonEncode(record)));
    final project = {...record, 'path': 'projects/demo/skin'};
    final catalogue = ParameterCatalogue.fromHost([
      {'index': 39, 'name': 'Level'},
      {
        'index': 2,
        'name': 'Cutoff',
        'metadata': {
          'min': 0,
          'max': 1,
          'default': 0,
          'choices': ['Low', 'High'],
        },
      },
    ]);
    await catalogue.save(store, project);
    Json read() => jsonDecode(utf8.decode(store.files[file]!)) as Json;
    expect(ParameterCatalogue.parse(read()['parameterCatalogue']).rows.map((row) => row['index']), [
      2,
      39,
    ]);
    expect(
      ParameterCatalogue.parse(read()['parameterCatalogue']).rows.first['metadata']['choices'],
      ['Low', 'High'],
    );
    await ParameterCatalogue.none.save(store, project);
    expect(read(), {...record, 'parameterCatalogue': null});
    expect(store.files.keys, [file]);
  });

  test('rejects duplicate host indices, DSP-only lists and out-of-range indices', () {
    for (final data in [
      [
        {'index': 0, 'name': 'One'},
        {'index': 0, 'name': 'Two'},
      ],
      {
        'params': [
          {'key': 'DSP'},
        ],
      },
      [
        {'index': 4096, 'name': 'Off the end'},
      ],
    ]) {
      expect(() => ParameterCatalogue.fromHost(data), throwsA(isA<BridgeException>()));
    }
  });

  test('derives parameter catalogue directly from TUI.json and Q-Links.json', () {
    final tui = utf8.encode(
      jsonEncode({
        'pageData': {
          'replacementStrings': [
            {
              'key': 'Parameter 55',
              'value': ['Filter 1', 'Filter 2'],
            },
          ],
          'tabs': [
            {
              'componentDefinition': {
                'componentsData': [
                  {
                    'componentData': {'name': 'Routing'},
                    'handle remapping': {
                      'map': [
                        {'key': 'Data', 'value': 'Parameter 55'},
                      ],
                    },
                  },
                  {
                    'componentData': {'name': 'Cutoff'},
                    'handle remapping': {
                      'map': [
                        {'key': 'Data', 'value': 'Parameter 88'},
                      ],
                    },
                  },
                ],
              },
            },
          ],
        },
      }),
    );
    final qlinks = utf8.encode(
      jsonEncode({
        'Screen Mode Q-Links': {
          'map': [
            {
              'Tab': 1,
              'SubTab': 1,
              'Q-Links': {'Q-Link 1': 214},
            },
          ],
        },
      }),
    );
    final catalogue = ParameterCatalogue.fromSkin({
      'TUI.json': tui,
      'Q-Links.json': qlinks,
    }, name: 'Demo');
    expect(catalogue.name, 'Demo');
    expect(catalogue.rows.map((r) => r['index']), [55, 88, 214]);
    expect(catalogue.rows[0]['name'], 'Routing');
    expect(catalogue.rows[0]['metadata']['choices'], ['Filter 1', 'Filter 2']);
    expect(catalogue.rows[1]['name'], 'Cutoff');
    expect(catalogue.rows[1]['metadata']['default'], 8000);
    expect(catalogue.rows[1]['metadata']['min'], 20);
    expect(catalogue.rows[1]['metadata']['max'], 20000);
    expect(catalogue.rows[1]['metadata']['unit'], 'Hz');
    expect(catalogue.rows[2]['name'], 'Parameter 214');
    expect(catalogue.rows[2]['metadata']['default'], 0.5);
  });

  test('empty choice entry (Parameter 641) preserves indices and stepped mapping', () {
    StudioLog.clear();
    final tui = utf8.encode(
      jsonEncode({
        'pageData': {
          'replacementStrings': [
            {
              'key': 'Parameter 641',
              'value': ['', 'ALL', 'BY SOURCE', 'BY DEST'],
            },
          ],
          'tabs': [
            {
              'componentDefinition': {
                'componentsData': [
                  {
                    'componentData': {'name': 'Filter Mode'},
                    'handle remapping': {
                      'map': [
                        {'key': 'Data', 'value': 'Parameter 641'},
                      ],
                    },
                  },
                ],
              },
            },
          ],
        },
      }),
    );
    final catalogue = ParameterCatalogue.fromSkin({'TUI.json': tui}, name: 'SynthyBoy');
    final node = <String, dynamic>{'previewParameter': 641};
    final page = <String, dynamic>{
      'name': 'Mod',
      'nodes': [node],
      'defaults': {'641': 0.0},
    };
    final applied = applyCataloguePreview(page, catalogue);
    final setting = node['hostPreview'] as ParameterSettings;
    expect(setting.choices, ['', 'ALL', 'BY SOURCE', 'BY DEST']);
    expect(setting.min, 0);
    expect(setting.max, 3);
    expect(setting.step, 1);
    expect(setting.formatNormalized(0.0), '');
    expect(setting.formatNormalized(1 / 3), 'ALL');
    expect(setting.formatNormalized(2 / 3), 'BY SOURCE');
    expect(setting.formatNormalized(1.0), 'BY DEST');
    expect(setting.snapNormalized(0.35), closeTo(1 / 3, 1e-9));
    expect(applied.syntheticDefaults, contains(641));
    expect(ParameterSettings.decode(ParameterSettings.encode({641: setting}))[641]!.choices, [
      '',
      'ALL',
      'BY SOURCE',
      'BY DEST',
    ]);
  });

  test('one malformed catalogue row does not abort applyCataloguePreview', () {
    StudioLog.clear();
    final badCatalogue = ParameterCatalogue.fromHost([
      {
        'index': 10,
        'name': 'Broken',
        'metadata': {'min': 0, 'max': 1, 'default': 0, 'interval': 0, 'scale': 'linear'},
      },
      {
        'index': 641,
        'name': 'Filter Mode',
        'metadata': {
          'min': 0,
          'max': 3,
          'default': 0,
          'interval': 1,
          'choices': ['', 'ALL', 'BY SOURCE', 'BY DEST'],
        },
      },
    ]);
    // Inject a broken row after fromHost validation to simulate corrupt metadata at preview time.
    final brokenRow = badCatalogue.rows.first;
    (brokenRow['metadata'] as Json)['min'] = double.nan;
    // Wait: max > min is false for NaN, so also force an invalid choice range check inside ParameterSettings.checked():
    (brokenRow['metadata'] as Json)['min'] = 0;
    (brokenRow['metadata'] as Json)['max'] = 5;
    (brokenRow['metadata'] as Json)['choices'] = ['A', 'B'];
    (brokenRow['metadata'] as Json)['interval'] = 0.0;
    (brokenRow['metadata'] as Json)['skew'] = 0.0;
    // Trigger BridgeException inside ParameterSettings.checked() via invalid choice list length / empty name:
    brokenRow['name'] = '   ';

    final badNode = <String, dynamic>{'previewParameter': 10};
    final goodNode = <String, dynamic>{'previewParameter': 641};
    final page = <String, dynamic>{
      'name': 'Play',
      'nodes': [badNode, goodNode],
    };
    applyCataloguePreview(page, badCatalogue);
    expect(badNode['hostPreview'], isNull);
    expect(goodNode['hostPreview'], isA<ParameterSettings>());
    expect((goodNode['hostPreview'] as ParameterSettings).choices, [
      '',
      'ALL',
      'BY SOURCE',
      'BY DEST',
    ]);
    expect(StudioLog.filtered(errorsOnly: true).any((e) => e.message.contains('parameter 10')), isTrue);
  });
}
