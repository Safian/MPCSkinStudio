// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:ui' as ui;

import 'package:flutter/widgets.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/catalogue_preview.dart';
import 'package:synthyboy_skin_studio/core/parameter_catalogue.dart';
import 'package:synthyboy_skin_studio/label_layout.dart';
import 'package:synthyboy_skin_studio/parameter_settings.dart';
import 'package:synthyboy_skin_studio/play_display.dart';
import 'package:synthyboy_skin_studio/preview_state.dart';
import 'package:synthyboy_skin_studio/studio_curves.dart';
import 'package:synthyboy_skin_studio/synthyboy_offline.dart';

Map<String, dynamic> _labelNode(
  String name, {
  int? parameter,
  List<Map<String, dynamic>> gates = const [],
  List<String>? choices,
  String? handle,
}) => {
  'name': name,
  'type': 'Label',
  'handle': handle ?? (parameter == null ? null : 'Parameter $parameter'),
  'previewParameter': parameter,
  'previewGates': gates,
  'data': {'type': 'Value', 'textStyle': <String, dynamic>{}},
  if (parameter != null && choices != null)
    'labelSpec': {
      'kind': 'Value',
      'parameter': parameter,
      'min': 0,
      'max': choices.length - 1,
      'scale': 'stepped',
      'choices': choices,
    },
};

void main() {
  group('Filter 1/2 active vs inactive label twins', () {
    test('explicit previewGates govern visibility and are not suppressed offline', () {
      final offNode = _labelNode(
        'Filter Native Style F1 off',
        parameter: 32,
        gates: const [
          {'parameter': 329, 'min': 0, 'max': 1, 'steps': 4},
        ],
        choices: const ['Bypassed', 'Active'],
      );
      final onNode = _labelNode(
        'Filter Native Style',
        parameter: 279,
        gates: const [
          {'parameter': 329, 'min': 2, 'max': 3, 'steps': 4},
        ],
        choices: const ['Off', 'On'],
      );

      final preview = PreviewState()..set(329, 0.0);
      expect(preview.visible(offNode), isTrue);
      expect(preview.visible(onNode), isFalse);
      expect(previewCaption(offNode, preview), 'Bypassed');

      preview.set(329, 2 / 3);
      expect(preview.visible(offNode), isFalse);
      expect(preview.visible(onNode), isTrue);
      expect(previewCaption(onNode, preview), 'Off');
    });

    test('Filter Native Title / Title Off pair binds to Filter Native Power gate', () {
      final titleOn = _labelNode(
        'Filter Native Title',
        parameter: 1007,
        gates: const [
          {'parameter': 302, 'min': 1, 'max': 2, 'steps': 5},
        ],
        choices: const ['FILTER 1'],
      );
      final titleOff = _labelNode(
        'Filter Native Title Off',
        parameter: 1008,
        gates: const [
          {'parameter': 302, 'min': 1, 'max': 2, 'steps': 5},
        ],
        choices: const ['FILTER 1 OFF'],
      );
      final power = {
        'name': 'Filter Native Power',
        'type': 'Button',
        'previewParameter': 303,
        'previewGates': const [
          {'parameter': 302, 'min': 1, 'max': 2, 'steps': 5},
        ],
        'data': {'numButtonsInGroup': 1, 'buttonId': 1},
      };
      final page = <String, dynamic>{
        'name': 'Filter 1',
        'nodes': [titleOn, titleOff, power],
        'defaults': {'302': 0.0, '303': 0.0},
      };

      final catalogue = ParameterCatalogue.fromHost({
        'parameters': [
          {'index': 302, 'name': 'Filter View'},
          {'index': 303, 'name': 'Filter Power'},
          {'index': 1007, 'name': 'Filter Native Title'},
          {'index': 1008, 'name': 'Filter Native Title Off'},
        ],
      });
      final applied = applyCataloguePreview(page, catalogue);
      inferDummyGateDefaults(
        page,
        readingParameters: applied.readings,
        syntheticDefaultParameters: applied.syntheticDefaults,
      );

      expect(titleOn['filterGateParameter'], 303);
      expect(titleOff['filterGateParameter'], 303);
      expect(page['defaults']['303'], 1.0);

      final preview = PreviewState()
        ..defaults = {
          for (final e in (page['defaults'] as Map).entries)
            int.parse(e.key.toString()): (e.value as num).toDouble(),
        };

      // Active by default offline: active twin is visible & non-empty, off twin is hidden.
      expect(preview.visible(titleOn), isTrue);
      expect(preview.visible(titleOff), isFalse);
      expect(previewCaption(titleOn, preview), 'FILTER 1');
      expect(previewCaption(titleOff, preview), '');

      // Turning Filter Native Power off flips the active/inactive twin pair.
      preview.set(303, 0.0);
      expect(preview.visible(titleOn), isFalse);
      expect(preview.visible(titleOff), isTrue);
      expect(previewCaption(titleOn, preview), '');
      expect(previewCaption(titleOff, preview), 'FILTER 1 OFF');

      // Turning it back on restores the active twin.
      preview.set(303, 1.0);
      expect(preview.visible(titleOn), isTrue);
      expect(preview.visible(titleOff), isFalse);
      expect(previewCaption(titleOn, preview), 'FILTER 1');
      expect(previewCaption(titleOff, preview), '');
    });

    test('paired filterGateParameter defaults to active offline when no reading exists', () {
      final titleOn = _labelNode(
        'Filter Native Title',
        parameter: 1007,
        choices: const ['FILTER 2'],
      )..['filterGateParameter'] = 45;
      final titleOff = _labelNode(
        'Filter Native Title Off',
        parameter: 1008,
        choices: const ['FILTER 2 OFF'],
      )..['filterGateParameter'] = 45;

      final barePreview = PreviewState();
      expect(barePreview.visible(titleOn), isTrue);
      expect(barePreview.visible(titleOff), isFalse);
      expect(previewCaption(titleOn, barePreview), 'FILTER 2');
      expect(previewCaption(titleOff, barePreview), '');
    });

    test('orphan inactive twin without gates or filterGateParameter stays suppressed offline', () {
      final orphan = _labelNode(
        'Filter Native Legacy Off',
        parameter: 999,
        choices: const ['LEGACY OFF'],
      );
      final preview = PreviewState();
      expect(previewCaption(orphan, preview), '');
    });
  });

  group('Voice offline row metadata, step formatting, and row switching', () {
    test('SynthyBoyOffline supplies row selector choices and per-row step metadata', () {
      final rowMeta = SynthyBoyOffline.metadata(413, 'ROW');
      expect(rowMeta, isNotNull);
      expect(rowMeta!['choices'], ['PAN', 'DETUNE', 'CUTOFF', 'ENV', 'MOD 1', 'MOD 2']);
      expect(rowMeta['min'], 0);
      expect(rowMeta['max'], 5);
      expect(rowMeta['interval'], 1);

      final stepSelectorMeta = SynthyBoyOffline.metadata(414, 'STEP');
      expect(stepSelectorMeta, isNotNull);
      expect((stepSelectorMeta!['choices'] as List).length, 8);

      // Step 2 (index 1, ids 137..142) covers all 6 rows with distinct per-row units/formatting.
      final pan = ParameterSettings.fromRow(137, {
        'name': 'PAN',
        'metadata': SynthyBoyOffline.metadata(137, ''),
      }, null);
      final detune = ParameterSettings.fromRow(138, {
        'name': 'DETUNE',
        'metadata': SynthyBoyOffline.metadata(138, ''),
      }, null);
      final cutoff = ParameterSettings.fromRow(139, {
        'name': 'CUTOFF',
        'metadata': SynthyBoyOffline.metadata(139, ''),
      }, null);
      final env = ParameterSettings.fromRow(140, {
        'name': 'ENV',
        'metadata': SynthyBoyOffline.metadata(140, ''),
      }, null);
      final mod1 = ParameterSettings.fromRow(141, {
        'name': 'MOD 1',
        'metadata': SynthyBoyOffline.metadata(141, ''),
      }, null);
      final mod2 = ParameterSettings.fromRow(142, {
        'name': 'MOD 2',
        'metadata': SynthyBoyOffline.metadata(142, ''),
      }, null);

      expect(pan.formattedValue, 'R 25');
      expect(detune.formattedValue, '5 ct');
      expect(cutoff.formattedValue, '25%');
      expect(env.formattedValue, '15%');
      expect(mod1.formattedValue, '20%');
      expect(mod2.formattedValue, '-20%');

      // Step 1 (index 0, id 131) pan centers cleanly.
      final panCenter = ParameterSettings.fromRow(131, {
        'name': 'PAN',
        'metadata': SynthyBoyOffline.metadata(131, ''),
      }, null);
      expect(panCenter.formattedValue, 'C');
    });

    test('switching Voice rows offline updates visible step row and column values', () {
      final rowButtons = [
        for (var r = 0; r < 6; r++)
          {
            'name': 'row $r',
            'type': 'Button',
            'previewParameter': 413,
            'data': {'numButtonsInGroup': 6, 'buttonId': r},
          },
      ];
      final stepKnobs = [
        for (var r = 0; r < 6; r++)
          {
            'name': 'Voice Native Step Knob ${SynthyBoyOffline.voiceRows[r]} 2',
            'type': 'Knob',
            'previewParameter': 137 + r,
            'previewGates': [
              {'parameter': 413, 'min': r, 'max': r, 'steps': 6},
            ],
            'data': <String, dynamic>{},
          },
      ];
      final page = <String, dynamic>{
        'name': 'Voice',
        'nodes': [...rowButtons, ...stepKnobs],
        'defaults': {
          '413': 0.0,
          for (var r = 0; r < 6; r++) '${137 + r}': 0.0,
        },
      };

      final catalogue = ParameterCatalogue.fromHost({
        'parameters': [
          {'index': 413, 'name': 'ROW', 'metadata': SynthyBoyOffline.metadata(413, 'ROW')},
          for (var r = 0; r < 6; r++)
            {
              'index': 137 + r,
              'name': SynthyBoyOffline.voiceRows[r],
              'metadata': SynthyBoyOffline.metadata(137 + r, ''),
            },
        ],
      });
      final applied = applyCataloguePreview(page, catalogue);
      inferDummyGateDefaults(
        page,
        readingParameters: applied.readings,
        syntheticDefaultParameters: applied.syntheticDefaults,
      );

      final preview = PreviewState()
        ..defaults = {
          for (final e in (page['defaults'] as Map).entries)
            int.parse(e.key.toString()): (e.value as num).toDouble(),
        };

      for (var activeRow = 0; activeRow < 6; activeRow++) {
        preview.set(413, activeRow / 5);
        for (var r = 0; r < 6; r++) {
          expect(preview.visible(stepKnobs[r]), r == activeRow);
          expect(
            PreviewState.buttonLit(preview.value(413), rowButtons[r]['data'] as Map<String, dynamic>),
            r == activeRow,
          );
        }
      }
    });
  });

  group('inferSkinGraph and visual curve calibration', () {
    test('inferSkinGraph resolves Filter 1, Env, LFO, and Play graphs', () {
      final filterPage = <String, dynamic>{
        'name': 'Filter 1',
        'nodes': [
          {'name': 'Overlay Marker filter1 left', 'type': 'Image'},
          {'name': 'Host Curve Frame Filter 1', 'type': 'Image', 'rect': [8.0, 68.0, 1264.0, 334.0]},
          {'name': 'Filter Native Cutoff 0 F1 off', 'type': 'Knob', 'previewParameter': 33},
          {'name': 'Filter Native Cutoff 0', 'type': 'Knob', 'previewParameter': 304},
          {'name': 'Filter Native Reso 0', 'type': 'Knob', 'previewParameter': 305},
        ],
      };
      inferSkinGraph(filterPage);
      expect(filterPage['graph'], {
        'kind': 'filter1',
        'inputs': [304, 305],
      });

      final envPage = <String, dynamic>{
        'name': 'Env 1',
        'nodes': [
          {'name': 'Overlay Marker env1 left', 'type': 'Image'},
          {'name': 'Host Curve Frame Env 1', 'type': 'Image', 'rect': [8.0, 68.0, 1264.0, 332.0]},
          {'name': 'Env Native Attack Curve', 'type': 'Knob', 'previewParameter': 378},
          {'name': 'Env Native Attack', 'type': 'Knob', 'previewParameter': 374},
          {'name': 'Env Native Decay', 'type': 'Knob', 'previewParameter': 375},
          {'name': 'Env Native Sustain', 'type': 'Knob', 'previewParameter': 376},
          {'name': 'Env Native Release', 'type': 'Knob', 'previewParameter': 377},
          {'name': 'Env Native Decay Curve', 'type': 'Knob', 'previewParameter': 379},
          {'name': 'Env Native Release Curve', 'type': 'Knob', 'previewParameter': 380},
          {'name': 'Env Native Delay', 'type': 'Knob', 'previewParameter': 381},
          {'name': 'Env Native Hold', 'type': 'Knob', 'previewParameter': 382},
        ],
      };
      inferSkinGraph(envPage);
      expect(envPage['graph'], {
        'kind': 'env',
        'inputs': [374, 375, 376, 377, 378, 379, 380, 381, 382],
      });

      final lfoPage = <String, dynamic>{
        'name': 'LFO 1',
        'nodes': [
          {'name': 'Overlay Marker lfo1 left', 'type': 'Image'},
          {'name': 'Host Curve Frame LFO 1', 'type': 'Image', 'rect': [8.0, 80.0, 956.0, 438.0]},
          {'name': 'Amount', 'type': 'Slider', 'previewParameter': 709},
          {'name': 'LFO 1 Native Editor SHAPES', 'type': 'Button', 'previewParameter': 505},
          {'name': 'Waveform', 'type': 'ComboBox', 'previewParameter': 281},
          {'name': 'name', 'type': 'Label', 'handle': 'WithName[PHASE]/Parameter 292', 'previewParameter': 292},
        ],
      };
      inferSkinGraph(lfoPage);
      expect(lfoPage['graph'], {
        'kind': 'lfo1',
        'inputs': [281, 292],
      });

      final playPage = <String, dynamic>{
        'name': 'Play',
        'nodes': [
          {'name': 'Overlay Marker play1 left', 'type': 'Image'},
          {'name': 'Play Env Attack', 'type': 'Knob', 'previewParameter': 206},
          {'name': 'Play Env Decay', 'type': 'Knob', 'previewParameter': 208},
          {'name': 'Play Env Sustain', 'type': 'Knob', 'previewParameter': 209},
          {'name': 'Play Env Release', 'type': 'Knob', 'previewParameter': 210},
          {'name': 'Play Native EnvLfo SHAPE 1-3', 'type': 'ComboBox', 'previewParameter': 587},
          {'name': 'Osc Wave', 'type': 'ComboBox', 'previewParameter': 696},
        ],
      };
      inferSkinGraph(playPage);
      expect(playPage['graph'], {
        'kind': 'play',
        'inputs': [206, 208, 209, 210, 587, 696],
        'compact': false,
      });
    });

    test('computeEnvSegments and buildEnvPaths produce consistent DAHDSR geometry', () {
      const plot = Rect.fromLTWH(64, 96, 1188, 279);
      final seg = computeEnvSegments(
        plot,
        delayMs: 50,
        attackMs: 120,
        holdMs: 80,
        decayMs: 400,
        sustain: 0.7,
        releaseMs: 300,
        curveA: 0,
        curveD: -3,
        curveR: -3,
      );
      expect(seg.x.length, 7);
      expect(seg.x[0], closeTo(plot.left, 1e-6));
      expect(seg.x[6], closeTo(plot.right, 1e-6));
      expect(seg.x[1], greaterThan(seg.x[0]));
      expect(seg.x[2], greaterThan(seg.x[1]));
      expect(seg.x[3], greaterThan(seg.x[2]));
      expect(seg.x[4], greaterThan(seg.x[3]));
      expect(seg.x[5] - seg.x[4], closeTo(plot.width / 5, 1e-6));
      expect(seg.x[6], greaterThan(seg.x[5]));

      final paths = buildEnvPaths(plot, seg);
      expect(paths.line.getBounds().width, closeTo(plot.width, 1.0));
      expect(paths.fill.getBounds().height, closeTo(plot.height, 1.0));
    });

    testWidgets('studioCurves paints LFO START phase marker and EnvGraph cleanly', (tester) async {
      final lfoPage = <String, dynamic>{
        'name': 'LFO 1',
        'nodes': [
          {'name': 'Host Curve Frame LFO 1', 'type': 'Image', 'rect': [8.0, 80.0, 956.0, 438.0]},
        ],
        'graph': {
          'kind': 'lfo1',
          'inputs': [281, 292],
        },
      };
      final preview = PreviewState()
        ..set(281, 0.0)
        ..set(292, 0.25);

      final lfoWidget = studioCurves(lfoPage, preview);
      expect(lfoWidget, isNotNull);
      await tester.pumpWidget(Directionality(textDirection: TextDirection.ltr, child: lfoWidget!));
      expect(tester.takeException(), isNull);

      // Verify CustomPaint executes cleanly against a real PictureRecorder canvas.
      final paint = (tester.widget(find.byType(CustomPaint)) as CustomPaint).painter!;
      final recorder = ui.PictureRecorder();
      paint.paint(Canvas(recorder), const Size(1280, 628));
      final picture = recorder.endRecording();
      picture.dispose();

      final playPage = <String, dynamic>{
        'name': 'Play',
        'nodes': <dynamic>[],
        'graph': {
          'kind': 'play',
          'inputs': [206, 208, 209, 210, 587, -1],
          'compact': false,
        },
      };
      final playWidget = playDisplay(playPage, preview);
      expect(playWidget, isNotNull);
      await tester.pumpWidget(Directionality(textDirection: TextDirection.ltr, child: playWidget!));
      expect(tester.takeException(), isNull);
    });
  });
}
