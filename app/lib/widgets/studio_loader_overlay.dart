// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:material_ui/material_ui.dart';

import '../state/busy_cubit.dart';

/// Unified loader overlay driven by [BusyCubit].
///
/// - Light/background tasks display a slim non-blocking top progress bar and
///   a subtle status pill so the user always knows work is underway.
/// - Heavy blocking tasks display a centered progress card with progress
///   percentage (when determinate) and a Cancel button when cancellable.
class StudioLoaderOverlay extends StatelessWidget {
  const StudioLoaderOverlay({super.key, required this.child});

  final Widget child;

  @override
  Widget build(BuildContext context) => Stack(
    children: [
      child,
      BlocBuilder<BusyCubit, BusyState>(
        builder: (context, state) {
          if (!state.isBusy) return const SizedBox.shrink();
          final blocking = state.blockingTask;
          if (blocking != null) {
            return _BlockingLoader(task: blocking);
          }
          final active = state.activeTask!;
          return _NonBlockingLoader(task: active, taskCount: state.tasks.length);
        },
      ),
    ],
  );
}

class _NonBlockingLoader extends StatelessWidget {
  const _NonBlockingLoader({required this.task, required this.taskCount});

  final BusyTask task;
  final int taskCount;

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final caption = taskCount > 1 ? '${task.label} (+${taskCount - 1})' : task.label;
    return IgnorePointer(
      ignoring: !task.cancellable,
      child: Align(
        alignment: Alignment.topCenter,
        child: SafeArea(
          bottom: false,
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              LinearProgressIndicator(
                value: task.progress,
                minHeight: 2.5,
                backgroundColor: scheme.surfaceContainerHighest.withValues(alpha: 0.45),
              ),
              Padding(
                padding: const EdgeInsets.only(top: 6),
                child: Material(
                  color: scheme.surfaceContainerHigh.withValues(alpha: 0.94),
                  elevation: 3,
                  borderRadius: BorderRadius.circular(20),
                  child: Padding(
                    padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 5),
                    child: Row(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        SizedBox.square(
                          dimension: 13,
                          child: CircularProgressIndicator(
                            value: task.progress,
                            strokeWidth: 2,
                          ),
                        ),
                        const SizedBox(width: 8),
                        Flexible(
                          child: Text(
                            task.detail == null ? caption : '$caption · ${task.detail}',
                            maxLines: 1,
                            overflow: TextOverflow.ellipsis,
                            style: Theme.of(context).textTheme.labelMedium,
                          ),
                        ),
                        if (task.cancellable) ...[
                          const SizedBox(width: 6),
                          InkWell(
                            borderRadius: BorderRadius.circular(12),
                            onTap: () => context.read<BusyCubit>().cancelTask(task.id),
                            child: const Padding(
                              padding: EdgeInsets.all(2),
                              child: Icon(Icons.close, size: 14),
                            ),
                          ),
                        ],
                      ],
                    ),
                  ),
                ),
              ),
            ],
          ),
        ),
      ),
    );
  }
}

class _BlockingLoader extends StatelessWidget {
  const _BlockingLoader({required this.task});

  final BusyTask task;

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final pct = task.progress == null ? null : '${(task.progress! * 100).round()}%';
    return Positioned.fill(
      child: ColoredBox(
        color: Colors.black.withValues(alpha: 0.42),
        child: Center(
          child: ConstrainedBox(
            constraints: const BoxConstraints(minWidth: 260, maxWidth: 380),
            child: Material(
              color: scheme.surfaceContainerHigh,
              elevation: 8,
              borderRadius: BorderRadius.circular(16),
              child: Padding(
                padding: const EdgeInsets.all(20),
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Row(
                      children: [
                        SizedBox.square(
                          dimension: 20,
                          child: CircularProgressIndicator(
                            value: task.progress,
                            strokeWidth: 2.5,
                          ),
                        ),
                        const SizedBox(width: 12),
                        Expanded(
                          child: Text(
                            task.label,
                            style: Theme.of(context).textTheme.titleMedium,
                          ),
                        ),
                        if (pct != null)
                          Text(
                            pct,
                            style: Theme.of(context).textTheme.labelMedium,
                          ),
                      ],
                    ),
                    if (task.detail != null) ...[
                      const SizedBox(height: 8),
                      Text(
                        task.detail!,
                        style: Theme.of(context).textTheme.bodySmall?.copyWith(
                          color: scheme.onSurfaceVariant,
                        ),
                      ),
                    ],
                    const SizedBox(height: 14),
                    ClipRRect(
                      borderRadius: BorderRadius.circular(4),
                      child: LinearProgressIndicator(value: task.progress, minHeight: 4),
                    ),
                    if (task.cancellable) ...[
                      const SizedBox(height: 12),
                      Align(
                        alignment: Alignment.centerRight,
                        child: TextButton(
                          onPressed: () => context.read<BusyCubit>().cancelTask(task.id),
                          child: const Text('Cancel'),
                        ),
                      ),
                    ],
                  ],
                ),
              ),
            ),
          ),
        ),
      ),
    );
  }
}
