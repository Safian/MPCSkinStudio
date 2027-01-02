// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:tuiskindeck/mpc/remote_screen_page.dart';
import 'package:tuiskindeck/studio_theme.dart';

void main() {
  testWidgets('Remote Screen off: the SSH picture shows at once and offers to switch it on', (
    tester,
  ) async {
    await tester.pumpWidget(
      MaterialApp(
        theme: studioTheme(Brightness.dark),
        home: RemoteScreenPage(
          host: '192.0.2.1',
          settings: () async => (known: true, on: false, password: ''),
          switchOn: () async {},
          fallback: (back, notice) =>
              Scaffold(body: Column(children: [?notice, const Text('SSH picture')])),
        ),
      ),
    );
    await tester.pumpAndSettle();
    expect(find.text('SSH picture'), findsOneWidget);
    await tester.tap(find.text('Switch it on'));
    await tester.pumpAndSettle();
    expect(find.text('Switch Remote Screen on?'), findsOneWidget);
  });
}
