// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:synthyboy_skin_studio/ai_connection.dart';
import 'package:synthyboy_skin_studio/ai_provider.dart';
import 'package:synthyboy_skin_studio/widgets/onboarding_dialog.dart';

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

  Widget buildHost({
    required Future<void> Function(BuildContext context) onLaunch,
  }) => MaterialApp(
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

  testWidgets('steps through all 3 onboarding pages, updates live AI status, and invokes callbacks', (
    tester,
  ) async {
    tester.view.physicalSize = const Size(1280, 900);
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.resetPhysicalSize);
    addTearDown(tester.view.resetDevicePixelRatio);

    var mpcCount = 0;
    var gitHubCount = 0;
    var mpcCalls = 0;
    var gitHubCalls = 0;

    await tester.pumpWidget(
      buildHost(
        onLaunch: (context) => showOnboarding(
          context,
          savedMpcCount: () async => mpcCount,
          savedGitHubCount: () async => gitHubCount,
          onAddMpc: () async {
            mpcCalls++;
            mpcCount++;
          },
          onAddGitHub: () async {
            gitHubCalls++;
            gitHubCount += 2;
          },
        ),
      ),
    );

    await tapText(tester, 'Open Onboarding');

    // Step 1: Welcome
    expect(find.text('Step 1 of 3'), findsOneWidget);
    expect(find.text('Welcome to MPC Skin Studio'), findsOneWidget);
    expect(find.text('ZIP'), findsOneWidget);
    expect(find.text('Folder'), findsOneWidget);
    expect(find.text('GitHub'), findsOneWidget);
    expect(find.text('MPC'), findsOneWidget);
    expect(find.text('Edit'), findsOneWidget);
    expect(find.text('Live Play'), findsOneWidget);
    expect(find.text('Export/Sync'), findsOneWidget);
    expect(find.text('Back'), findsNothing);
    expect(find.text('Close'), findsOneWidget);

    // Step 2: AI Agent (live status observation)
    await tapText(tester, 'Next');
    expect(find.text('Step 2 of 3'), findsOneWidget);
    expect(find.text('Connect an AI Agent (Optional)'), findsOneWidget);
    expect(find.text('Not connected yet'), findsOneWidget);
    expect(find.text('Configure AI Agent…'), findsOneWidget);
    expect(find.text('Back'), findsOneWidget);
    expect(find.text('Close'), findsOneWidget);

    aiConnection.value = CloudAi.gemini;
    await tester.pump();
    expect(find.text('Gemini'), findsOneWidget);

    appleAgentSelected.value = true;
    await tester.pump();
    expect(find.text('Apple Intelligence'), findsOneWidget);

    // Back to Step 1 and forward to Step 3
    await tapText(tester, 'Back');
    expect(find.text('Step 1 of 3'), findsOneWidget);

    await tapText(tester, 'Next');
    await tapText(tester, 'Next');

    // Step 3: MPC & GitHub
    expect(find.text('Step 3 of 3'), findsOneWidget);
    expect(find.text('Connect MPC & GitHub (Optional)'), findsOneWidget);
    expect(find.text('+ Add MPC device'), findsOneWidget);
    expect(find.text('+ Add GitHub repository'), findsOneWidget);
    expect(find.text('0 saved'), findsNWidgets(2));
    expect(
      find.textContaining('ZIP files and local folders require no setup'),
      findsOneWidget,
    );
    expect(find.text('Close'), findsOneWidget);
    expect(find.text('Get started'), findsOneWidget);

    await tapText(tester, '+ Add MPC device');
    expect(mpcCalls, 1);
    expect(find.text('1 saved'), findsOneWidget);

    await tapText(tester, '+ Add GitHub repository');
    expect(gitHubCalls, 1);
    expect(find.text('2 saved'), findsOneWidget);

    await tapText(tester, 'Get started');
    expect(find.text('Step 3 of 3'), findsNothing);
    expect(tester.takeException(), isNull);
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
    await tapText(tester, 'Next');
    await tapText(tester, 'Next');

    expect(find.text('Step 3 of 3'), findsOneWidget);
    expect(find.text('+ Add MPC device'), findsNothing);
    expect(find.text('+ Add GitHub repository'), findsNothing);

    await tapText(tester, 'Close');
    expect(find.text('Step 3 of 3'), findsNothing);
  });

  testWidgets('maybeShowOnboarding marks completed on Close and does not re-open', (tester) async {
    await tester.pumpWidget(buildHost(onLaunch: maybeShowOnboarding));

    await tapText(tester, 'Open Onboarding');
    expect(find.text('Step 1 of 3'), findsOneWidget);

    await tapText(tester, 'Close');
    expect(find.text('Step 1 of 3'), findsNothing);
    expect(await OnboardingPrefs.isCompleted(), isTrue);

    await tapText(tester, 'Open Onboarding');
    expect(find.text('Step 1 of 3'), findsNothing);
  });

  testWidgets('maybeShowOnboarding marks completed on Get started and does not re-open', (
    tester,
  ) async {
    await tester.pumpWidget(buildHost(onLaunch: maybeShowOnboarding));

    await tapText(tester, 'Open Onboarding');
    await tapText(tester, 'Next');
    await tapText(tester, 'Next');
    await tapText(tester, 'Get started');

    expect(find.text('Step 3 of 3'), findsNothing);
    expect(await OnboardingPrefs.isCompleted(), isTrue);

    await tapText(tester, 'Open Onboarding');
    expect(find.text('Step 1 of 3'), findsNothing);
  });
}
