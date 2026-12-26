// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async' show unawaited;

import 'package:flutter_bloc/flutter_bloc.dart';

import '../core/lossless_json.dart' show CoreError;
import '../mpc/lan_device.dart';
import '../mpc/lan_sessions.dart';
import 'ui_effect_cubit.dart';

/// Immutable UI state for the MPC LAN connection & transfer dialog.
class LanSessionState {
  const LanSessionState({
    this.targets = const [],
    this.privateKey,
    this.keyName,
    this.error,
    this.status,
    this.busy = false,
    this.adding = false,
    this.rememberCredentials = false,
    this.listedSession,
    this.reviewed = const {},
  });

  final List<MpcLanTarget> targets;
  final String? privateKey;
  final String? keyName;
  final String? error;
  final String? status;
  final bool busy;
  final bool adding;
  final bool rememberCredentials;
  final LanSession? listedSession;
  final Set<(String, String, String)> reviewed;

  LanSessionState copyWith({
    List<MpcLanTarget>? targets,
    String? privateKey,
    String? keyName,
    bool clearKey = false,
    String? error,
    bool clearError = false,
    String? status,
    bool clearStatus = false,
    bool? busy,
    bool? adding,
    bool? rememberCredentials,
    LanSession? listedSession,
    bool clearListedSession = false,
    Set<(String, String, String)>? reviewed,
  }) {
    return LanSessionState(
      targets: targets ?? this.targets,
      privateKey: clearKey ? null : (privateKey ?? this.privateKey),
      keyName: clearKey ? null : (keyName ?? this.keyName),
      error: clearError ? null : (error ?? this.error),
      status: clearStatus ? null : (status ?? this.status),
      busy: busy ?? this.busy,
      adding: adding ?? this.adding,
      rememberCredentials: rememberCredentials ?? this.rememberCredentials,
      listedSession: clearListedSession ? null : (listedSession ?? this.listedSession),
      reviewed: reviewed ?? this.reviewed,
    );
  }
}

/// Manages MPC LAN dialog state, target discovery, and one-shot UI effects.
class LanSessionCubit extends Cubit<LanSessionState> {
  LanSessionCubit({required this.effects, this.onSessionRefresh})
    : super(const LanSessionState()) {
    lanConnections.addListener(_connectionChanged);
  }

  final UiEffectCubit effects;
  final Future<void> Function()? onSessionRefresh;

  void initIfConnected() {
    if (activeSession != null) {
      unawaited(runAction(onSessionRefresh ?? listTargets));
    }
  }

  void _connectionChanged() {
    if (isClosed) return;
    if (!identical(state.listedSession, activeSession)) {
      clearTargets();
    } else {
      notifySessionChanged();
    }
    if (!state.adding &&
        !state.busy &&
        activeSession != null &&
        !identical(state.listedSession, activeSession)) {
      unawaited(runAction(onSessionRefresh ?? listTargets));
    }
  }

  void clearTargets() {
    if (isClosed) return;
    emit(state.copyWith(targets: const []));
  }

  void setTargetsResult(List<MpcLanTarget> targets, LanSession session, {String? status}) {
    if (isClosed) return;
    emit(
      status == null
          ? state.copyWith(targets: targets, listedSession: session)
          : state.copyWith(targets: targets, listedSession: session, status: status),
    );
  }

  void notifySessionChanged() {
    if (isClosed) return;
    emit(state.copyWith());
  }

  void setAdding(bool adding) {
    if (isClosed) return;
    emit(state.copyWith(adding: adding, clearError: true));
  }

  void setRememberCredentials(bool remember) {
    if (isClosed) return;
    emit(state.copyWith(rememberCredentials: remember));
  }

  void setPrivateKey(String? key, String? name) {
    if (isClosed) return;
    if (key == null) {
      emit(state.copyWith(clearKey: true));
    } else {
      emit(state.copyWith(privateKey: key, keyName: name));
    }
  }

  void setStatus(String? status) {
    if (isClosed) return;
    emit(status == null ? state.copyWith(clearStatus: true) : state.copyWith(status: status));
  }

  void setError(String? error) {
    if (isClosed) return;
    emit(error == null ? state.copyWith(clearError: true) : state.copyWith(error: error));
  }

  void markReviewed((String, String, String) key) {
    if (isClosed || state.reviewed.contains(key)) return;
    emit(state.copyWith(reviewed: {...state.reviewed, key}));
  }

  void notifySnackBar(String message) => effects.showSnackBar(message);

  void notifyError(Object error, {String? prefix}) => effects.showError(error, prefix: prefix);

  Future<void> runAction(Future<void> Function() action) async {
    if (state.busy || isClosed) return;
    emit(state.copyWith(busy: true, clearError: true, clearStatus: true));
    try {
      await action();
    } catch (e) {
      if (!isClosed) {
        final message = e is CoreError
            ? e.message
            : 'The connection failed. Check the MPC address, Developer Mode, SSH credentials and local network access.';
        emit(state.copyWith(error: message));
      }
    } finally {
      if (!isClosed) emit(state.copyWith(busy: false));
    }
  }

  Future<void> listTargets() async {
    final connection = activeSession;
    if (connection == null) return;
    final session = connection.device;
    final targets = await session.targets();
    if (isClosed || !identical(connection, activeSession)) return;
    var resolved = targets;
    if (connection.target == null && targets.length == 1) {
      connection.target = targets.first;
    } else if (connection.target != null) {
      final match = targets.where((t) => t.path == connection.target!.path).firstOrNull;
      if (match != null) connection.target = match;
    }
    setTargetsResult(resolved, connection);
  }

  @override
  Future<void> close() {
    lanConnections.removeListener(_connectionChanged);
    return super.close();
  }
}
