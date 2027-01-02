// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:flutter/gestures.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:tuiskindeck/mpc/hardware_map.dart';
import 'package:tuiskindeck/mpc/hardware_panel.dart';
import 'package:tuiskindeck/mpc/lan_device.dart';
import 'package:tuiskindeck/mpc/remote_screen_client.dart';
import 'package:tuiskindeck/mpc/shared_screen.dart';
import 'package:tuiskindeck/mpc/xl_remote_view.dart';
import 'package:tuiskindeck/mpc/xl_screen.dart';
import 'package:tuiskindeck/studio_theme.dart';

class _Device implements MpcLanDevice {
  _Device({required this.on, String model = 'MPC Key 61'}) : detectedModel = model;

  bool on;
  final sent = <List<int>>[];

  @override
  String? detectedModel;

  @override
  Future<bool> hardwareControlsOn() async => on;

  @override
  Future<void> sendHardware(List<int> bytes) async => sent.add(bytes);

  @override
  dynamic noSuchMethod(Invocation invocation) => super.noSuchMethod(invocation);
}

class _Client extends RemoteScreenClient {
  _Client() : super(host: 'mpc', password: '');

  var connections = 0;
  late StreamController<XlScreen> server;

  @override
  Stream<XlScreen> frames() {
    connections++;
    server = StreamController<XlScreen>();
    return server.stream;
  }

  @override
  void disconnect() {}
}

void main() {
  Future<_Device> pump(
    WidgetTester tester, {
    required bool on,
    required Size size,
    String model = 'MPC Key 61',
    Stream<XlScreen> Function()? frames,
  }) async {
    final device = _Device(on: on, model: model);
    tester.view.physicalSize = size;
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.reset);
    await tester.pumpWidget(
      MaterialApp(
        theme: studioTheme(Brightness.dark),
        home: XlRemoteView(
          endpoint: 'mpc',
          frames: frames ?? () => const Stream<XlScreen>.empty(),
          hardware: (screen, {required onFullScreen, required onClose, required onActive}) =>
              HardwarePanel(
                device: device,
                screen: screen,
                deviceName: 'Key 61',
                onClose: onClose,
                onFullScreen: onFullScreen,
                onActive: onActive,
              ),
        ),
      ),
    );
    await tester.pump(const Duration(milliseconds: 100));
    await tester.pump(const Duration(milliseconds: 100));
    return device;
  }

  Future<void> drain(WidgetTester tester) => tester.pump(const Duration(seconds: 2));

  /// A sheet opening or closing; the picture's spinner never lets the tree settle.
  Future<void> slide(WidgetTester tester) async {
    await tester.pump();
    await tester.pump(const Duration(seconds: 1));
  }

  testWidgets('desktop: the button list takes the picture’s place and gives it back', (
    tester,
  ) async {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    final device = await pump(tester, on: true, size: const Size(1400, 900), model: 'MPC Live III');
    await tester.tap(find.text('Button list'));
    await tester.pump(const Duration(milliseconds: 100));
    expect(find.textContaining('Not yet tried'), findsOneWidget);
    await tester.tap(find.text('Menu'));
    await drain(tester);
    expect(device.sent, [buttonDown(0x7B), buttonUp(0x7B)]);
    await tester.tap(find.text('Picture'));
    await tester.pump(const Duration(milliseconds: 100));
    expect(find.byTooltip('Step 16'), findsOneWidget);
    expect(tester.takeException(), isNull);
    debugDefaultTargetPlatformOverride = null;
  });

  testWidgets('desktop: the picture of the MPC with its controls, and More', (tester) async {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    final device = await pump(tester, on: true, size: const Size(1280, 800));
    expect(tester.takeException(), isNull);
    await tester.tap(find.byTooltip('Menu'));
    await drain(tester);
    expect(device.sent, [buttonDown(0x7B), buttonUp(0x7B)]);
    await tester.tap(find.text('More'));
    await slide(tester);
    device.sent.clear();
    await tester.tap(find.text('Delete'));
    await drain(tester);
    expect(device.sent, [buttonDown(0x7C), buttonUp(0x7C)]);
    expect(find.text('Turn hardware controls off'), findsOneWidget);
    debugDefaultTargetPlatformOverride = null;
  });

  testWidgets('desktop: the live picture fills the display of the XL photo', (tester) async {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    // Left open: a stream that ends is a lost capture.
    final screens = StreamController<XlScreen>();
    await pump(
      tester,
      on: true,
      size: const Size(1280, 800),
      model: 'MPC XL',
      frames: () => screens.stream,
    );
    screens.add(XlScreen(Uint8List(XlScreen.width * XlScreen.height * 4)));
    await tester.pump();
    // The picture is decoded outside the test's clock.
    for (var i = 0; i < 5; i++) {
      await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 100)));
      await tester.pump(const Duration(milliseconds: 100));
    }
    expect(find.byType(CircularProgressIndicator), findsNothing);
    final photo = tester.getRect(
      find.byWidgetPredicate((w) => w is Image && w.image is AssetImage),
    );
    final k = photo.width / 654;
    final live = tester.getRect(
      find.byWidgetPredicate((w) => w is RawImage && w.image?.width == XlScreen.width),
    );
    expect(live.left, closeTo(photo.left + 197 * k, 1));
    expect(live.right, closeTo(photo.left + 456.5 * k, 1));
    expect(live.top, closeTo(photo.top + 20 * k, 1));
    expect(live.bottom, closeTo(photo.top + 182.5 * k, 1));
    await tester.pumpWidget(const SizedBox());
    debugDefaultTargetPlatformOverride = null;
  });

  testWidgets('desktop: one touch covers a run of wheel notches on a knob', (tester) async {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    final device = await pump(tester, on: true, size: const Size(1280, 800));
    final knob = mpcKnobs(MpcHardwareModel.key61).first;
    final centre = tester.getCenter(find.byTooltip('${knob.label}: drag up or down, or scroll'));
    final pointer = TestPointer(1, PointerDeviceKind.mouse)..hover(centre);
    for (var i = 0; i < 5; i++) {
      await tester.sendEventToBinding(pointer.scroll(const Offset(0, -20)));
      await tester.pump(const Duration(milliseconds: 20));
    }
    await drain(tester);
    await drain(tester);
    expect(device.sent.where((m) => m[0] == 0x90 && m[2] == 0x7F), hasLength(1));
    expect(device.sent.last, buttonUp(knob.touchNote));
    debugDefaultTargetPlatformOverride = null;
  });

  testWidgets('desktop: full screen from the button beside the picture, and back with Esc', (
    tester,
  ) async {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    await pump(tester, on: true, size: const Size(1280, 800));
    await tester.tap(find.byTooltip('Full screen'));
    await slide(tester);
    expect(find.byTooltip('Menu'), findsNothing);
    await tester.sendKeyEvent(LogicalKeyboardKey.escape);
    await slide(tester);
    expect(find.byTooltip('Menu'), findsOneWidget);
    expect(tester.takeException(), isNull);
    debugDefaultTargetPlatformOverride = null;
  });

  testWidgets('phone: upright, sideways, full screen and back', (tester) async {
    final device = await pump(tester, on: true, size: const Size(430, 932));
    expect(tester.takeException(), isNull);
    expect(find.byTooltip('Full screen'), findsOneWidget);
    await tester.tap(find.text('Shift'));
    await drain(tester);
    expect(device.sent.single, buttonDown(shiftNote));

    tester.view.physicalSize = const Size(932, 430);
    await tester.pump(const Duration(milliseconds: 100));
    expect(tester.takeException(), isNull);
    expect(find.text('Q bank'), findsOneWidget);

    device.sent.clear();
    await tester.tap(find.byTooltip('Full screen'));
    await tester.pump(const Duration(milliseconds: 100));
    await tester.pump(const Duration(milliseconds: 100));
    expect(find.text('Q bank'), findsNothing);
    // Shift is let go when the controls leave the screen.
    expect(device.sent, [buttonUp(shiftNote)]);
    await tester.tap(find.byTooltip('Exit full screen'));
    await tester.pump(const Duration(milliseconds: 100));
    await tester.pump(const Duration(milliseconds: 100));
    expect(find.text('Q bank'), findsOneWidget);
    expect(tester.takeException(), isNull);
  });

  testWidgets('phone: More opens over the controls and closing them shows the page', (
    tester,
  ) async {
    await pump(tester, on: true, size: const Size(430, 932));
    await tester.tap(find.bySemanticsLabel('More controls'));
    await slide(tester);
    expect(find.text('Turn hardware controls off').hitTestable(), findsOneWidget);
    await tester.tapAt(const Offset(200, 20));
    await slide(tester);
    await tester.tap(find.bySemanticsLabel('Close the controls'));
    await slide(tester);
    expect(find.text('Controls'), findsOneWidget);
    expect(find.text('Shift'), findsNothing);
  });

  testWidgets('phone: one connection lasts through turns, full screen and the controls', (
    tester,
  ) async {
    var connections = 0;
    final screens = StreamController<XlScreen>();
    await pump(
      tester,
      on: true,
      size: const Size(430, 932),
      frames: () {
        connections++;
        return screens.stream;
      },
    );
    for (final size in const [Size(932, 430), Size(430, 932)]) {
      tester.view.physicalSize = size;
      await slide(tester);
    }
    await tester.tap(find.byTooltip('Full screen'));
    await slide(tester);
    await tester.tap(find.byTooltip('Exit full screen'));
    await slide(tester);
    await tester.tap(find.bySemanticsLabel('Close the controls'));
    await slide(tester);
    await tester.tap(find.text('Controls'));
    await slide(tester);
    expect(connections, 1);
    await tester.pumpWidget(const SizedBox());
  });

  testWidgets('a screen that is still taken is asked for again before it is said', (tester) async {
    var connections = 0;
    await pump(
      tester,
      on: true,
      size: const Size(430, 932),
      frames: () {
        connections++;
        return Stream<XlScreen>.error('Another viewer is already connected to this MPC.');
      },
    );
    expect(find.textContaining('Another viewer'), findsNothing);
    for (var i = 0; i < 5; i++) {
      await tester.pump(const Duration(seconds: 3));
      await tester.pump(const Duration(milliseconds: 100));
    }
    expect(connections, 6);
    expect(find.textContaining('Another viewer'), findsWidgets);
    await tester.pumpWidget(const SizedBox());
  });

  /// The phone turned from one way to the other.
  Future<void> turn(WidgetTester tester, Size size) async {
    tester.view.physicalSize = size;
    await slide(tester);
    await tester.pump(const Duration(milliseconds: 100));
    expect(tester.takeException(), isNull);
  }

  const upright = Size(430, 932), sideways = Size(932, 430);

  testWidgets('phone: the shared picture arrives and stays through a turn', (tester) async {
    final client = _Client();
    final screen = SharedScreen(client);
    await pump(tester, on: true, size: upright, frames: screen.frames);
    Future<void> picture() async {
      client.server.add(XlScreen(Uint8List(XlScreen.width * XlScreen.height * 4)));
      // The picture is decoded by the engine, outside the test's own clock.
      for (var i = 0; i < 5; i++) {
        await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 50)));
        await tester.pump(const Duration(milliseconds: 100));
      }
    }

    bool drawn() => tester.widgetList<RawImage>(find.byType(RawImage)).any((w) => w.image != null);
    await picture();
    expect(drawn(), isTrue);
    for (final size in const [sideways, upright]) {
      await turn(tester, size);
      await picture();
      expect(drawn(), isTrue);
      expect(client.connections, 1);
    }
    await tester.pumpWidget(const SizedBox());
    screen.close();
  });

  testWidgets('phone: an MPC that does not answer stays said while it is tried again', (
    tester,
  ) async {
    var tries = 0;
    await pump(
      tester,
      on: true,
      size: upright,
      frames: () => ++tries == 1
          ? Stream<XlScreen>.error('No answer from the MPC.')
          : StreamController<XlScreen>().stream,
    );
    expect(find.textContaining('No answer'), findsWidgets);
    await tester.pump(const Duration(seconds: 5));
    await tester.pump(const Duration(milliseconds: 100));
    expect(tries, 2);
    expect(find.textContaining('No answer'), findsWidgets);
    await tester.pumpWidget(const SizedBox());
  });

  testWidgets('phone: turning keeps the plain view plain, both ways', (tester) async {
    await pump(tester, on: true, size: upright);
    await tester.tap(find.bySemanticsLabel('Close the controls'));
    await slide(tester);
    for (var i = 0; i < 2; i++) {
      expect(find.text('Screenshot'), findsOneWidget);
      expect(find.text('Full screen'), findsOneWidget);
      await turn(tester, sideways);
      // The picture alone, with its buttons beside it.
      expect(find.text('Shift'), findsNothing);
      expect(find.text('Screen'), findsNothing);
      expect(find.byTooltip('Screenshot'), findsOneWidget);
      expect(find.byTooltip('Exit full screen'), findsNothing);
      await turn(tester, upright);
      expect(find.text('Shift'), findsNothing);
    }
    // The tile brings the controls, which then stay through a turn.
    await tester.tap(find.text('Controls'));
    await slide(tester);
    expect(find.text('Shift'), findsOneWidget);
    await turn(tester, sideways);
    expect(find.text('Q bank'), findsOneWidget);
    await turn(tester, upright);
    expect(find.text('Shift'), findsOneWidget);
  });

  testWidgets('phone: the full screen button turns the picture by itself, and it stays through '
      'a turn', (tester) async {
    final orientations = <Object?>[];
    tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(SystemChannels.platform, (
      call,
    ) async {
      if (call.method == 'SystemChrome.setPreferredOrientations') {
        orientations.add(call.arguments);
      }
      return null;
    });
    addTearDown(
      () => tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
        SystemChannels.platform,
        null,
      ),
    );
    await pump(tester, on: true, size: upright);
    await tester.tap(find.bySemanticsLabel('Close the controls'));
    await slide(tester);
    await tester.tap(find.text('Full screen'));
    await slide(tester);
    // The rotation lock does not hold it upright: the app asks for the picture sideways.
    expect(orientations.last, [
      'DeviceOrientation.landscapeLeft',
      'DeviceOrientation.landscapeRight',
    ]);
    await turn(tester, sideways);
    expect(find.byTooltip('Exit full screen'), findsOneWidget);
    await turn(tester, upright);
    await turn(tester, sideways);
    await tester.tap(find.byTooltip('Exit full screen'));
    await slide(tester);
    expect(orientations.last, isEmpty);
    await turn(tester, upright);
    expect(find.text('Screenshot'), findsOneWidget);
    expect(find.text('Shift'), findsNothing);
  });

  testWidgets('phone without the controls: sideways is the whole screen, as before', (
    tester,
  ) async {
    await pump(tester, on: false, size: const Size(430, 932));
    expect(find.text('Hardware controls are off on this MPC.'), findsOneWidget);
    expect(tester.takeException(), isNull);
    tester.view.physicalSize = const Size(932, 430);
    await tester.pump(const Duration(milliseconds: 100));
    await tester.pump(const Duration(milliseconds: 100));
    expect(find.text('Hardware controls are off on this MPC.'), findsNothing);
    expect(find.text('Screen'), findsNothing);
    expect(tester.takeException(), isNull);
  });
}
