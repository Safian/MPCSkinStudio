// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';

import '../runtime/resource_orchestrator.dart';

/// Immutable description of a running background or modal operation.
class BusyTask {
  const BusyTask({
    required this.id,
    required this.label,
    this.detail,
    this.progress,
    this.blocking = false,
    this.cancelToken,
  });

  final String id;
  final String label;
  final String? detail;
  final double? progress;
  final bool blocking;
  final CancelToken? cancelToken;

  bool get cancellable => cancelToken != null && !cancelToken!.isCancelled;

  BusyTask copyWith({
    String? label,
    String? detail,
    double? progress,
    bool clearProgress = false,
  }) => BusyTask(
    id: id,
    label: label ?? this.label,
    detail: detail ?? this.detail,
    progress: clearProgress ? null : (progress ?? this.progress),
    blocking: blocking,
    cancelToken: cancelToken,
  );
}

/// Snapshot of all currently executing orchestrated tasks.
class BusyState {
  const BusyState({this.tasks = const <BusyTask>[]});

  final List<BusyTask> tasks;

  bool get isBusy => tasks.isNotEmpty;

  BusyTask? get blockingTask {
    for (var i = tasks.length - 1; i >= 0; i--) {
      if (tasks[i].blocking) return tasks[i];
    }
    return null;
  }

  BusyTask? get activeTask => blockingTask ?? (tasks.isEmpty ? null : tasks.last);
}

/// Cubit tracking active async operations and driving [StudioLoaderOverlay].
class BusyCubit extends Cubit<BusyState> implements TaskObserver {
  BusyCubit() : super(const BusyState());

  int _sequence = 0;

  @override
  String onTaskStarted({
    required String label,
    String? detail,
    required bool blocking,
    CancelToken? cancelToken,
  }) {
    final id = 'task-${++_sequence}';
    if (!isClosed) {
      emit(
        BusyState(
          tasks: [
            ...state.tasks,
            BusyTask(
              id: id,
              label: label,
              detail: detail,
              blocking: blocking,
              cancelToken: cancelToken,
            ),
          ],
        ),
      );
    }
    return id;
  }

  @override
  void onTaskProgress(String taskId, {double? progress, String? detail}) {
    if (isClosed) return;
    final index = state.tasks.indexWhere((t) => t.id == taskId);
    if (index < 0) return;
    final updated = List<BusyTask>.of(state.tasks);
    updated[index] = updated[index].copyWith(progress: progress, detail: detail);
    emit(BusyState(tasks: updated));
  }

  @override
  void onTaskFinished(String taskId) {
    if (isClosed) return;
    final updated = state.tasks.where((t) => t.id != taskId).toList(growable: false);
    if (updated.length != state.tasks.length) {
      emit(BusyState(tasks: updated));
    }
  }

  /// Convenience wrapper for running an arbitrary async operation with loader feedback.
  Future<T> track<T>(
    String label,
    Future<T> Function() action, {
    String? detail,
    bool blocking = false,
    CancelToken? cancelToken,
  }) async {
    final id = onTaskStarted(
      label: label,
      detail: detail,
      blocking: blocking,
      cancelToken: cancelToken,
    );
    try {
      return await action();
    } finally {
      onTaskFinished(id);
    }
  }

  void cancelTask(String taskId) {
    for (final task in state.tasks) {
      if (task.id == taskId) {
        task.cancelToken?.cancel();
        break;
      }
    }
  }
}
