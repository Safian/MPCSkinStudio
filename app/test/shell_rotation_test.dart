// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;
import 'package:tuiskindeck/dashboard_screen.dart';
import 'package:tuiskindeck/document.dart';
import 'package:tuiskindeck/features/shell/app_shell.dart';

import 'package:tuiskindeck/mpc/mpc_discovery.dart' as discovery;
import 'package:tuiskindeck/state/busy_cubit.dart';
import 'package:tuiskindeck/state/document_providers.dart';
import 'package:tuiskindeck/state/mpc_session_cubit.dart';
import 'package:tuiskindeck/state/project_library_cubit.dart';
import 'package:tuiskindeck/state/workspace_layout_cubit.dart';
import 'package:tuiskindeck/state/ui_effect_cubit.dart';
import 'package:tuiskindeck/studio_theme.dart';
import 'package:tuiskindeck/studio_vault.dart';

import 'document_test.dart' show GpuBridge;

void main() {
  testWidgets('turning a phone keeps the page and what it holds', (tester) async {
    final temp = Directory.systemTemp.createTempSync('shell_rotation_test_');
    StudioVault.vaultFileOverride = p.join(temp.path, 'credentials.v1.json');
    StudioVault.secureStoreOverride = false;
    FlutterSecureStorage.setMockInitialValues({});
    discovery.scanResultOverride = const [];
    addTearDown(() {
      StudioVault.vaultFileOverride = null;
      StudioVault.secureStoreOverride = null;
      discovery.scanResultOverride = null;
      temp.deleteSync(recursive: true);
    });
    // A phone is narrower than the wide shell upright and wider than it sideways.
    tester.view.physicalSize = const Size(430, 932);
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.reset);
    final container = ProviderContainer(overrides: [bridgeProvider.overrideWithValue(GpuBridge())]);
    addTearDown(container.dispose);
    await tester.pumpWidget(
      UncontrolledProviderScope(
        container: container,
        child: MultiBlocProvider(
          providers: [
            BlocProvider<BusyCubit>.value(value: container.read(busyCubitProvider)),
            BlocProvider<UiEffectCubit>.value(value: container.read(uiEffectCubitProvider)),
            BlocProvider<MpcSessionCubit>.value(value: container.read(mpcSessionCubitProvider)),
            BlocProvider<WorkspaceLayoutCubit>.value(
              value: container.read(workspaceLayoutCubitProvider),
            ),
            BlocProvider<ProjectLibraryCubit>.value(
              value: container.read(projectLibraryCubitProvider),
            ),
          ],
          child: MaterialApp(theme: studioTheme(Brightness.dark), home: const AppShell()),
        ),
      ),
    );
    await tester.pump(const Duration(milliseconds: 100));
    final page = tester.state(find.byType(DashboardScreen));
    for (final size in const [Size(932, 430), Size(430, 932)]) {
      tester.view.physicalSize = size;
      await tester.pump(const Duration(milliseconds: 100));
      expect(tester.state(find.byType(DashboardScreen)), same(page), reason: '$size');
    }
    await tester.pumpWidget(const SizedBox());
    await tester.pump(const Duration(seconds: 2));
  });
}
