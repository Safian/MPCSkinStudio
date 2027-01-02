// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:material_ui/material_ui.dart';
import 'package:flutter/gestures.dart';
import 'package:tuiskindeck/generic_dashboard.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:tuiskindeck/ai_connection.dart';
import 'package:tuiskindeck/ai_settings.dart';
import 'package:tuiskindeck/document.dart';
import 'package:tuiskindeck/main.dart';

import 'document_test.dart' show FakeBridge, GpuBridge;

import 'package:tuiskindeck/canvas.dart';

void main() {
  testWidgets('startup shows devices, and Skins opens the Add project menu', (tester) async {
    FlutterSecureStorage.setMockInitialValues({});
    await tester.pumpWidget(
      ProviderScope(
        overrides: [bridgeProvider.overrideWithValue(FakeBridge())],
        child: const StudioApp(),
      ),
    );
    // The Devices tab scans the LAN with a spinner, so the tree never settles there.
    Future<void> frames() async {
      for (var i = 0; i < 10; i++) {
        await tester.pump(const Duration(milliseconds: 100));
      }
    }

    await frames();
    expect(find.text('TUISkinDeck'), findsNothing);
    expect(find.byTooltip('Dismiss'), findsNothing);
    await tester.tap(find.byTooltip('Close'));
    await frames();
    await tester.tap(find.text('Skins').last);
    await frames();
    await tester.tap(find.byTooltip('More import sources'));
    await frames();
    await tester.tap(find.text('Other sources…'));
    // The menu runs its action after it has closed, and the backup list is real file work.
    for (var i = 0; i < 5; i++) {
      await frames();
      await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 50)));
    }
    await frames();
    expect(find.text('New empty skin'), findsOneWidget);
    expect(find.text('ZIP'), findsOneWidget);
    // The Devices tab probes the LAN over real sockets with fake-clock timeouts; let them all end.
    await tester.pumpWidget(const SizedBox());
    for (var i = 0; i < 40; i++) {
      await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 20)));
      await tester.pump(const Duration(seconds: 1));
    }
  });
  testWidgets('cloud assistant requires only a provider key and restores it securely', (
    tester,
  ) async {
    FlutterSecureStorage.setMockInitialValues({});
    tester.view.physicalSize = const Size(1280, 900);
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.resetPhysicalSize);
    addTearDown(tester.view.resetDevicePixelRatio);
    await tester.pumpWidget(
      MaterialApp(
        home: Scaffold(
          body: Builder(
            builder: (context) =>
                TextButton(onPressed: () => showAiSettings(context), child: const Text('Settings')),
          ),
        ),
      ),
    );
    Future<void> tap(String label) async {
      final item = find.text(label).last;
      await tester.ensureVisible(item);
      await tester.tap(item);
      await tester.pumpAndSettle();
    }

    await tap('Settings');
    expect(find.text('Text API base URL'), findsNothing);
    expect(find.text('OpenAI API key'), findsNothing);
    await tap('Choose a provider');
    await tap('Claude');
    final field = find.widgetWithText(TextField, 'Claude API key');
    expect(tester.widget<TextField>(field).obscureText, isTrue);
    await tester.enterText(field, 'test-claude-key');
    await tester.pump();
    await tap('Save and check');
    expect((await AiSettings.load())?['cloudKeys']['claude'], 'test-claude-key');
    expect(tester.widget<TextField>(field).controller?.text, isEmpty);
    await tester.tap(find.byTooltip('Close'));
    await tester.pumpAndSettle();
    await tap('Settings');
    await tap('Choose a provider');
    expect(find.text('Claude · key saved'), findsWidgets);
    expect(find.text('test-claude-key'), findsNothing);
    expect(tester.takeException(), isNull);
  });
  testWidgets('runtime-enabled GPU region can be dragged on the canvas', (tester) async {
    tester.view.physicalSize = const Size(1280, 900);
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.resetPhysicalSize);
    addTearDown(tester.view.resetDevicePixelRatio);
    final doc = StudioDocument(GpuBridge());
    addTearDown(doc.dispose);
    await doc.open('factory', genericMode: true);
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
    final graph = find.byKey(const ValueKey('gpu-movable'));
    expect(graph, findsOneWidget);
    final scale = tester.getSize(graph).width / 100;
    final center = tester.getCenter(graph, warnIfMissed: false);
    await tester.runAsync(() async {
      await tester.dragFrom(center, Offset(80 * scale, 40 * scale), kind: PointerDeviceKind.mouse);
      for (var i = 0; i < 100 && doc.busy; i++) {
        await Future<void>.delayed(const Duration(milliseconds: 10));
      }
    });
    await tester.pumpAndSettle();
    expect(doc.error, isNull);
    // A drag adds its exact displacement without snapping to a grid.
    expect(doc.gpuViews.single['rect'], [100, 70, 100, 70]);
    expect(doc.canUndo, true);
    await tester.pumpWidget(const SizedBox());
  });
  testWidgets('generic dashboard exposes real controls and parameter catalogue', (tester) async {
    final bridge = FakeBridge()
      ..mockVariants = [
        {
          'name': 'Foreign cutoff',
          'type': 'Knob',
          'page': 'Play',
          'tab': 0,
          'screen': 0,
          'index': 0,
        },
      ]
      ..mockParameters = [
        {'index': 1003, 'name': 'Parameter 1003', 'occurrences': []},
      ];
    final doc = StudioDocument(bridge);
    addTearDown(doc.dispose);
    await doc.open('factory', genericMode: true);
    await tester.pumpWidget(
      MaterialApp(
        home: Scaffold(body: GenericDashboard(doc: doc)),
      ),
    );
    await tester.pumpAndSettle();
    expect(find.text('Put dashboard first'), findsOneWidget);
    await tester.tap(find.text('Foreign cutoff'));
    await tester.pumpAndSettle();
    expect(find.text('Create dashboard (1)'), findsOneWidget);
    await tester.tap(find.text('Show parameters'));
    await tester.pumpAndSettle();
    expect(find.text('Parameter 1003 · #1003'), findsOneWidget);
    expect(tester.takeException(), isNull);
  });
}
