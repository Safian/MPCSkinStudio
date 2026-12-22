// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/agent_chat_action.dart';
import 'package:synthyboy_skin_studio/document.dart';
import 'package:synthyboy_skin_studio/image_candidate.dart';
import 'package:synthyboy_skin_studio/tool_bridge.dart';

class _PlanDocument extends StudioDocument {
  _PlanDocument() : super(_UnusedBridge()) {
    projection = {
      'editablePage': true,
      'rect': [0, 0, 1280, 628],
    };
    kitGroups = [
      {
        'items': [
          {
            'id': 'sdk:envelope-adsr',
            'title': 'Envelope',
            'size': [520, 260],
            'aliases': ['Attack', 'Decay', 'Sustain', 'Release'],
          },
          {
            'id': 'sdk:knob-nolabel',
            'title': 'Knob',
            'size': [100, 100],
            'aliases': ['Data'],
          },
        ],
      },
    ];
  }
  List<Json> placed = [];
  Uint8List? background;

  @override
  Future<void> setScreenBackground({
    String? colour,
    String? imagePath,
    Uint8List? imageBytes,
    bool clearImage = false,
  }) async {
    background = imageBytes;
  }

  @override
  Future<void> placeElements(List<Json> parts, {Uint8List? background}) async {
    placed = parts;
    this.background = background;
  }
}

class _UnusedBridge implements ToolBridge {
  @override
  Future<dynamic> call(String method, [Json args = const {}]) async => throw StateError(method);
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  test('choice and colour replies stay interactive without editing the document', () {
    final doc = _PlanDocument();
    addTearDown(doc.dispose);
    final choice = AgentChatAction.parse(
      doc,
      '{"kind":"choice","text":"Which shape?","options":["AD","ADSR"]}',
    );
    final colour = AgentChatAction.parse(
      doc,
      '{"kind":"colour","text":"Choose a colour","initial":"#204060"}',
    );
    expect(choice.decision?.options, ['AD', 'ADSR']);
    expect(colour.decision?.initial, 'FF204060');
    expect(doc.placed, isEmpty);
  });

  test('ADSR drafts remain pending and omit unknown parameter bindings', () async {
    final doc = _PlanDocument();
    addTearDown(doc.dispose);
    final action = AgentChatAction.parse(doc, '''
      {"kind":"add","text":"An envelope and an attack knob","elements":[
        {"widget":"envelope-adsr","label":"Envelope"},
        {"widget":"knob-nolabel","label":"Attack"}
      ]}
    ''');
    expect(doc.placed, isEmpty);
    await action.plan!.apply(doc);
    expect(doc.placed.map((part) => part['unbound']), [true, true]);
    expect(doc.placed.every((part) => !part.containsKey('parameter')), isTrue);
    doc.projection = {...doc.projection!};
    expect(() => action.plan!.apply(doc), throwsA(isA<BridgeException>()));
  });

  test('generated artwork is a pending image draft for its original screen', () async {
    final doc = _PlanDocument();
    addTearDown(doc.dispose);
    final reply = AgentChatAction.parse(
      doc,
      '{"kind":"backgroundArtwork","text":"Walnut background","brief":"Subtle natural walnut grain"}',
    );
    expect(reply.backgroundBrief, 'Subtle natural walnut grain');
    expect(doc.background, isNull);
    final bytes = Uint8List.fromList([1, 2, 3]);
    final plan = AgentEditPlan.backgroundArtwork(doc, doc.projection!, reply.text, bytes);
    expect(plan.backgroundPreview, bytes);
    expect(doc.background, isNull);
    await plan.apply(doc);
    expect(doc.background, bytes);
    doc.projection = {...doc.projection!};
    expect(() => plan.apply(doc), throwsA(isA<BridgeException>()));
  });

  test('material and native controls are prepared as one draft', () async {
    final doc = _PlanDocument();
    addTearDown(doc.dispose);
    final reply = AgentChatAction.parse(doc, '''
      {"kind":"backgroundArtwork","text":"Original walnut sampler","brief":"Subtle walnut grain",
       "elements":[{"widget":"knob-nolabel","label":"Attack"}]}
    ''');
    final bytes = Uint8List.fromList([1, 2, 3]);
    final rendered = AgentEditPlan.backgroundArtwork(
      doc,
      doc.projection!,
      reply.text,
      bytes,
      controls: reply.plan,
    );
    expect(doc.background, isNull);
    expect(doc.placed, isEmpty);
    await rendered.apply(doc);
    expect(doc.background, bytes);
    expect(doc.placed.single['sdk'], 'knob-nolabel');
  });

  test('explicit edits and creative designs produce different interaction modes', () {
    final doc = _PlanDocument();
    addTearDown(doc.dispose);
    final edit = AgentChatAction.parse(
      doc,
      '{"kind":"background","mode":"edit","text":"Set brown","colour":"FF3B2416"}',
    );
    final design = AgentChatAction.parse(
      doc,
      '{"kind":"backgroundArtwork","mode":"design","text":"Walnut sampler","conceptBrief":"Walnut sampler face","brief":"Walnut grain"}',
    );
    expect(edit.mode, AgentActionMode.edit);
    expect(edit.conceptBrief, isNull);
    expect(design.mode, AgentActionMode.design);
    expect(design.conceptBrief, 'Walnut sampler face');
    expect(doc.background, isNull);
  });

  test('recessed ADSR frame renders all gradient layers at the requested size', () async {
    final bytes = await displayBezel(800, 240);
    final header = ByteData.sublistView(bytes);
    expect([header.getUint32(16), header.getUint32(20)], [800, 240]);
  });

  test('background images are centre-cropped to the exact screen dimensions', () async {
    final recorder = ui.PictureRecorder();
    ui.Canvas(recorder).drawRect(
      const ui.Rect.fromLTWH(0, 0, 40, 40),
      ui.Paint()..color = const ui.Color(0xff3b2416),
    );
    final picture = recorder.endRecording();
    final bitmap = await picture.toImage(40, 40);
    final data = (await bitmap.toByteData(format: ui.ImageByteFormat.png))!;
    bitmap.dispose();
    picture.dispose();
    final result = await normalizeArtwork(Uint8List.sublistView(data), cover: (128, 62));
    expect((result.width, result.height), (128, 62));
    expect(result.bytes.sublist(0, 4), [0x89, 0x50, 0x4e, 0x47]);
  });

  test('unknown binding IDs cannot be applied', () {
    final doc = _PlanDocument();
    addTearDown(doc.dispose);
    expect(
      () => AgentChatAction.parse(doc, '''
      {"kind":"add","text":"Add an attack knob","elements":[
        {"widget":"knob-nolabel","label":"Attack","parameter":11}
      ]}
    '''),
      throwsA(isA<BridgeException>()),
    );
  });
}
