// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:tuiskindeck/ai_connection.dart';
import 'package:tuiskindeck/ai_provider.dart';
import 'package:tuiskindeck/widgets/onboarding_dialog.dart';

void main() {
  setUp(() {
    FlutterSecureStorage.setMockInitialValues({});
    aiConnection.value = null;
    appleAgentSelected.value = false;
    appleAgentReadiness.value = 'unavailable';
  });

  tearDown(() {
    aiConnection.value = null;
    appleAgentSelected.value = false;
    appleAgentReadiness.value = 'unavailable';
  });

  group('OnboardingPrefs', () {
    test('tracks completion state and resets cleanly', () async {
      expect(await OnboardingPrefs.isCompleted(), isFalse);

      await OnboardingPrefs.markCompleted();
      expect(await OnboardingPrefs.isCompleted(), isTrue);

      await OnboardingPrefs.reset();
      expect(await OnboardingPrefs.isCompleted(), isFalse);
    });
  });

  Widget buildHost({required Future<void> Function(BuildContext context) onLaunch}) => MaterialApp(
    home: Scaffold(
      body: Builder(
        builder: (context) => Center(
          child: TextButton(
            onPressed: () => onLaunch(context),
            child: const Text('Open Onboarding'),
          ),
        ),
      ),
    ),
  );

  Future<void> tapText(WidgetTester tester, String label) async {
    final target = find.text(label).last;
    await tester.ensureVisible(target);
    await tester.tap(target);
    await tester.pumpAndSettle();
  }

  testWidgets(
    'steps through all 3 onboarding pages, updates live AI status, and invokes callbacks',
    (tester) async {
      tester.view.physicalSize = const Size(1280, 900);
      tester.view.devicePixelRatio = 1;
      addTearDown(tester.view.resetPhysicalSize);
      addTearDown(tester.view.resetDevicePixelRatio);

      var gitHubCount = 0;
      var gitHubCalls = 0;

      await tester.pumpWidget(
        buildHost(
          onLaunch: (context) => showOnboarding(
            context,
            savedGitHubCount: () async => gitHubCount,
            onAddMpc: () async {},
            onAddGitHub: () async {
              gitHubCalls++;
              gitHubCount += 2;
            },
          ),
        ),
      );

      await tapText(tester, 'Open Onboarding');

      // Step 1: MPC & GitHub
      expect(find.text('1/3'), findsOneWidget);
      expect(find.text('Connect MPC & GitHub (Optional)'), findsOneWidget);
      expect(find.text('Back'), findsNothing);
      expect(find.byTooltip('Close'), findsOneWidget);
      await tapText(tester, '+ Add GitHub repository');
      expect(gitHubCalls, 1);
      expect(find.text('2 saved'), findsOneWidget);

      // Step 2: AI Agent (live status observation)
      await tapText(tester, 'Next');
      expect(find.text('2/3'), findsOneWidget);
      expect(find.text('Connect an AI Agent (Optional)'), findsOneWidget);
      expect(find.text('Not connected yet'), findsOneWidget);
      expect(find.text('Configure AI Agent…'), findsOneWidget);
      expect(find.text('Back'), findsOneWidget);
      expect(find.byTooltip('Close'), findsOneWidget);

      aiConnection.value = CloudAi.gemini;
      await tester.pump();
      expect(find.text('Gemini'), findsOneWidget);

      appleAgentSelected.value = true;
      await tester.pump();
      expect(find.text('Apple Intelligence'), findsOneWidget);

      // Forward to Step 3: Welcome / sources
      await tapText(tester, 'Next');
      expect(find.text('3/3'), findsOneWidget);
      expect(find.text('Welcome to TUISkinDeck'), findsOneWidget);
      expect(find.text('Open ZIP'), findsOneWidget);
      expect(find.text('Open folder'), findsOneWidget);
      expect(find.text('From GitHub'), findsOneWidget);
      expect(find.text('From MPC'), findsOneWidget);
      expect(find.text('Workflow'), findsNothing);
      expect(find.byTooltip('Close'), findsOneWidget);
      expect(find.text('Get started'), findsOneWidget);

      await tapText(tester, 'Get started');
      expect(find.text('3/3'), findsNothing);
      expect(tester.takeException(), isNull);
    },
  );

  testWidgets('closes the wizard once an MPC has been added', (tester) async {
    var mpcCount = 0;
    await tester.pumpWidget(
      buildHost(
        onLaunch: (context) => showOnboarding(
          context,
          savedMpcCount: () async => mpcCount,
          onAddMpc: () async => mpcCount++,
        ),
      ),
    );

    await tapText(tester, 'Open Onboarding');
    await tapText(tester, '+ Add MPC device');

    expect(mpcCount, 1);
    expect(find.text('1/3'), findsNothing);
  });

  testWidgets('hides optional connection buttons when showMpc and showGitHub are false', (
    tester,
  ) async {
    await tester.pumpWidget(
      buildHost(
        onLaunch: (context) => showOnboarding(
          context,
          showMpc: false,
          showGitHub: false,
          onAddMpc: () async {},
          onAddGitHub: () async {},
        ),
      ),
    );

    await tapText(tester, 'Open Onboarding');

    expect(find.text('1/3'), findsOneWidget);
    expect(find.text('+ Add MPC device'), findsNothing);
    expect(find.text('+ Add GitHub repository'), findsNothing);

    await tester.tap(find.byTooltip('Close'));
    await tester.pumpAndSettle();
    expect(find.text('1/3'), findsNothing);
  });

  testWidgets('maybeShowOnboarding marks completed on Close and does not re-open', (tester) async {
    await tester.pumpWidget(buildHost(onLaunch: maybeShowOnboarding));

    await tapText(tester, 'Open Onboarding');
    expect(find.text('1/3'), findsOneWidget);

    await tester.tap(find.byTooltip('Close'));
    await tester.pumpAndSettle();
    expect(find.text('1/3'), findsNothing);
    expect(await OnboardingPrefs.isCompleted(), isTrue);

    await tapText(tester, 'Open Onboarding');
    expect(find.text('1/3'), findsNothing);
  });

  testWidgets('maybeShowOnboarding marks completed on Get started and does not re-open', (
    tester,
  ) async {
    await tester.pumpWidget(buildHost(onLaunch: maybeShowOnboarding));

    await tapText(tester, 'Open Onboarding');
    await tapText(tester, 'Next');
    await tapText(tester, 'Next');
    await tapText(tester, 'Get started');

    expect(find.text('3/3'), findsNothing);
    expect(await OnboardingPrefs.isCompleted(), isTrue);

    await tapText(tester, 'Open Onboarding');
    expect(find.text('1/3'), findsNothing);
  });
}
