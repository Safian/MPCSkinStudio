// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:math' as math;

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../agent_dictation.dart';
import '../ai_assistant.dart';
import '../ai_connection.dart';
import '../document.dart';
import '../platform/platform_info.dart';
import '../state/document_providers.dart';
import '../state/workspace_layout_cubit.dart';

class WorkspaceAgentDock extends ConsumerWidget {
  const WorkspaceAgentDock({
    super.key,
    required this.viewport,
    required this.contentBuilder,
    required this.onOpenAgent,
    required this.onMinimizeAgent,
  });

  final BoxConstraints viewport;
  /// Builds the editor beside the assistant; [agentVisible] says that the assistant is open.
  final Widget Function(BoxConstraints content, bool agentVisible) contentBuilder;
  final void Function({bool voice}) onOpenAgent;
  final VoidCallback onMinimizeAgent;

  @override
  Widget build(BuildContext context, WidgetRef ref) {
    final doc = ref.read(documentProvider);
    final screen = ref.watch(documentScreenProvider);
    final busy = ref.watch(documentBusyProvider);
    final activeProject = ref.watch(documentActiveProjectProvider);
    final status = ref.watch(documentStatusProvider);
    final previewMode = ref.watch(documentPreviewModeProvider);
    ref.watch(documentProvider.select((d) => d.chat));
    final layoutCubit = context.read<WorkspaceLayoutCubit>();
    final layout = context.watch<WorkspaceLayoutCubit>().state;

    return ListenableBuilder(
      listenable: aiAgentConnections,
      builder: (context, _) {
        final provider = aiConnection.value;
        final useApple = appleAgentSelected.value;
        final enabled = (provider != null || useApple) && screen != null;
        final available =
            enabled && !layout.focused && !previewMode.live && !layout.problemsVisible;
        final visible = available && layout.agentDock != AgentDock.hidden;
        final keyboard = MediaQuery.viewInsetsOf(context).bottom;
        final phoneViewport = viewport.maxHeight + keyboard < 530 || viewport.maxWidth < 670;
        final side =
            viewport.maxWidth >= 1000 ||
            (viewport.maxWidth >= 620 && viewport.maxWidth > (viewport.maxHeight + keyboard) * 1.15);
        final expanded = layout.agentDock == AgentDock.expanded;
        final voiceOnly = layout.agentDock == AgentDock.voice;
        final extent = side
            ? math.min(viewport.maxWidth * (expanded ? .51 : .42), expanded ? 560.0 : 360.0)
            : voiceOnly
            ? math.min(viewport.maxHeight * .42, 154.0)
            : expanded
            ? math.min(viewport.maxHeight * .63, 560.0)
            : math.min(viewport.maxHeight * .49, 252.0);
        const duration = Duration(milliseconds: 185);
        const curve = Curves.easeOutCubic;
        final inset = visible ? extent : 0.0;
        final showNotice =
            status.error != null ||
            status.notice != null ||
            (activeProject != null && status.needsSave && !busy);
        // The phone editor has the assistant in its bottom bar.
        final agentButtons = available && !visible && !phoneViewport
            ? Material(
                color: Theme.of(context).colorScheme.surface,
                shape: RoundedRectangleBorder(
                  borderRadius: BorderRadius.circular(9),
                  side: BorderSide(color: Theme.of(context).colorScheme.outlineVariant),
                ),
                child: Row(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    if (supportsAgentDictation)
                      IconButton(
                        onPressed: busy ? null : () => onOpenAgent(voice: true),
                        tooltip: 'Dictate to Agent',
                        icon: const Icon(Icons.mic_outlined, size: 20),
                      ),
                    IconButton(
                      onPressed: busy ? null : () => onOpenAgent(),
                      tooltip: 'AI Agent',
                      icon: const Icon(Icons.auto_awesome_outlined, size: 20),
                    ),
                  ],
                ),
              )
            : null;
        return Stack(
          fit: StackFit.expand,
          children: [
            AnimatedPadding(
              duration: duration,
              curve: curve,
              padding: EdgeInsets.only(right: side ? inset : 0, bottom: side ? 0 : inset),
              child: LayoutBuilder(
                builder: (_, content) => contentBuilder(content, visible),
              ),
            ),
            if (layout.agentOpened && enabled)
              AnimatedPositioned(
                duration: duration,
                curve: curve,
                top: side ? 0 : null,
                left: side ? null : 0,
                right: side && !visible ? -extent : 0,
                bottom: !side && !visible ? -extent : 0,
                width: side ? extent : null,
                height: side ? null : extent,
                child: Offstage(
                  offstage: !visible,
                  child: TickerMode(
                    enabled: visible,
                    child: Material(
                      elevation: 3,
                      color: Theme.of(context).colorScheme.surface,
                      shape: RoundedRectangleBorder(
                        borderRadius: side
                            ? const BorderRadius.horizontal(left: Radius.circular(12))
                            : const BorderRadius.vertical(top: Radius.circular(12)),
                      ),
                      clipBehavior: Clip.antiAlias,
                      child: AiAssistant(
                        key: ValueKey((provider, useApple, doc.chat)),
                        document: doc,
                        advisoryOnly: !isDesktop,
                        connectedProvider: provider,
                        currentScreenHelp: true,
                        useAppleModel: useApple,
                        docked: true,
                        visible: visible,
                        voiceOnly: voiceOnly,
                        expanded: expanded,
                        openVoice: layout.voiceLaunch,
                        onMinimize: onMinimizeAgent,
                        onResize: layoutCubit.toggleAgentExpanded,
                        onShowConversation: layoutCubit.showAgentConversation,
                      ),
                    ),
                  ),
                ),
              ),
            if (agentButtons != null)
              Positioned(right: 16, bottom: showNotice ? 78 : 16, child: agentButtons),
          ],
        );
      },
    );
  }
}
