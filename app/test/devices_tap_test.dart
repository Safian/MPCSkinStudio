// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;
import 'package:tuiskindeck/dashboard_screen.dart';
import 'package:tuiskindeck/features/shell/shell_sidebar.dart';
import 'package:tuiskindeck/mpc/lan_device.dart';
import 'package:tuiskindeck/mpc/lan_sessions.dart';
import 'package:tuiskindeck/mpc/mpc_discovery.dart' as discovery;
import 'package:tuiskindeck/state/busy_cubit.dart';
import 'package:tuiskindeck/state/document_providers.dart';
import 'package:tuiskindeck/state/mpc_session_cubit.dart';
import 'package:tuiskindeck/state/ui_effect_cubit.dart';
import 'package:tuiskindeck/studio_theme.dart';
import 'package:tuiskindeck/studio_vault.dart';

class _Device implements MpcLanDevice {
  var _closed = false;
  final _done = Completer<void>();

  @override
  Future<void> get done => _done.future;

  @override
  bool get isClosed => _closed;

  @override
  void close() => _closed = true;

  @override
  Future<String?> modelName() async => 'MPC XL';

  @override
  String? remoteTouchBinary;

  @override
  Future<String?> detectTouchBinary() async => null;

  @override
  Future<String?> detectMidiOutput() async => null;

  @override
  dynamic noSuchMethod(Invocation invocation) => super.noSuchMethod(invocation);
}

void main() {
  late Directory temp;

  setUp(() {
    temp = Directory.systemTemp.createTempSync('devices_tap_test_');
    StudioVault.vaultFileOverride = p.join(temp.path, 'credentials.v1.json');
    StudioVault.secureStoreOverride = false;
    FlutterSecureStorage.setMockInitialValues({});
    discovery.scanResultOverride = const [];
  });

  tearDown(() {
    StudioVault.vaultFileOverride = null;
    StudioVault.secureStoreOverride = null;
    discovery.scanResultOverride = null;
    temp.deleteSync(recursive: true);
  });

  /// The vault reads and writes real files, outside the test's clock.
  Future<void> settle(WidgetTester tester) async {
    // Every step of a file read needs a turn of both clocks.
    for (var i = 0; i < 60; i++) {
      await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 5)));
      await tester.pump(const Duration(milliseconds: 100));
    }
  }

  Future<List<(ShellTab, String?)>> pump(WidgetTester tester) async {
    File(StudioVault.vaultFileOverride!).writeAsStringSync(
      jsonEncode({
        'studio.mpc-saved-devices.v1':
            '[{"host":"10.0.0.2","port":22,"user":"root","name":"Studio XL"}]',
      }),
    );
    final opened = <(ShellTab, String?)>[];
    tester.view.physicalSize = const Size(1000, 800);
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.reset);
    // The login dialog uses the app's blocs.
    final container = ProviderContainer();
    addTearDown(container.dispose);
    await tester.pumpWidget(
      UncontrolledProviderScope(
        container: container,
        child: MultiBlocProvider(
          providers: [
            BlocProvider<BusyCubit>.value(value: container.read(busyCubitProvider)),
            BlocProvider<UiEffectCubit>.value(value: container.read(uiEffectCubitProvider)),
            BlocProvider<MpcSessionCubit>.value(value: container.read(mpcSessionCubitProvider)),
          ],
          child: MaterialApp(
            theme: studioTheme(Brightness.dark),
            home: Scaffold(
              body: DashboardScreen(
                activeEndpoint: null,
                onOpenWorkspace: (tab, {endpoint, title}) => opened.add((tab, endpoint)),
                onOpenProject: (_, _, _) {},
                onDevicesChanged: () {},
                continueSkin: const SizedBox.shrink(),
                recentSkins: const SizedBox.shrink(),
              ),
            ),
          ),
        ),
      ),
    );
    await settle(tester);
    return opened;
  }

  // One test: the storage keeps its queue between tests, in the clock of the first one.
  testWidgets('a tap on an MPC card asks for the login, then opens its screen', (tester) async {
    final opened = await pump(tester);
    await tester.tap(find.text('Studio XL'));
    await settle(tester);
    expect(
      find.text('There is no saved login for this MPC. Enter its password to connect.'),
      findsOneWidget,
    );
    expect(opened, isEmpty);
    tester.state<NavigatorState>(find.byType(Navigator).first).pop();
    await settle(tester);

    registerMpc(
      LanSession(_Device(), 'key', const MpcAddress('10.0.0.2', 22, 'root')),
      activate: true,
    );
    await settle(tester);
    await tester.tap(find.text('Studio XL'));
    expect(opened, [(ShellTab.screen, '10.0.0.2:22')]);
    opened.clear();
    await tester.tap(find.text('Disconnect'));
    await settle(tester);
    expect(opened, isEmpty);
    expect(find.text('Connect'), findsOneWidget);
  });
}
