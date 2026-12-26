// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:synthyboy_skin_studio/widgets/add_project_dialog.dart';

void main() {
  Future<Future<AddProjectChoice?>> openDialog(
    WidgetTester tester, {
    bool showFolder = true,
    bool showGitHub = true,
    bool showMpc = true,
    bool showCompose = true,
    bool hasBackups = true,
  }) async {
    late BuildContext dialogContext;
    await tester.pumpWidget(
      MaterialApp(
        home: Scaffold(
          body: Builder(
            builder: (context) {
              dialogContext = context;
              return const SizedBox.shrink();
            },
          ),
        ),
      ),
    );
    final resultFuture = showAddProjectDialog(
      dialogContext,
      showFolder: showFolder,
      showGitHub: showGitHub,
      showMpc: showMpc,
      showCompose: showCompose,
      hasBackups: hasBackups,
    );
    await tester.pumpAndSettle();
    return resultFuture;
  }

  testWidgets('source tiles and New skin return expected choices', (tester) async {
    final cases = <(String, AddProjectChoice)>[
      ('ZIP', AddProjectChoice.zip),
      ('Folder', AddProjectChoice.folder),
      ('GitHub', AddProjectChoice.github),
      ('MPC', AddProjectChoice.mpc),
      ('New skin', AddProjectChoice.newSkin),
    ];

    for (final (label, expected) in cases) {
      final resultFuture = await openDialog(tester);
      expect(find.text('Add project'), findsOneWidget);
      expect(find.text('Import from'), findsOneWidget);
      await tester.tap(find.text(label));
      await tester.pumpAndSettle();
      expect(await resultFuture, expected);
    }
  });

  testWidgets('More options returns secondary choices and respects visibility flags', (
    tester,
  ) async {
    final menuCases = <(String, AddProjectChoice)>[
      ('Import TUI.json', AddProjectChoice.tui),
      ('Build from screen', AddProjectChoice.compose),
      ('MPC local backups', AddProjectChoice.backups),
    ];

    for (final (label, expected) in menuCases) {
      final resultFuture = await openDialog(tester);
      await tester.tap(find.text('More options'));
      await tester.pumpAndSettle();
      await tester.tap(find.text(label));
      await tester.pumpAndSettle();
      expect(await resultFuture, expected);
    }

    final filteredFuture = await openDialog(
      tester,
      showFolder: false,
      showGitHub: false,
      showMpc: false,
      showCompose: false,
      hasBackups: false,
    );
    expect(find.text('ZIP'), findsOneWidget);
    expect(find.text('Folder'), findsNothing);
    expect(find.text('GitHub'), findsNothing);
    expect(find.text('MPC'), findsNothing);

    await tester.tap(find.text('More options'));
    await tester.pumpAndSettle();
    expect(find.text('Import TUI.json'), findsOneWidget);
    expect(find.text('Build from screen'), findsNothing);
    expect(find.text('MPC local backups'), findsNothing);

    await tester.tapAt(const Offset(10, 10));
    await tester.pumpAndSettle();
    await tester.tap(find.text('Cancel'));
    await tester.pumpAndSettle();
    expect(await filteredFuture, isNull);
  });
}
