// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
@TestOn('vm')
library;

import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:tuiskindeck/app_version.dart';
import 'package:tuiskindeck/widgets/app_menu.dart';

PlatformMenu _menu(String label) => PlatformMenu(label: label, menus: const []);

List<String> _labels() => [for (final menu in appMenus.menus) (menu as PlatformMenu).label];

void main() {
  test('the shown version is the one of the package', () {
    expect(
      File('pubspec.yaml').readAsStringSync(),
      contains('\nversion: $appVersion+$appBuildNumber\n'),
    );
  });

  testWidgets('several screens share one menu bar', (tester) async {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    var filesShown = false;
    late StateSetter update;
    await tester.pumpWidget(
      MaterialApp(
        builder: (_, child) => AppMenuHost(child: child!),
        home: ScreenMenus(
          base: true,
          menus: [_menu('App'), _menu('File'), _menu('Help')],
          child: StatefulBuilder(
            builder: (context, setState) {
              update = setState;
              return ScreenMenus(
                active: filesShown,
                menus: [_menu('App'), _menu('Files'), _menu('Help')],
                child: const SizedBox(),
              );
            },
          ),
        ),
      ),
    );
    await tester.pump();
    expect(_labels(), ['App', 'File', 'Help']);

    update(() => filesShown = true);
    await tester.pump();
    await tester.pump();
    expect(_labels(), ['App', 'File', 'Help', 'Files']);
    expect(find.byType(PlatformMenuBar), findsOneWidget);
    expect(tester.takeException(), isNull);

    update(() => filesShown = false);
    await tester.pump();
    await tester.pump();
    expect(_labels(), ['App', 'File', 'Help']);

    await tester.pumpWidget(const SizedBox());
    await tester.pump();
    debugDefaultTargetPlatformOverride = null;
  });
}
