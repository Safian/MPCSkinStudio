// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';

import '../runtime/resource_orchestrator.dart';

/// Immutable workflow state for the AI Assistant.
class AiAssistantState {
  const AiAssistantState({
    this.busy = false,
    this.stageLabel,
    this.status =
        'No requests sent. Keys stay in this dialog unless explicitly saved to the secure profile.',
    this.generation = 0,
    this.dictating = false,
  });

  final bool busy;
  final String? stageLabel;
  final String status;
  final int generation;
  final bool dictating;

  AiAssistantState copyWith({
    bool? busy,
    String? stageLabel,
    bool clearStage = false,
    String? status,
    int? generation,
    bool? dictating,
  }) => AiAssistantState(
    busy: busy ?? this.busy,
    stageLabel: clearStage ? null : (stageLabel ?? this.stageLabel),
    status: status ?? this.status,
    generation: generation ?? this.generation,
    dictating: dictating ?? this.dictating,
  );

  @override
  bool operator ==(Object other) =>
      other is AiAssistantState &&
      other.busy == busy &&
      other.stageLabel == stageLabel &&
      other.status == status &&
      other.generation == generation &&
      other.dictating == dictating;

  @override
  int get hashCode => Object.hash(busy, stageLabel, status, generation, dictating);
}

/// Manages AI assistant task lifecycle, cooperative cancellation, and status
/// reporting into the global [ResourceOrchestrator] loader pipeline.
class AiAssistantCubit extends Cubit<AiAssistantState> {
  AiAssistantCubit({required this.orchestrator}) : super(const AiAssistantState());

  final ResourceOrchestrator orchestrator;
  CancelToken? _activeCancel;

  /// Starts a tracked AI operation, incrementing the generation counter so
  /// stale responses from cancelled runs are ignored.
  Future<T?> runTask<T>(
    String label,
    Future<T> Function(TaskContext ctx) action, {
    bool blocking = false,
    String? status,
    void Function()? onCancel,
  }) async {
    cancelActive();
    final cancel = CancelToken();
    _activeCancel = cancel;
    final nextGen = state.generation + 1;
    if (onCancel != null) {
      cancel.onCancel(onCancel);
    }
    cancel.onCancel(() {
      if (identical(_activeCancel, cancel)) {
        _activeCancel = null;
        if (!isClosed && state.generation == nextGen) {
          emit(
            state.copyWith(
              busy: false,
              clearStage: true,
              generation: state.generation + 1,
              status: 'Cancelled',
            ),
          );
        }
      }
    });
    if (!isClosed) {
      emit(state.copyWith(busy: true, stageLabel: label, status: status, generation: nextGen));
    }
    try {
      return await orchestrator.run<T>(
        label,
        action,
        lane: TaskLane.io,
        reportBusy: true,
        blocking: blocking,
        cancelToken: cancel,
      );
    } on TaskCancelledException {
      return null;
    } finally {
      if (identical(_activeCancel, cancel)) {
        _activeCancel = null;
      }
      if (!isClosed && state.generation == nextGen) {
        emit(state.copyWith(busy: false, clearStage: true));
      }
    }
  }

  /// Begins a generation-scoped workflow without registering an orchestrator task.
  int beginGeneration({String? status, String? stageLabel}) {
    final nextGen = state.generation + 1;
    if (!isClosed) {
      emit(
        state.copyWith(
          busy: true,
          generation: nextGen,
          status: status,
          stageLabel: stageLabel,
          clearStage: stageLabel == null,
        ),
      );
    }
    return nextGen;
  }

  /// Completes a generation-scoped workflow if [gen] is still current.
  void finishGeneration(int gen, {String? status}) {
    if (!isClosed && state.generation == gen) {
      emit(state.copyWith(busy: false, clearStage: true, status: status));
    }
  }

  /// Cancels any active orchestrated task and invalidates the current generation.
  void cancelActive({String? status}) {
    final token = _activeCancel;
    _activeCancel = null;
    token?.cancel();
    if (!isClosed && (state.busy || status != null)) {
      emit(
        state.copyWith(
          busy: false,
          clearStage: true,
          generation: state.busy ? state.generation + 1 : state.generation,
          status: status,
        ),
      );
    }
  }

  void setBusy(bool busy, {String? status}) {
    if (!isClosed) {
      emit(state.copyWith(busy: busy, status: status, clearStage: !busy));
    }
  }

  void setStatus(String status) {
    if (!isClosed) emit(state.copyWith(status: status));
  }

  void setDictating(bool dictating) {
    if (!isClosed && state.dictating != dictating) {
      emit(state.copyWith(dictating: dictating));
    }
  }

  /// Cancels any active operation and resets workflow state for a fresh thread.
  void reset({String status = 'New chat started.'}) {
    final token = _activeCancel;
    _activeCancel = null;
    token?.cancel();
    if (!isClosed) {
      emit(
        state.copyWith(
          busy: false,
          clearStage: true,
          dictating: false,
          status: status,
          generation: state.generation + 1,
        ),
      );
    }
  }

  @override
  Future<void> close() {
    final token = _activeCancel;
    _activeCancel = null;
    token?.cancel();
    return super.close();
  }
}
