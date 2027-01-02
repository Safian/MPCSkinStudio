// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:tuiskindeck/mpc/hardware_controls.dart';
import 'package:tuiskindeck/mpc/hardware_layouts.dart';
import 'package:tuiskindeck/mpc/hardware_map.dart';
import 'package:tuiskindeck/mpc/hardware_phone_deck.dart';
import 'package:tuiskindeck/mpc/hardware_photo_deck.dart';
import 'package:tuiskindeck/studio_theme.dart';

/// Set DECK_SHOTS to a folder to get pictures of every layout there.
final _shots = Platform.environment['DECK_SHOTS'];

void main() {
  setUpAll(() async {
    // Real letters and icons in the pictures.
    final sdk = Platform.environment['FLUTTER_ROOT'];
    if (_shots == null || sdk == null) return;
    for (final (family, file) in const [
      ('Roboto', 'Roboto-Regular.ttf'),
      ('MaterialIcons', 'MaterialIcons-Regular.otf'),
    ]) {
      final bytes = File('$sdk/bin/cache/artifacts/material_fonts/$file').readAsBytesSync();
      await (FontLoader(family)..addFont(Future.value(ByteData.sublistView(bytes)))).load();
    }
  });

  Future<void> shoot(WidgetTester tester, String name) async {
    final folder = _shots;
    if (folder == null) return;
    await tester.runAsync(() async {
      final boundary = tester.renderObject<RenderRepaintBoundary>(
        find.byType(RepaintBoundary).first,
      );
      final image = await boundary.toImage(pixelRatio: 2);
      final data = await image.toByteData(format: ui.ImageByteFormat.png);
      File('$folder/$name.png').writeAsBytesSync(data!.buffer.asUint8List());
    });
  }

  Future<(HardwareControls, List<List<int>>)> pump(
    WidgetTester tester,
    String name,
    MpcHardwareModel model,
    Size size, {
    required bool phone,
  }) async {
    final sent = <List<int>>[];
    final controls = HardwareControls(model: model, send: (bytes) async => sent.add(bytes));
    // Twice the pixels, so that the pictures can be checked closely.
    tester.view.physicalSize = size * 2;
    tester.view.devicePixelRatio = 2;
    addTearDown(tester.view.reset);
    const screen = ColoredBox(key: Key('screen'), color: Color(0xff303650));
    await tester.pumpWidget(
      MaterialApp(
        debugShowCheckedModeBanner: false,
        theme: studioTheme(Brightness.dark),
        home: RepaintBoundary(
          child: Scaffold(
            body: phone
                ? PhoneDeck(
                    controls: controls,
                    screen: screen,
                    deviceName: 'MPC',
                    onClose: () {},
                    onFullScreen: () {},
                    onMore: () {},
                  )
                : PhotoDeck(
                    controls: controls,
                    screen: screen,
                    menu: const Text('More'),
                    onFullScreen: () {},
                  ),
          ),
        ),
      ),
    );
    if (!phone) {
      await tester.runAsync(
        () => precacheImage(
          AssetImage(deckLayout(model).asset),
          tester.element(find.byKey(const Key('screen'))),
        ),
      );
    }
    await tester.pumpAndSettle();
    await shoot(tester, name);
    return (controls, sent);
  }

  /// Lets the queued sends and their pauses run.
  Future<void> drain(WidgetTester tester) => tester.pump(const Duration(seconds: 2));

  for (final model in MpcHardwareModel.values) {
    for (final (shape, size) in const [('upright', Size(430, 848)), ('sideways', Size(820, 398))]) {
      testWidgets('phone ${model.name} $shape fits and sends', (tester) async {
        final (_, sent) = await pump(
          tester,
          'phone-${model.name}-$shape',
          model,
          size,
          phone: true,
        );
        expect(tester.takeException(), isNull);
        await tester.tap(find.text('1').first);
        await drain(tester);
        expect(sent, [padDown(mpcPads(model)[0]), padUp(mpcPads(model)[0])]);
        sent.clear();
        await tester.tap(find.text('Menu'));
        await drain(tester);
        final menu = mpcNotes(model)['Menu']!;
        expect(sent, [buttonDown(menu), buttonUp(menu)]);
        sent.clear();
        await tester.drag(find.text('DATA'), const Offset(0, -60));
        await drain(tester);
        expect(sent, isNotEmpty);
        expect(sent.every((m) => m[1] == dataWheelCc && m[2] == 1), isTrue);
        sent.clear();
        await tester.drag(find.text('Q1'), const Offset(0, -60));
        await drain(tester);
        final knob = mpcKnobs(model).firstWhere((k) => k.label == 'Q1');
        expect(sent.first, buttonDown(knob.touchNote));
        expect(sent.last, buttonUp(knob.touchNote));
        expect(sent.length, greaterThan(2));
      });
    }

    testWidgets('photo ${model.name}: every spot is on the window and sends', (tester) async {
      final (_, sent) = await pump(
        tester,
        'mac-${model.name}',
        model,
        const Size(1400, 900),
        phone: false,
      );
      expect(tester.takeException(), isNull);
      // Every button on the picture is there to be pressed and sends its own note.
      final notes = mpcNotes(model);
      for (final name in {for (final key in deckLayout(model).keys) key.$1}) {
        if (name == 'Shift') continue;
        sent.clear();
        await tester.tap(find.byTooltip(name).first);
        await drain(tester);
        expect(sent, [buttonDown(notes[name]!), buttonUp(notes[name]!)], reason: name);
      }
      for (final pad in [1, mpcPads(model).length]) {
        sent.clear();
        await tester.tap(find.byTooltip('Pad $pad'));
        await drain(tester);
        expect(sent.first, padDown(mpcPads(model)[pad - 1]), reason: 'pad $pad');
      }
      final screen = tester.getRect(find.byKey(const Key('screen')));
      expect(screen.width / screen.height, closeTo(1.6, .05));
    });

    testWidgets('photo ${model.name}: the screen in the MPC', (tester) async {
      if (deckLayout(model).large == null) return;
      await pump(tester, 'dev-${model.name}', model, const Size(1400, 900), phone: false);
      await tester.tap(find.byTooltip('Show the screen in the MPC'));
      await tester.pumpAndSettle();
      expect(tester.takeException(), isNull);
      await shoot(tester, 'dev-${model.name}');
    });
  }

  test('controls lie on the picture and none covers another', () {
    for (final model in MpcHardwareModel.values) {
      final layout = deckLayout(model);
      Rect rect(Box b) => Rect.fromLTWH(b.$1, b.$2, b.$3, b.$4);
      final spots = <(String, Rect)>[
        ('display', rect(layout.display)),
        for (final (name, x, y, w, h) in layout.keys) (name, Rect.fromLTWH(x, y, w, h)),
        for (final (i, bank) in layout.banks.indexed) ('bank $i', rect(bank)),
        for (final (i, knob) in layout.knobs.indexed)
          if (knob != null) ('knob $i', rect(knob)),
        if (layout.wheel case final wheel?) ('wheel', rect(wheel)),
        if (layout.strip case final strip?) ('strip', rect(strip)),
        if (layout.fader case final fader?) ('fader', rect(fader)),
        if (layout.pads case (final first, final last))
          ('pads', rect(first).expandToInclude(rect(last))),
      ];
      expect(layout.knobs.length, layout.knobs.isEmpty ? 0 : mpcKnobs(model).length);
      for (final (i, (name, a)) in spots.indexed) {
        final reason = '${model.name} $name';
        expect(a.left, greaterThanOrEqualTo(0), reason: reason);
        expect(a.top, greaterThanOrEqualTo(0), reason: reason);
        expect(a.right, lessThanOrEqualTo(layout.units.width), reason: reason);
        expect(a.bottom, lessThanOrEqualTo(layout.units.height), reason: reason);
        for (final (other, b) in spots.skip(i + 1)) {
          final both = a.intersect(b);
          // Round knobs and neighbouring outlines may touch by a hair.
          expect(both.width > 2 && both.height > 2, isFalse, reason: '$reason and $other');
        }
      }
    }
  });

  testWidgets('photo key61: the small display shows the screen in the MPC and back', (
    tester,
  ) async {
    await pump(tester, 'mac-key61-b', MpcHardwareModel.key61, const Size(1400, 900), phone: false);
    final large = tester.getSize(find.byKey(const Key('screen')));
    await tester.tap(find.byTooltip('Show the screen in the MPC'));
    await tester.pumpAndSettle();
    expect(tester.getRect(find.byKey(const Key('screen'))).width, lessThan(large.width));
    await shoot(tester, 'mac-key61-a');
    await tester.tap(find.text('Large screen'));
    await tester.pumpAndSettle();
    expect(find.byTooltip('Show the screen in the MPC'), findsOneWidget);
  });
}
