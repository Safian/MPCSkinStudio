// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:material_ui/material_ui.dart';
import 'package:flutter/gestures.dart';
import 'package:synthyboy_skin_studio/generic_dashboard.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:synthyboy_skin_studio/ai_assistant.dart';
import 'package:synthyboy_skin_studio/ai_settings.dart';
import 'package:synthyboy_skin_studio/document.dart';
import 'package:synthyboy_skin_studio/main.dart';
import 'document_test.dart' show FakeBridge,GpuBridge;
import 'package:synthyboy_skin_studio/canvas.dart';

void main() {
  testWidgets('workspace opens and shows the empty editor', (tester) async {
    await tester.pumpWidget(ProviderScope(
      overrides: [bridgeProvider.overrideWithValue(FakeBridge())],
      child: const StudioApp(),
    ));
    await tester.pumpAndSettle();
    expect(find.text('SynthyBoy Skin Studio'), findsOneWidget);
    expect(find.text('Open skin folder'), findsOneWidget);
  });
  testWidgets('cloud assistant requires only a provider key and restores it securely',(tester)async{
    FlutterSecureStorage.setMockInitialValues({});
    tester.view.physicalSize=const Size(1280,900);
    tester.view.devicePixelRatio=1;
    addTearDown(tester.view.resetPhysicalSize);
    addTearDown(tester.view.resetDevicePixelRatio);
    final doc=StudioDocument(FakeBridge());
    addTearDown(doc.dispose);
    Widget assistant()=>MaterialApp(home:Scaffold(body:AiAssistant(document:doc)));
    await tester.pumpWidget(assistant());
    await tester.pumpAndSettle();
    expect(find.text('OpenAI API key'),findsOneWidget);
    expect(find.text('Text API base URL'),findsNothing);
    await tester.tap(find.byType(DropdownButton<String>));
    await tester.pumpAndSettle();
    await tester.tap(find.text('Claude').last);
    await tester.pumpAndSettle();
    final field=find.widgetWithText(TextField,'Claude API key');
    await tester.enterText(field,'test-claude-key');
    await tester.tap(find.text('Save key'));
    await tester.pumpAndSettle();
    expect((await AiSettings.load())?['cloudKeys']['claude'],'test-claude-key');
    expect(tester.widget<OutlinedButton>(find.widgetWithText(OutlinedButton,'Generate concept image')).onPressed,isNull);
    await tester.pumpWidget(const SizedBox());
    await tester.pumpWidget(assistant());
    await tester.pumpAndSettle();
    expect(tester.widget<TextField>(find.widgetWithText(TextField,'Claude API key')).controller?.text,'test-claude-key');
    expect(tester.takeException(),isNull);
  });
  testWidgets('runtime-enabled GPU region can be dragged on the canvas',(tester)async{
    tester.view.physicalSize=const Size(1280,900);
    tester.view.devicePixelRatio=1;
    addTearDown(tester.view.resetPhysicalSize);
    addTearDown(tester.view.resetDevicePixelRatio);
    final doc=StudioDocument(GpuBridge());
    addTearDown(doc.dispose);
    await doc.open('factory',genericMode:true);
    await tester.pumpWidget(MaterialApp(home:Scaffold(body:ListenableBuilder(listenable:doc,builder:(_,__)=>SkinCanvas(document:doc)))));
    await tester.pumpAndSettle();
    final graph=find.byKey(const ValueKey('gpu-movable'));
    expect(graph,findsOneWidget);
    final scale=tester.getSize(graph).width/100;
    final center=tester.getCenter(graph,warnIfMissed:false);
    await tester.runAsync(()async{
      await tester.dragFrom(center,Offset(80*scale,40*scale),kind:PointerDeviceKind.mouse);
      for(var i=0;i<100&&doc.busy;i++){await Future<void>.delayed(const Duration(milliseconds:10));}
    });
    await tester.pumpAndSettle();
    expect(doc.error,isNull);
    expect(doc.gpuViews.single['rect'],[104,72,100,70]);
    expect(doc.canUndo,true);
    await tester.pumpWidget(const SizedBox());
  });
  testWidgets('generic dashboard exposes real controls and parameter catalogue', (tester) async {
    final bridge = FakeBridge()
      ..mockVariants = [{'name':'Foreign cutoff','type':'Knob','page':'Play','tab':0,'screen':0,'index':0}]
      ..mockParameters = [{'index':1003,'name':'Parameter 1003','occurrences':[]}];
    final doc = StudioDocument(bridge);
    addTearDown(doc.dispose);
    await doc.open('factory',genericMode:true);
    await tester.pumpWidget(MaterialApp(home:Scaffold(body:GenericDashboard(doc:doc))));
    await tester.pumpAndSettle();
    expect(find.text('Put dashboard first'),findsOneWidget);
    await tester.tap(find.text('Foreign cutoff'));
    await tester.pumpAndSettle();
    expect(find.text('Create dashboard (1)'),findsOneWidget);
    await tester.tap(find.text('Show parameters'));
    await tester.pumpAndSettle();
    expect(find.text('Parameter 1003 · #1003'),findsOneWidget);
    expect(tester.takeException(),isNull);
  });

}
