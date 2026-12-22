// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';
import 'dart:collection';

import 'package:flutter/foundation.dart' show ComputeCallback, compute, kIsWeb;

/// Cooperative cancellation token passed to orchestrated tasks.
class CancelToken {
  bool _cancelled = false;
  final List<void Function()> _listeners = <void Function()>[];

  bool get isCancelled => _cancelled;

  void cancel() {
    if (_cancelled) return;
    _cancelled = true;
    final callbacks = List<void Function()>.of(_listeners);
    _listeners.clear();
    for (final callback in callbacks) {
      callback();
    }
  }

  void onCancel(void Function() listener) {
    if (_cancelled) {
      listener();
      return;
    }
    _listeners.add(listener);
  }
}

/// Thrown when a scheduled task is cancelled before completion.
class TaskCancelledException implements Exception {
  const TaskCancelledException([this.label = 'Task cancelled']);
  final String label;

  @override
  String toString() => label;
}

/// Execution lanes so background work (thumbnails, warmups) never starves
/// interactive user edits or network I/O.
enum TaskLane {
  interactive(maxConcurrency: 2),
  io(maxConcurrency: 2),
  compute(maxConcurrency: 2),
  background(maxConcurrency: 1);

  const TaskLane({required this.maxConcurrency});
  final int maxConcurrency;
}

/// Lifecycle hooks allowing the UI layer (e.g. [BusyCubit]) to observe
/// orchestrated tasks without coupling the runtime to Flutter widgets.
abstract interface class TaskObserver {
  String onTaskStarted({
    required String label,
    String? detail,
    required bool blocking,
    CancelToken? cancelToken,
  });

  void onTaskProgress(String taskId, {double? progress, String? detail});

  void onTaskFinished(String taskId);
}

/// Smart resource scheduler managing concurrency lanes, cooperative
/// cancellation, isolate offloading, and loader/progress reporting.
class ResourceOrchestrator {
  ResourceOrchestrator({this.observer});

  TaskObserver? observer;

  final Map<TaskLane, int> _running = <TaskLane, int>{
    for (final lane in TaskLane.values) lane: 0,
  };
  final Map<TaskLane, Queue<_QueuedTask<dynamic>>> _queues =
      <TaskLane, Queue<_QueuedTask<dynamic>>>{
        for (final lane in TaskLane.values) lane: Queue<_QueuedTask<dynamic>>(),
      };

  /// Number of currently executing tasks in [lane].
  int activeCount(TaskLane lane) => _running[lane] ?? 0;

  /// Number of queued (waiting) tasks in [lane].
  int queuedCount(TaskLane lane) => _queues[lane]?.length ?? 0;

  /// Schedules [action] in [lane], optionally reporting progress to [observer].
  Future<T> run<T>(
    String label,
    Future<T> Function(TaskContext ctx) action, {
    TaskLane lane = TaskLane.interactive,
    String? detail,
    bool reportBusy = true,
    bool blocking = false,
    CancelToken? cancelToken,
  }) {
    if (cancelToken?.isCancelled ?? false) {
      return Future<T>.error(TaskCancelledException('$label cancelled'));
    }

    final completer = Completer<T>();
    final task = _QueuedTask<T>(
      label: label,
      detail: detail,
      lane: lane,
      reportBusy: reportBusy,
      blocking: blocking,
      cancelToken: cancelToken,
      action: action,
      completer: completer,
    );

    cancelToken?.onCancel(() {
      if (_queues[lane]!.remove(task) && !completer.isCompleted) {
        completer.completeError(TaskCancelledException('$label cancelled'));
      }
    });

    _queues[lane]!.addLast(task);
    _pump(lane);
    return completer.future;
  }

  /// Offloads a pure CPU-bound function to a worker isolate on native platforms
  /// (and runs inline on Web) while respecting [lane] concurrency limits.
  Future<R> runCompute<Q, R>(
    String label,
    ComputeCallback<Q, R> callback,
    Q message, {
    TaskLane lane = TaskLane.compute,
    bool reportBusy = false,
    bool blocking = false,
    CancelToken? cancelToken,
  }) {
    return run<R>(
      label,
      (ctx) async {
        ctx.throwIfCancelled();
        if (kIsWeb) {
          return await callback(message);
        }
        final result = await compute<Q, R>(callback, message, debugLabel: label);
        ctx.throwIfCancelled();
        return result;
      },
      lane: lane,
      reportBusy: reportBusy,
      blocking: blocking,
      cancelToken: cancelToken,
    );
  }

  void _pump(TaskLane lane) {
    final queue = _queues[lane]!;
    while (_running[lane]! < lane.maxConcurrency && queue.isNotEmpty) {
      final task = queue.removeFirst();
      if (task.cancelToken?.isCancelled ?? false) {
        if (!task.completer.isCompleted) {
          task.completer.completeError(TaskCancelledException('${task.label} cancelled'));
        }
        continue;
      }
      _running[lane] = _running[lane]! + 1;
      unawaited(_execute(task));
    }
  }

  Future<void> _execute<T>(_QueuedTask<T> task) async {
    String? taskId;
    if (task.reportBusy && observer != null) {
      taskId = observer!.onTaskStarted(
        label: task.label,
        detail: task.detail,
        blocking: task.blocking,
        cancelToken: task.cancelToken,
      );
    }

    final ctx = TaskContext._(
      cancelToken: task.cancelToken,
      onProgress: (progress, detail) {
        if (taskId != null) {
          observer?.onTaskProgress(taskId, progress: progress, detail: detail);
        }
      },
    );

    try {
      final result = await task.action(ctx);
      if (!task.completer.isCompleted) {
        task.completer.complete(result);
      }
    } catch (error, stack) {
      if (!task.completer.isCompleted) {
        task.completer.completeError(error, stack);
      }
    } finally {
      if (taskId != null) {
        observer?.onTaskFinished(taskId);
      }
      _running[task.lane] = _running[task.lane]! - 1;
      _pump(task.lane);
    }
  }
}

/// Execution context supplied to orchestrated tasks for progress & cancellation.
class TaskContext {
  TaskContext._({this.cancelToken, required void Function(double?, String?) onProgress})
    : _onProgress = onProgress;

  final CancelToken? cancelToken;
  final void Function(double?, String?) _onProgress;

  bool get isCancelled => cancelToken?.isCancelled ?? false;

  void throwIfCancelled() {
    if (isCancelled) {
      throw const TaskCancelledException();
    }
  }

  void reportProgress({double? progress, String? detail}) {
    _onProgress(progress?.clamp(0.0, 1.0), detail);
  }
}

class _QueuedTask<T> {
  _QueuedTask({
    required this.label,
    required this.detail,
    required this.lane,
    required this.reportBusy,
    required this.blocking,
    required this.cancelToken,
    required this.action,
    required this.completer,
  });

  final String label;
  final String? detail;
  final TaskLane lane;
  final bool reportBusy;
  final bool blocking;
  final CancelToken? cancelToken;
  final Future<T> Function(TaskContext ctx) action;
  final Completer<T> completer;
}

/// Process-wide default orchestrator; overridden in Riverpod [ProviderScope].
final ResourceOrchestrator studioOrchestrator = ResourceOrchestrator();
