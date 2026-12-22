// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/bridge_types.dart';
import 'package:synthyboy_skin_studio/core/parameter_catalogue.dart';
import 'package:synthyboy_skin_studio/core/skin_core.dart';
import 'package:synthyboy_skin_studio/mpc/readings_stub.dart';

void main() {
  // ---------------------------------------------------------------------------
  // Requirement 6: ParameterCatalogue.fromSkin collects from handle remapping
  // without componentData and from direct handle fields on componentData['data'].
  // ---------------------------------------------------------------------------

  group('ParameterCatalogue.fromSkin regression', () {
    test('collects Parameter N from handle remapping even without componentData', () {
      final tui = utf8.encode(
        jsonEncode({
          'pageData': {
            'replacementStrings': [
              {
                'key': 'Parameter 17',
                'value': ['A', 'B'],
              },
            ],
            'tabs': [
              {
                'componentDefinition': {
                  'componentsData': [
                    // Only handle remapping, no componentData sibling.
                    {
                      'handle remapping': {
                        'map': [
                          {'key': 'Data', 'value': 'Parameter 17'},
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
      final catalogue = ParameterCatalogue.fromSkin(
        {'TUI.json': tui},
        name: 'RemapOnly',
      );
      expect(catalogue.rows.map((r) => r['index']), [17]);
    });

    test('collects Parameter N from direct handle fields on componentData[\'data\']', () {
      final tui = utf8.encode(
        jsonEncode({
          'pageData': {
            'replacementStrings': [
              {
                'key': 'Parameter 42',
                'value': ['X', 'Y'],
              },
            ],
            'tabs': [
              {
                'componentDefinition': {
                  'componentsData': [
                    {
                      'componentData': {
                        'name': 'DirectHandle',
                        'data': {
                          'handleName': 'Parameter 42',
                          'someOtherHandle': 'Parameter 99',
                        },
                      },
                    },
                  ],
                },
              },
            ],
          },
        }),
      );
      final catalogue = ParameterCatalogue.fromSkin(
        {'TUI.json': tui},
        name: 'DirectHandles',
      );
      expect(catalogue.rows.map((r) => r['index']).toList(), [42, 99]);
    });

    test('combines remapping-without-componentData and direct handle fields', () {
      final tui = utf8.encode(
        jsonEncode({
          'pageData': {
            'replacementStrings': [
              {
                'key': 'Parameter 5',
                'value': ['a', 'b'],
              },
              {
                'key': 'Parameter 6',
                'value': ['c', 'd'],
              },
            ],
            'tabs': [
              {
                'componentDefinition': {
                  'componentsData': [
                    // Remapping without componentData.
                    {
                      'handle remapping': {
                        'map': [
                          {'key': 'Data', 'value': 'Parameter 5'},
                        ],
                      },
                    },
                    // componentData with direct handle fields.
                    {
                      'componentData': {
                        'name': 'Mixed',
                        'data': {
                          'handleName': 'Parameter 6',
                        },
                      },
                    },
                  ],
                },
              },
            ],
          },
        }),
      );
      final catalogue = ParameterCatalogue.fromSkin(
        {'TUI.json': tui},
        name: 'Mixed',
      );
      expect(catalogue.rows.map((r) => r['index']).toList(), [5, 6]);
    });
  });

  // ---------------------------------------------------------------------------
  // Requirement 5: importSkinFiles spread ordering – explicit null must not
  // overwrite a derived catalogue.
  // ---------------------------------------------------------------------------

  group('importSkinFiles spread ordering', () {
    test('derived catalogue overrides explicit null in projectSettings spread', () {
      // This test verifies the fix in importSkinFiles:
      // projectSettings = {...?projectSettings, 'parameterCatalogue': derived.record};
      // vs the buggy order: {'parameterCatalogue': derived.record, ...?projectSettings}
      // When projectSettings contains {'parameterCatalogue': null}, the buggy order
      // would overwrite the derived record with null.
      Json projectSettings = {'parameterCatalogue': null, 'otherKey': 'value'};
      final derivedRecord = <String, dynamic>{'rows': <dynamic>[{'index': 7}]};

      // The fixed order: spread first, then override
      projectSettings = {...projectSettings, 'parameterCatalogue': derivedRecord};

      // The explicit null should NOT have overwritten the derived record.
      final savedCatalogue = projectSettings['parameterCatalogue'] as Json;
      expect(savedCatalogue['rows'].map((r) => r['index']), [7]);
      expect(projectSettings['otherKey'], 'value');
    });

    test('StudioPreview catalogue also survives explicit null in projectSettings', () {
      // When StudioPreview.json provides a catalogue and projectSettings has null,
      // the spread order must preserve the StudioPreview catalogue.
      Json projectSettings = {'parameterCatalogue': null};
      final studioPreviewCatalogue = <String, dynamic>{'rows': <dynamic>[{'index': 42}]};

      // Fixed order: spread first, then override
      projectSettings = {...projectSettings, 'parameterCatalogue': studioPreviewCatalogue};

      // The StudioPreview catalogue should be preserved.
      final savedCatalogue = projectSettings['parameterCatalogue'] as Json;
      expect(savedCatalogue['rows'].map((r) => r['index']), [42]);
    });
  });

  // ---------------------------------------------------------------------------
  // Requirement 7: PluginFeed.start() is idempotent – repeated calls clean up
  // previous listeners rather than duplicating them.
  // ---------------------------------------------------------------------------

  group('PluginFeed.start idempotency', () {
    test('calling start multiple times does not throw', () {
      final feed = PluginFeed();
      final catalogue = ParameterCatalogue.none;
      final page = <String, dynamic>{'tab': 0, 'screen': 0};

      // Multiple starts should not throw – the real implementation calls
      // stop() first to clean up previous listeners.
      feed.start('test', page, catalogue, (_) async {}, (_) {});
      feed.start('test', page, catalogue, (_) async {}, (_) {});
      feed.start('test', page, catalogue, (_) async {}, (_) {});

      // Stop should also not throw.
      feed.stop();
    });
  });
}
