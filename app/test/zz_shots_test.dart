import 'dart:async';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:tuiskindeck/mpc/xl_remote_view.dart';
import 'package:tuiskindeck/mpc/xl_screen.dart';
import 'package:tuiskindeck/studio_theme.dart';

void main() {
  testWidgets('shots', (tester) async {
    final sdk = Platform.environment['FLUTTER_ROOT'];
    for (final (family, file) in const [
      ('Roboto', 'Roboto-Regular.ttf'),
      ('MaterialIcons', 'MaterialIcons-Regular.otf'),
    ]) {
      final bytes = File('$sdk/bin/cache/artifacts/material_fonts/$file').readAsBytesSync();
      await (FontLoader(family)..addFont(Future.value(ByteData.sublistView(bytes)))).load();
    }
    final screens = StreamController<XlScreen>();
    tester.view.physicalSize = const Size(430, 932) * 2;
    tester.view.devicePixelRatio = 2;
    addTearDown(tester.view.reset);
    await tester.pumpWidget(
      RepaintBoundary(
        child: MaterialApp(
          debugShowCheckedModeBanner: false,
          theme: studioTheme(Brightness.dark),
          home: XlRemoteView(
            endpoint: 'mpc',
            frames: () => screens.stream,
            actions: [XlViewAction(icon: Icons.terminal, label: 'SSH capture', onPressed: () {})],
            hardware: (screen, {required onFullScreen, required onClose, required onActive}) =>
                Builder(
                  builder: (context) =>
                      TextButton(onPressed: onClose, child: const Text('close controls')),
                ),
          ),
        ),
      ),
    );
    screens.add(
      XlScreen(
        Uint8List.fromList([
          for (var i = 0; i < XlScreen.width * XlScreen.height; i++) ...[48, 54, 80, 255],
        ]),
      ),
    );
    Future<void> settle() async {
      for (var i = 0; i < 5; i++) {
        await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 100)));
        await tester.pump(const Duration(milliseconds: 100));
      }
    }

    Future<void> shoot(String name) async {
      await settle();
      await tester.runAsync(() async {
        final boundary = tester.renderObject<RenderRepaintBoundary>(
          find.byType(RepaintBoundary).first,
        );
        final image = await boundary.toImage(pixelRatio: 2);
        final data = await image.toByteData(format: ui.ImageByteFormat.png);
        File(
          '${Platform.environment['DECK_SHOTS']}/$name.png',
        ).writeAsBytesSync(data!.buffer.asUint8List());
      });
    }

    await settle();
    await tester.tap(find.text('close controls'));
    await shoot('plain-upright');
    tester.view.physicalSize = const Size(932, 430) * 2;
    await shoot('plain-sideways');
    await tester.pumpWidget(const SizedBox());
  });
}
