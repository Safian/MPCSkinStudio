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
  }) async {
    cancelActive();
    final cancel = CancelToken();
    _activeCancel = cancel;
    final nextGen = state.generation + 1;
    if (!isClosed) {
      emit(state.copyWith(busy: true, stageLabel: label, generation: nextGen));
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

  void cancelActive() {
    _activeCancel?.cancel();
    _activeCancel = null;
    if (!isClosed && state.busy) {
      emit(state.copyWith(busy: false, clearStage: true, generation: state.generation + 1));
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

  @override
  Future<void> close() {
    _activeCancel?.cancel();
    return super.close();
  }
}
