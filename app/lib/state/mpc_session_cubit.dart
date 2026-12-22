// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';

import '../mpc/lan_stub.dart' if (dart.library.io) '../mpc/lan_dialog.dart' as lan;

/// Immutable reactive snapshot of the active MPC LAN connection.
class MpcSessionState {
  const MpcSessionState({
    this.available = false,
    this.linked = false,
    this.model,
    this.endpoint,
  });

  final bool available;
  final bool linked;
  final String? model;
  final String? endpoint;

  String get label {
    final parts = [if (model != null && model!.isNotEmpty) model!, if (endpoint != null) endpoint!];
    return parts.isEmpty ? 'Not connected' : parts.join(' · ');
  }

  @override
  bool operator ==(Object other) =>
      other is MpcSessionState &&
      other.available == available &&
      other.linked == linked &&
      other.model == model &&
      other.endpoint == endpoint;

  @override
  int get hashCode => Object.hash(available, linked, model, endpoint);
}

/// Reactive BLoC facade over [lan.lanStatus] so widgets observe MPC LAN status
/// through BlocBuilder/BlocSelector without manual ValueNotifier listeners.
class MpcSessionCubit extends Cubit<MpcSessionState> {
  MpcSessionCubit() : super(_snapshot()) {
    lan.lanStatus.addListener(_sync);
  }

  static MpcSessionState _snapshot() {
    final current = lan.lanStatus.value;
    return MpcSessionState(
      available: lan.lanAvailable,
      linked: lan.lanLinked,
      model: current?.model,
      endpoint: current?.endpoint,
    );
  }

  void _sync() {
    if (isClosed) return;
    final next = _snapshot();
    if (next != state) emit(next);
  }

  Future<void> reconnectLast() => lan.reconnectLastMpc();

  @override
  Future<void> close() {
    lan.lanStatus.removeListener(_sync);
    return super.close();
  }
}
