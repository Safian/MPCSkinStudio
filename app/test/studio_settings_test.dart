// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:synthyboy_skin_studio/github_accounts.dart';
import 'package:synthyboy_skin_studio/mpc/saved_mpcs.dart';
import 'package:synthyboy_skin_studio/widgets/studio_settings_dialog.dart';

void main() {
  testWidgets('StudioSettings manages General, AI Agent, MPC, and GitHub connections', (
    tester,
  ) async {
    FlutterSecureStorage.setMockInitialValues({});
    await saveMpcDevice(
      const SavedMpcDevice(
        host: '192.168.1.44',
        port: 22,
        user: 'root',
        name: 'MPC Key 61',
      ),
    );
    await saveGitHubRepo(
      const SavedGitHubRepo(
        owner: 'open-mpc',
        name: 'synthyboy-skins',
        branch: 'main',
        authMode: 'pat',
      ),
      token: 'ghp_initial_token',
    );

    var onboardingOpened = false;
    await tester.pumpWidget(
      MaterialApp(
        home: Scaffold(
          body: Builder(
            builder: (context) => TextButton(
              onPressed: () => showStudioSettings(
                context,
                onOpenOnboarding: () => onboardingOpened = true,
              ),
              child: const Text('Open Settings'),
            ),
          ),
        ),
      ),
    );

    await tester.tap(find.text('Open Settings'));
    await tester.pumpAndSettle();

    // General tab
    expect(find.text('Setup guide'), findsOneWidget);
    expect(find.text('Diagnostic log'), findsOneWidget);

    // AI Agent tab
    await tester.tap(find.text('AI Agent'));
    await tester.pumpAndSettle();
    expect(find.text('Configure AI providers & keys…'), findsOneWidget);

    // MPC tab: edit and delete saved MPC
    await tester.tap(find.text('MPC'));
    await tester.pumpAndSettle();
    expect(find.text('MPC Key 61'), findsOneWidget);

    await tester.tap(find.byTooltip('Edit MPC device'));
    await tester.pumpAndSettle();
    await tester.enterText(
      find.widgetWithText(TextField, 'Display name (optional)'),
      'Studio XL',
    );
    await tester.tap(find.text('Save'));
    await tester.pumpAndSettle();
    expect(find.text('Studio XL'), findsOneWidget);
    expect((await listSavedMpcs()).single.displayTitle, 'Studio XL');

    await tester.tap(find.byTooltip('Delete MPC device'));
    await tester.pumpAndSettle();
    await tester.tap(find.text('Delete'));
    await tester.pumpAndSettle();
    expect(await listSavedMpcs(), isEmpty);

    // GitHub tab: edit and delete saved repository
    await tester.tap(find.text('GitHub'));
    await tester.pumpAndSettle();
    expect(find.text('open-mpc/synthyboy-skins'), findsOneWidget);

    await tester.tap(find.byTooltip('Edit repository'));
    await tester.pumpAndSettle();
    await tester.enterText(
      find.widgetWithText(TextField, 'Branch (optional)'),
      'develop',
    );
    await tester.tap(find.text('Save'));
    await tester.pumpAndSettle();
    expect((await listSavedGitHubRepos()).single.branch, 'develop');
    expect(await readGitHubToken(repoId: 'open-mpc/synthyboy-skins@develop'), 'ghp_initial_token');

    await tester.tap(find.byTooltip('Delete repository'));
    await tester.pumpAndSettle();
    await tester.tap(find.text('Delete'));
    await tester.pumpAndSettle();
    expect(await listSavedGitHubRepos(), isEmpty);

    // General tab Setup guide callback
    await tester.tap(find.text('General'));
    await tester.pumpAndSettle();
    await tester.tap(find.text('Setup guide'));
    await tester.pumpAndSettle();
    expect(onboardingOpened, isTrue);
  });
}
