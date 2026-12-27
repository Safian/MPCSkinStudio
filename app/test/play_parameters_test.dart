// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/parameter_settings.dart';

import 'dart:math';

import 'package:synthyboy_skin_studio/catalogue_preview.dart';
import 'package:synthyboy_skin_studio/core/parameter_catalogue.dart';
import 'package:synthyboy_skin_studio/preview_state.dart';
import 'dart:convert';
import 'dart:typed_data';

void main() {
  test('a Play title alone never supplies parameter values', () {
    final page = <String, dynamic>{'name': 'Play', 'nodes': []};
    applyCataloguePreview(page, ParameterCatalogue.none);
    expect(page['defaults'], isNull);
  });

  test('a plugin page supplies the selector and preserves an empty display', () {
    final node = <String, dynamic>{'name': 'Marker', 'previewParameter': 15};
    final page = <String, dynamic>{
      'nodes': [node],
    };
    applyCataloguePreview(
      page,
      ParameterCatalogue.fromHost({
        'parameters': [
          {'index': 15, 'name': 'Layer'},
        ],
        'pages': {
          'detail': {
            'marker': 'Marker',
            'values': {
              '15': [.5, 'Layer', ''],
            },
          },
        },
      }),
    );
    expect(page['defaults']['15'], .5);
    expect(node['pluginReading']['display'], '');
  });

  test('a saved mock is stepped and survives a live reading', () {
    final initial = ParameterSettings.fromRow(8, {
      'name': 'Time',
      'metadata': {
        'min': 2,
        'max': 12,
        'default': 6,
        'unit': 'ms',
        'interval': 2,
        'scale': 'exp_skew',
        'skew': .3,
      },
    }, null);
    final mock = initial.randomMock(Random(1));
    final state = PreviewState()
      ..settings = ParameterSettings.decode(ParameterSettings.encode({8: mock}));
    expect(state.settings[8]!.value % 2, 0);
    expect(state.settings[8]!.skew, .3);
    expect(state.settings[8]!.unit, 'ms');
    state.live = {
      8: {'value': .75},
    };
    expect(state.value(8), .75);
    state.mockMode = true;
    expect(state.value(8), mock.normalized);
  });

  test('inferDummyGateDefaults replaces dead 0.0 defaults when all gates have min > 0', () {
    final tui = Uint8List.fromList(
      utf8.encode(
        jsonEncode({
          'pageData': {
            'replacementStrings': [
              {
                'key': 'Parameter 641',
                'value': ['', 'ALL', 'BY SOURCE', 'BY DEST'],
              },
              {
                'key': 'Parameter 69',
                'value': ['Off', 'On'],
              },
            ],
            'tabs': [
              {
                'componentDefinition': {
                  'componentsData': [
                    {
                      'componentData': {'name': 'Mode'},
                      'handle remapping': {
                        'map': [
                          {'key': 'Data', 'value': 'Parameter 641'},
                        ],
                      },
                    },
                    {
                      'componentData': {'name': 'Enable'},
                      'handle remapping': {
                        'map': [
                          {'key': 'Data', 'value': 'Parameter 69'},
                        ],
                      },
                    },
                    {
                      'componentData': {'name': 'SynthParam'},
                      'handle remapping': {
                        'map': [
                          {'key': 'Data', 'value': 'Parameter 302'},
                        ],
                      },
                    },
                  ],
                },
              },
            ],
          },
        }),
      ),
    );
    final catalogue = ParameterCatalogue.fromSkin({'TUI.json': tui}, name: 'SynthyBoy');
    final page = <String, dynamic>{
      'name': 'Play',
      'nodes': [
        {
          'previewParameter': 641,
          'previewGates': [
            {'parameter': 641, 'min': 2, 'max': 2, 'steps': 4},
            {'parameter': 641, 'min': 3, 'max': 3, 'steps': 4},
          ],
        },
        {
          'previewParameter': 69,
          'previewGates': [
            {'parameter': 69, 'min': 1, 'max': 1, 'steps': 2},
          ],
        },
        {
          'previewParameter': 302,
          'previewGates': [
            {'parameter': 302, 'min': 3, 'max': 3, 'steps': 5},
            {'parameter': 302, 'min': 4, 'max': 4, 'steps': 5},
          ],
        },
        {
          'previewGates': [
            {'parameter': 77, 'min': 0, 'max': 0, 'steps': 3},
            {'parameter': 77, 'min': 1, 'max': 1, 'steps': 3},
          ],
        },
      ],
      // Simulates skin_document.dart pre-populating 0.0 for all used parameters.
      'defaults': {'641': 0.0, '69': 0.0, '302': 0.0, '77': 0.0},
    };
    final applied = applyCataloguePreview(page, catalogue);
    final count = inferDummyGateDefaults(
      page,
      readingParameters: applied.readings,
      syntheticDefaultParameters: applied.syntheticDefaults,
    );
    expect(count, 3);
    expect(page['defaults']['641'], closeTo(2 / 3, 1e-9));
    expect(page['defaults']['69'], 1.0);
    expect(page['defaults']['302'], closeTo(3 / 4, 1e-9));
    // Parameter 77 has a zero-step gate (hasZero == true), so it must stay at 0.0.
    expect(page['defaults']['77'], 0.0);
  });

  test('inferDummyGateDefaults never overrides real plugin readings and pairs minStep with steps', () {
    final page = <String, dynamic>{
      'name': 'Play',
      'nodes': [
        {
          'previewGates': [
            {'parameter': 10, 'min': 2, 'max': 2, 'steps': 4},
          ],
        },
        {
          'previewGates': [
            {'parameter': 20, 'min': 3, 'max': 3, 'steps': 10},
            {'parameter': 20, 'min': 1, 'max': 1, 'steps': 5},
          ],
        },
      ],
      'defaults': {'10': 0.0, '20': 0.0},
    };
    final count = inferDummyGateDefaults(page, readingParameters: const {10});
    expect(count, 1);
    expect(page['defaults']['10'], 0.0);
    // Uses steps=5 from the gate with min=1 (not steps=10 from the earlier gate with min=3).
    expect(page['defaults']['20'], closeTo(1 / 4, 1e-9));
  });

  test('PreviewState editGateFallback reveals gated controls in Edit mode without overriding active steps', () {
    final frameOutline = <String, dynamic>{
      'type': 'Label',
      'name': 'title',
      'previewGates': [
        {'parameter': 427, 'min': 1, 'max': 8, 'steps': 9},
      ],
    };
    final noiseKnob = <String, dynamic>{
      'type': 'Knob',
      'name': 'noise.blend',
      'previewGates': [
        {'parameter': 427, 'min': 1, 'max': 1, 'steps': 9},
      ],
    };
    final sampleKnob = <String, dynamic>{
      'type': 'Knob',
      'name': 'noise.sample',
      'previewGates': [
        {'parameter': 427, 'min': 2, 'max': 2, 'steps': 9},
      ],
    };
    final preview = PreviewState()
      ..configureEditPageGates([frameOutline, noiseKnob, sampleKnob])
      ..live = {
        427: {'value': 0.0},
      };

    // Edit mode falls back to step 1 when live=0.0 hides all interactive controls.
    expect(preview.visible(frameOutline), isTrue);
    expect(preview.visible(noiseKnob), isTrue);
    expect(preview.visible(sampleKnob), isFalse);

    // Also falls back when live=3/8 (only decorative outline matches 1..8, zero interactive controls).
    preview.live = {
      427: {'value': 3 / 8},
    };
    expect(preview.visible(noiseKnob), isTrue);
    expect(preview.visible(sampleKnob), isFalse);

    // Active step 2 (Noise Sample) is respected and not overridden.
    preview.live = {
      427: {'value': 2 / 8},
    };
    expect(preview.visible(noiseKnob), isFalse);
    expect(preview.visible(sampleKnob), isTrue);

    // Play mode (editGateFallback = false) respects live=0.0 strictly.
    preview.editGateFallback = false;
    preview.live = {
      427: {'value': 0.0},
    };
    expect(preview.visible(noiseKnob), isFalse);
    expect(preview.visible(sampleKnob), isFalse);
  });
}
