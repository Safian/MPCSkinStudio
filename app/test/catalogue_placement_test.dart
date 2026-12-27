// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';

import 'package:flutter/gestures.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:synthyboy_skin_studio/canvas.dart';
import 'package:synthyboy_skin_studio/catalogue_panel.dart';
import 'package:synthyboy_skin_studio/core/skin_kit.dart';
import 'package:synthyboy_skin_studio/document.dart';
import 'package:synthyboy_skin_studio/place_panel.dart';
import 'package:synthyboy_skin_studio/tool_bridge.dart';

import 'document_test.dart' show FakeBridge;

class _CatalogueBridge extends FakeBridge {
  List<Json> placed = [];

  @override
  Future<dynamic> call(String method, [Json args = const {}]) async {
    if (method == 'applyEdits' && (args['edits'] as List).single['op'] == 'placeElements') {
      expect(args['revision'], revisions[args['source']]);
      placed = ((args['edits'] as List).single['parts'] as List).cast<Json>();
      revisions[args['output'] as String] = 'r2';
      return {'revision': 'r2', 'output': args['output']};
    }
    if (method == 'kitCatalogue') {
      return SdkKit.parse(File('assets/sdk_widgets.json').readAsStringSync()).catalogue();
    }
    if (method == 'renderProjection') {
      return <String, dynamic>{
        'revision': revisions[args['source']],
        'name': 'Play',
        'rect': [0, 0, 1280, 628],
        'assetRoot': '',
        'editablePage': true,
        'nodes': <Json>[
          {
            'type': 'Image',
            'id': 'root/0',
            'topIndex': 0,
            'rect': [0, 0, 1250, 600],
            'data': {'imageType': 'Regular', 'colour': 'ff2a2a2a'},
          },
        ],
      };
    }
    return super.call(method, args);
  }
}

void main() {
  testWidgets('Place element inserts the default Label with separate numeric geometry', (
    tester,
  ) async {
    final bridge = _CatalogueBridge();
    final doc = StudioDocument(bridge);
    addTearDown(doc.dispose);
    await doc.open('factory');
    await tester.pumpWidget(
      MaterialApp(
        home: Scaffold(
          body: PlacePanel(doc: doc, done: () {}),
        ),
      ),
    );

    TextField field(String label) => tester.widget<TextField>(
      find.byWidgetPredicate(
        (widget) => widget is TextField && widget.decoration?.labelText == label,
      ),
    );
    final geometry = [
      for (final label in ['X', 'Y', 'Width', 'Height']) field(label),
    ];
    expect(geometry.map((field) => field.keyboardType), everyElement(TextInputType.number));
    expect(field('Text').controller!.text, 'Label');
    await tester.ensureVisible(find.text('Insert'));
    await tester.runAsync(() async {
      await tester.tap(find.text('Insert'));
      for (var i = 0; i < 100 && doc.busy; i++) {
        await Future<void>.delayed(const Duration(milliseconds: 10));
      }
    });
    await tester.pumpAndSettle();
    expect(bridge.placed.single['text'], 'Label');
    expect(bridge.placed.single['rect'], [24, 24, 200, 40]);
    expect(doc.error, isNull);
    await tester.pumpWidget(const SizedBox());
  });

  testWidgets('Library image drop honours the pointer even over an occupied board', (tester) async {
    tester.view.physicalSize = const Size(1280, 900);
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.resetPhysicalSize);
    addTearDown(tester.view.resetDevicePixelRatio);
    final bridge = _CatalogueBridge();
    final doc = StudioDocument(bridge);
    addTearDown(doc.dispose);
    await doc.open('factory');
    await doc.loadKit();
    await tester.pumpWidget(
      MaterialApp(
        home: Scaffold(
          body: ListenableBuilder(
            listenable: doc,
            builder: (_, __) => Row(
              children: [
                SizedBox(width: 260, child: CataloguePanel(doc: doc)),
                Expanded(child: SkinCanvas(document: doc)),
              ],
            ),
          ),
        ),
      ),
    );
    await tester.pumpAndSettle();
    await tester.enterText(find.byType(TextField).first, 'rect');
    await tester.pumpAndSettle();
    expect(find.text('Image or fill'), findsOneWidget);
    final tile = find.ancestor(
      of: find.text('Image or fill'),
      matching: find.byType(Draggable<CatalogueDrag>),
    );
    final board = find.byType(DragTarget<CatalogueDrag>);
    final scale = tester.getSize(board).width / 1280;
    final start = tester.getCenter(tile);
    final drop = tester.getTopLeft(board) + const Offset(400, 200) * scale;

    await tester.runAsync(() async {
      final gesture = await tester.startGesture(start, kind: PointerDeviceKind.mouse);
      await gesture.moveBy(const Offset(35, 0));
      await gesture.moveTo(drop);
      await gesture.up();
      for (var i = 0; i < 100 && doc.busy; i++) {
        await Future<void>.delayed(const Duration(milliseconds: 10));
      }
    });
    await tester.pumpAndSettle();
    final edits = bridge.arguments[bridge.calls.indexOf('applyEdits')]['edits'] as List;
    expect(edits.single['rect'][0], closeTo(400, 1));
    expect((edits.single['rect'] as List).sublist(1), [200, 240, 160]);
    expect(doc.error, isNull);
    await tester.pumpWidget(const SizedBox());
  });
}
