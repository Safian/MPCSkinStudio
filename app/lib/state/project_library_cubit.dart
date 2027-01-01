// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';

import '../project_thumbnail.dart';
import '../runtime/resource_orchestrator.dart';
import '../tool_bridge.dart';
import 'ui_effect_cubit.dart';

/// Immutable state for the Project Library MVVM screen.
class ProjectLibraryState {
  const ProjectLibraryState({
    this.projects = const <Json>[],
    this.loaded = false,
    this.working = false,
    this.error,
  });

  final List<Json> projects;
  final bool loaded;
  final bool working;
  final String? error;

  ProjectLibraryState copyWith({
    List<Json>? projects,
    bool? loaded,
    bool? working,
    String? error,
    bool clearError = false,
  }) => ProjectLibraryState(
    projects: projects ?? this.projects,
    loaded: loaded ?? this.loaded,
    working: working ?? this.working,
    error: clearError ? null : (error ?? this.error),
  );
}

/// BLoC/Cubit owning project list loading, sorting, creation, import,
/// and guarded project operations routed through [ResourceOrchestrator].
class ProjectLibraryCubit extends Cubit<ProjectLibraryState> {
  ProjectLibraryCubit({
    required this.bridge,
    required this.storePath,
    required this.orchestrator,
    required this.effects,
    this.recover,
  }) : super(const ProjectLibraryState());

  final ToolBridge bridge;
  final String Function() storePath;
  final ResourceOrchestrator orchestrator;
  final UiEffectCubit effects;

  /// Brings back what an earlier run could not save; runs once, before the first listing.
  final Future<void> Function()? recover;
  Future<void>? _recovery;

  static int _created(Json record) {
    final seconds = record['created'];
    return seconds is int && seconds > 0 && seconds < 8640000000000 ? seconds : 0;
  }

  Future<void> refresh({bool showLoader = false}) async {
    try {
      await (_recovery ??= recover?.call());
      final rows = await orchestrator.run<List<dynamic>>(
        'Loading projects',
        (_) async => await bridge.call('projectList', {'store': storePath()}) as List<dynamic>,
        lane: TaskLane.io,
        reportBusy: showLoader,
      );
      final sorted = rows.cast<Json>().toList()
        ..sort((a, b) {
          final newest = _created(b).compareTo(_created(a));
          return newest != 0 ? newest : b['id'].toString().compareTo(a['id'].toString());
        });
      if (!isClosed) {
        emit(state.copyWith(projects: sorted, loaded: true));
      }
    } catch (error) {
      if (!isClosed) {
        emit(state.copyWith(error: error.toString(), loaded: true));
      }
    }
  }

  /// Runs a guarded project mutation or import with optional loader feedback.
  /// Keep [blocking] false whenever [action] opens an interactive dialog or picker.
  Future<Json?> runGuarded(
    String operation,
    Future<Json?> Function() action, {
    bool blocking = false,
    bool reportBusy = false,
    String? label,
  }) async {
    if (state.working || isClosed) return null;
    emit(state.copyWith(working: true, clearError: true));
    try {
      final record = await orchestrator.run<Json?>(
        label ?? _titleCase(operation),
        (_) => action(),
        lane: TaskLane.io,
        reportBusy: reportBusy,
        blocking: blocking,
      );
      if (record?['path'] case final String path) {
        invalidateProjectThumbnail(path);
      }
      return record;
    } catch (error) {
      if (!isClosed) {
        emit(
          state.copyWith(
            error: "Couldn't $operation. ${error.toString().replaceFirst('Exception: ', '')}",
          ),
        );
      }
      return null;
    } finally {
      if (!isClosed) {
        await refresh();
      }
      if (!isClosed) {
        emit(state.copyWith(working: false));
      }
    }
  }

  Future<void> importSharedArchive(String name, List<int> bytes) async {
    try {
      final result = await orchestrator.run<Json>(
        'Importing $name',
        (_) async =>
            await bridge.call('projectImport', {
              'store': storePath(),
              'fileName': name,
              'bytes': bytes,
            }) as Json,
        lane: TaskLane.io,
        reportBusy: true,
        blocking: true,
      );
      if (result['path'] case final String path) {
        invalidateProjectThumbnail(path);
      }
      await refresh();
      effects.showSnackBar('Imported ${result['name']} into Skin Projects.');
    } catch (failure) {
      effects.showError(failure, prefix: 'Could not import the shared skin:');
    }
  }

  void setError(String? message) {
    if (!isClosed) {
      emit(message == null ? state.copyWith(clearError: true) : state.copyWith(error: message));
    }
  }

  static String _titleCase(String text) {
    if (text.isEmpty) return 'Working';
    return text[0].toUpperCase() + text.substring(1);
  }
}
