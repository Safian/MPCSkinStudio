// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:synthyboy_skin_studio/canvas.dart';
import 'package:synthyboy_skin_studio/document.dart';
import 'package:synthyboy_skin_studio/tool_bridge.dart';

import 'document_test.dart' show FakeBridge;

Json node(
  String id,
  String type,
  Json data, {
  List<Json> gates = const [],
  Json? bounds,
  int? parameter,
  List<double> rect = const [10, 10, 100, 40],
}) => {
  'id': id,
  'type': type,
  'name': id,
  'editable': false,
  'topIndex': 0,
  'rect': rect,
  'data': data,
  'gates': <Json>[],
  'previewGates': gates,
  'bounds': bounds ?? {'whenVisible': 'Always'},
  'preview': 'native-primitive',
  'previewParameter': parameter,
  'previewMeterPeak': parameter,
  'previewMeterRms': parameter,
  'unsupportedGates': 0,
};

class PreviewBridge extends FakeBridge {
  @override
  Future<dynamic> call(String method, [Json args = const {}]) async {
    final result = await super.call(method, args);
    if (method != 'renderProjection') return result;
    return {
      ...result as Json,
      'rect': [0, 0, 1280, 628],
      'name': 'FX',
      'assetRoot': '',
      'background': null,
      'qlinks': {},
      'overlays': {
        'nativeListOverlay': [
          node('overlay:nativeListOverlay/0', 'Label', {
            'text': 'Row',
            'textStyle': <String, dynamic>{},
          }),
        ],
      },
      'nodes': [
        node('root/0', 'Indicator', {
          'onImage': 'on.png',
          'offImage': 'off.png',
          'indicatorId': 1,
          'numIndicatorsInGroup': 2,
        }, parameter: 5),
        node('root/1', 'Slider', {
          'sliderType': 'TrackAndThumb',
          'direction': 'Vertical',
          'thumbImage': 'thumb.png',
          'revealedImage': 'rev.png',
          'revealType': 'Bipolar',
        }, parameter: 5),
        node('root/2', 'Slider', {
          'sliderType': 'ColourBar',
          'direction': 'Horizontal',
          'valueColour': 'ffd31145',
          'isBipolar': true,
        }, parameter: 5),
        node('root/3', 'Meter', {
          'direction': 'UpDown',
          'inactiveImage': 'a.png',
          'peakImage': 'b.png',
          'rmsImage': 'c.png',
        }, parameter: 5),
        node(
          'root/4',
          'Focus',
          {
            'backgroundColour': '19ffffff',
            'outlineColour': 'ff19c6e0',
            'backgroundInset': 2.0,
            'outlineThickness': 1.0,
          },
          bounds: {'whenVisible': 'WhenFocussed'},
        ),
        node(
          'root/5',
          'Button',
          {'offImage': 'off.png'},
          gates: [
            {'local': 'Local/3/layer', 'min': 1, 'max': 1, 'steps': 3},
          ],
        ),
      ],
    };
  }
}

void main() {
  testWidgets(
    'live preview draws every native primitive and its overlay, focus and layer controls',
    (tester) async {
      tester.view.physicalSize = const Size(1280, 900);
      tester.view.devicePixelRatio = 1;
      addTearDown(tester.view.resetPhysicalSize);
      addTearDown(tester.view.resetDevicePixelRatio);
      final doc = StudioDocument(PreviewBridge());
      addTearDown(doc.dispose);
      await doc.open('factory');
      doc.setLivePreview(true);
      await tester.pumpWidget(
        MaterialApp(
          home: Scaffold(
            body: ListenableBuilder(
              listenable: doc,
              builder: (_, __) => SkinCanvas(document: doc),
            ),
          ),
        ),
      );
      await tester.pumpAndSettle();
      expect(tester.takeException(), isNull);
      expect(find.text('View'), findsNothing);
      expect(find.text('Layer'), findsNothing);
      await tester.tap(find.byTooltip('View options'));
      await tester.pumpAndSettle();
      expect(find.text('Show focus rings'), findsOneWidget);
      await tester.tap(find.widgetWithText(CheckedPopupMenuItem<VoidCallback>, 'Preview controls'));
      await tester.pumpAndSettle();
      expect(find.text('Layer'), findsOneWidget);
      expect(find.text('List Overlay'), findsOneWidget);
      await tester.tap(find.byTooltip('Hide preview controls'));
      await tester.pumpAndSettle();
      expect(find.text('Layer'), findsNothing);
      expect(find.text('List Overlay'), findsNothing);
      doc.setPreviewFocus(true);
      doc.setPreviewLocal('Local/3/layer', 1);
      doc.setPreviewOverlay('nativeListOverlay');
      doc.setPreviewValue(5, 1);
      await tester.pumpAndSettle();
      expect(tester.takeException(), isNull);
      expect(find.text('Row'), findsOneWidget);
      doc.setPreviewLocal('Local/3/layer', 0);
      doc.setPreviewOverlay(null);
      await tester.pumpAndSettle();
      expect(find.text('Row'), findsNothing);
      expect(tester.takeException(), isNull);
    },
  );
}
