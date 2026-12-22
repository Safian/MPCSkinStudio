// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';

import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:synthyboy_skin_studio/foreign_gpu.dart';
import 'package:synthyboy_skin_studio/artwork_repair.dart';
import 'package:synthyboy_skin_studio/tool_bridge.dart';

class RenderBridge implements ToolBridge {
  final requests = <Json>[];
  final pending = <Completer<dynamic>>[];
  @override
  Future<dynamic> call(String method, [Json args = const {}]) {
    requests.add(args);
    final result = Completer<dynamic>();
    pending.add(result);
    return result.future;
  }
}

void main() {
  testWidgets('GPU coalesces state changes and ignores stale response', (tester) async {
    final bridge = RenderBridge();
    Widget layer(double value) => MaterialApp(
      home: SizedBox(
        width: 100,
        height: 50,
        child: ForeignGpuLayer(
          bridge: bridge,
          request: {
            'revision': 'r1',
            'view': 'filter',
            'values': {'1': value},
          },
        ),
      ),
    );
    await tester.pumpWidget(layer(0));
    await tester.pump(const Duration(milliseconds: 160));
    expect(bridge.requests.length, 1);
    await tester.pumpWidget(layer(0.5));
    await tester.pumpWidget(layer(1));
    await tester.pump(const Duration(milliseconds: 160));
    expect(bridge.requests.length, 1);
    bridge.pending.first.completeError(const BridgeException('stale'));
    await tester.pump();
    await tester.pump(const Duration(milliseconds: 160));
    expect(bridge.requests.length, 2);
    expect(bridge.requests.last['values'], {'1': 1.0});
    bridge.pending.last.completeError(const BridgeException('current renderer unavailable'));
    await tester.pumpAndSettle();
    expect(find.text('stale'), findsNothing);
    expect(find.text('current renderer unavailable'), findsOneWidget);
    await tester.pumpWidget(const SizedBox());
  });
  testWidgets('repair distinguishes automatic and manual slots before approval', (tester) async {
    final bridge = RenderBridge();
    await tester.pumpWidget(
      MaterialApp(
        home: ArtworkRepair(
          bridge: bridge,
          source: 'fixture',
          plan: {
            'revision': 'r1',
            'slots': [
              {
                'path': 'panel.png',
                'automatic': true,
                'width': 100,
                'height': 50,
                'raster': true,
                'usages': [],
              },
              {'path': 'strip.png', 'automatic': false, 'raster': true, 'usages': []},
            ],
          },
        ),
      ),
    );
    await tester.pumpAndSettle();
    expect(find.text('Generate 1 missing static images'), findsOneWidget);
    expect(
      find.text('Original artwork required: state-dependent or ambiguous slot'),
      findsOneWidget,
    );
    final stage = tester.widget<FilledButton>(
      find.widgetWithText(FilledButton, 'Stage repair and preview'),
    );
    expect(stage.onPressed, isNull);
    expect(bridge.requests, isEmpty);
  });
}
