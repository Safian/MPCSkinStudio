// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';

enum AgentDock { hidden, voice, compact, expanded }

/// Immutable chrome, panel, focus, and AI dock layout state for [Workspace].
class WorkspaceLayoutState {
  const WorkspaceLayoutState({
    this.sidebarVisible = true,
    this.inspectorVisible = true,
    this.problemsVisible = false,
    this.focused = false,
    this.pane,
    this.placing = false,
    this.agentDock = AgentDock.hidden,
    this.agentOpened = false,
    this.voiceLaunch = 0,
    this.landscapeHud = false,
  });

  final bool sidebarVisible;
  final bool inspectorVisible;
  final bool problemsVisible;
  final bool focused;
  final String? pane;
  final bool placing;
  final AgentDock agentDock;
  final bool agentOpened;
  final int voiceLaunch;
  final bool landscapeHud;

  WorkspaceLayoutState copyWith({
    bool? sidebarVisible,
    bool? inspectorVisible,
    bool? problemsVisible,
    bool? focused,
    String? pane,
    bool clearPane = false,
    bool? placing,
    AgentDock? agentDock,
    bool? agentOpened,
    int? voiceLaunch,
    bool? landscapeHud,
  }) => WorkspaceLayoutState(
    sidebarVisible: sidebarVisible ?? this.sidebarVisible,
    inspectorVisible: inspectorVisible ?? this.inspectorVisible,
    problemsVisible: problemsVisible ?? this.problemsVisible,
    focused: focused ?? this.focused,
    pane: clearPane ? null : (pane ?? this.pane),
    placing: placing ?? this.placing,
    agentDock: agentDock ?? this.agentDock,
    agentOpened: agentOpened ?? this.agentOpened,
    voiceLaunch: voiceLaunch ?? this.voiceLaunch,
    landscapeHud: landscapeHud ?? this.landscapeHud,
  );

  @override
  bool operator ==(Object other) =>
      other is WorkspaceLayoutState &&
      other.sidebarVisible == sidebarVisible &&
      other.inspectorVisible == inspectorVisible &&
      other.problemsVisible == problemsVisible &&
      other.focused == focused &&
      other.pane == pane &&
      other.placing == placing &&
      other.agentDock == agentDock &&
      other.agentOpened == agentOpened &&
      other.voiceLaunch == voiceLaunch &&
      other.landscapeHud == landscapeHud;

  @override
  int get hashCode => Object.hash(
    sidebarVisible,
    inspectorVisible,
    problemsVisible,
    focused,
    pane,
    placing,
    agentDock,
    agentOpened,
    voiceLaunch,
    landscapeHud,
  );
}

/// Isolates workspace chrome & panel toggles so flipping sidebar/inspector/problems
/// or dock state does not rebuild unrelated editor subtrees.
class WorkspaceLayoutCubit extends Cubit<WorkspaceLayoutState> {
  WorkspaceLayoutCubit() : super(const WorkspaceLayoutState());

  void toggleSidebar() => emit(state.copyWith(sidebarVisible: !state.sidebarVisible));

  void setSidebarVisible(bool visible) {
    if (state.sidebarVisible != visible) {
      emit(state.copyWith(sidebarVisible: visible));
    }
  }

  void toggleInspector() => emit(state.copyWith(inspectorVisible: !state.inspectorVisible));

  void setInspectorVisible(bool visible) {
    if (state.inspectorVisible != visible) {
      emit(state.copyWith(inspectorVisible: visible));
    }
  }

  void toggleProblems() => emit(state.copyWith(problemsVisible: !state.problemsVisible));

  void setProblemsVisible(bool visible) {
    if (state.problemsVisible != visible) {
      emit(state.copyWith(problemsVisible: visible));
    }
  }

  void toggleFocus() => emit(state.copyWith(focused: !state.focused));

  void togglePane(String id) => emit(
    state.copyWith(
      pane: state.pane == id && !state.placing ? null : id,
      clearPane: state.pane == id && !state.placing,
      placing: false,
    ),
  );

  void closePane() {
    if (state.pane != null || state.placing) {
      emit(state.copyWith(clearPane: true, placing: false));
    }
  }

  void togglePlacing({required bool tablet}) {
    final nextPlacing = !state.placing || (tablet && state.pane != 'Properties');
    emit(
      state.copyWith(
        placing: nextPlacing,
        inspectorVisible: nextPlacing ? true : state.inspectorVisible,
        pane: tablet ? (nextPlacing ? 'Properties' : null) : state.pane,
        clearPane: tablet && !nextPlacing,
      ),
    );
  }

  void openInspector({required bool tablet}) => emit(
    state.copyWith(
      placing: false,
      focused: false,
      inspectorVisible: true,
      pane: tablet ? 'Properties' : null,
      clearPane: !tablet,
    ),
  );

  void openAgent({bool voice = false}) => emit(
    state.copyWith(
      agentOpened: true,
      agentDock: voice ? AgentDock.voice : AgentDock.compact,
      voiceLaunch: voice ? state.voiceLaunch + 1 : state.voiceLaunch,
    ),
  );

  void minimizeAgent() {
    if (state.agentDock != AgentDock.hidden) {
      emit(state.copyWith(agentDock: AgentDock.hidden));
    }
  }

  void toggleAgentExpanded() => emit(
    state.copyWith(
      agentDock: state.agentDock == AgentDock.expanded || state.agentDock == AgentDock.voice
          ? AgentDock.compact
          : AgentDock.expanded,
    ),
  );

  void showAgentConversation() {
    if (state.agentDock == AgentDock.voice) {
      emit(state.copyWith(agentDock: AgentDock.compact));
    }
  }

  void setLandscapeHud(bool show) {
    if (state.landscapeHud != show) {
      emit(state.copyWith(landscapeHud: show));
    }
  }

  void dismissOverlay() => emit(
    state.copyWith(focused: false, clearPane: true, placing: false, problemsVisible: false),
  );

  void reset() => emit(const WorkspaceLayoutState());
}
