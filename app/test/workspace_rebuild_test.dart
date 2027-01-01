// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:tuiskindeck/document.dart';
import 'package:tuiskindeck/inspector_panel.dart';
import 'package:tuiskindeck/main.dart';
import 'package:tuiskindeck/state/busy_cubit.dart';
import 'package:tuiskindeck/state/document_providers.dart';
import 'package:tuiskindeck/state/mpc_session_cubit.dart';
import 'package:tuiskindeck/state/ui_effect_cubit.dart';
import 'package:tuiskindeck/state/workspace_layout_cubit.dart';

import 'document_test.dart' show GpuBridge;

void main() {
  testWidgets('selecting a layer rebuilds the editor panels', (tester) async {
    FlutterSecureStorage.setMockInitialValues({});
    tester.view.physicalSize = const Size(1440, 900);
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.resetPhysicalSize);
    addTearDown(tester.view.resetDevicePixelRatio);
    final container = ProviderContainer(
      overrides: [bridgeProvider.overrideWithValue(GpuBridge())],
    );
    addTearDown(container.dispose);
    final document = container.read(documentProvider);
    await document.open('factory', genericMode: true);

    await tester.pumpWidget(
      UncontrolledProviderScope(
        container: container,
        child: MultiBlocProvider(
          providers: [
            BlocProvider<BusyCubit>.value(value: container.read(busyCubitProvider)),
            BlocProvider<UiEffectCubit>.value(value: container.read(uiEffectCubitProvider)),
            BlocProvider<WorkspaceLayoutCubit>.value(
              value: container.read(workspaceLayoutCubitProvider),
            ),
            BlocProvider<MpcSessionCubit>.value(value: container.read(mpcSessionCubitProvider)),
          ],
          child: const MaterialApp(home: Workspace()),
        ),
      ),
    );
    await tester.pump(const Duration(seconds: 1));

    final before = tester.widget<Inspector>(find.byType(Inspector));
    document.selectNode('movable');
    await tester.pump();

    expect(document.selectedId, 'movable');
    expect(identical(tester.widget<Inspector>(find.byType(Inspector)), before), isFalse);
    await tester.pumpWidget(const SizedBox());
  });
}
