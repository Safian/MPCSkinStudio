// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:tuiskindeck/mpc/hardware_controls.dart';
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
          AssetImage(
            'assets/devices/photos/mpc_${model == MpcHardwareModel.xl ? 'xl' : 'key_61'}.png',
          ),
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
        expect(sent, [padDown(padNotes[0]), padUp(padNotes[0])]);
        sent.clear();
        await tester.tap(find.text('Menu'));
        await drain(tester);
        expect(sent, [buttonDown(0x7B), buttonUp(0x7B)]);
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
      for (final name in ['Menu', 'Main', 'Play', 'Pad 1', 'Pad 16']) {
        sent.clear();
        await tester.tap(find.byTooltip(name));
        await drain(tester);
        expect(sent, hasLength(2), reason: name);
      }
      final screen = tester.getRect(find.byKey(const Key('screen')));
      expect(screen.width / screen.height, closeTo(1.6, .05));
    });
  }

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
