// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter/foundation.dart';

import '../core/lossless_json.dart' show CoreError;
import '../mpc/mpc_remote_models.dart';

bool isMpcAudioFile(String name) => false;

class MpcEditSession {
  MpcEditSession._();

  String get id => '';
  String get endpoint => '';
  String get remotePath => '';
  String get remoteName => '';
  String get localFilePath => '';
  MpcEditSessionStatus get status => MpcEditSessionStatus.error;
  String? get message => null;
  bool get autoSync => false;
  double? get uploadFraction => null;
  DateTime? get lastSyncedAt => null;
}

class MpcEditSessionManager extends ChangeNotifier {
  List<MpcEditSession> get sessions => const [];
  String? get preferredEditorPath => null;
  bool get preferSystemDefault => false;

  Future<void> loadPreferences() async {}
  Future<void> setPreferredEditor(String? path) async {}
  Future<String?> defaultEditorPathFor(String fileName) async => null;

  Future<MpcEditSession> openForEdit({
    required String endpoint,
    required MpcFileEntry entry,
    String? appPath,
  }) async => throw const CoreError('Editing MPC files requires the desktop app.');

  Future<void> syncSession(String id, {bool forceOverwrite = false}) async {}
  Future<void> saveSessionAsCopy(String id, String newFileName) async {}
  Future<void> keepMpcVersion(String id) async {}
  Future<void> revertSession(String id) async {}
  Future<void> reopenSession(String id, {String? appPath}) async {}
  void setAutoSync(String id, bool value) {}
  Future<void> closeSession(String id) async {}
  Future<bool> hasUnsyncedChanges(String id) async => false;
  Future<List<String>> unsyncedNames() async => const [];
}

final MpcEditSessionManager mpcEditSessions = MpcEditSessionManager();
