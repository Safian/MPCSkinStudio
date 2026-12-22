// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';

/// Immutable chrome & panel visibility state for the editor workspace.
class WorkspaceLayoutState {
  const WorkspaceLayoutState({
    this.sidebarVisible = true,
    this.inspectorVisible = true,
    this.problemsVisible = false,
  });

  final bool sidebarVisible;
  final bool inspectorVisible;
  final bool problemsVisible;

  WorkspaceLayoutState copyWith({
    bool? sidebarVisible,
    bool? inspectorVisible,
    bool? problemsVisible,
  }) => WorkspaceLayoutState(
    sidebarVisible: sidebarVisible ?? this.sidebarVisible,
    inspectorVisible: inspectorVisible ?? this.inspectorVisible,
    problemsVisible: problemsVisible ?? this.problemsVisible,
  );
}

/// Isolates workspace panel toggles so flipping sidebar/inspector/problems
/// does not rebuild unrelated editor subtrees.
class WorkspaceLayoutCubit extends Cubit<WorkspaceLayoutState> {
  WorkspaceLayoutCubit() : super(const WorkspaceLayoutState());

  void toggleSidebar() => emit(state.copyWith(sidebarVisible: !state.sidebarVisible));

  void toggleInspector() => emit(state.copyWith(inspectorVisible: !state.inspectorVisible));

  void toggleProblems() => emit(state.copyWith(problemsVisible: !state.problemsVisible));

  void setProblemsVisible(bool visible) {
    if (state.problemsVisible != visible) {
      emit(state.copyWith(problemsVisible: visible));
    }
  }

  void reset() => emit(const WorkspaceLayoutState());
}
