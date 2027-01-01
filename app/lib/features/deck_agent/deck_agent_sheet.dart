// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../../agent_dictation.dart';
import '../../studio_theme.dart';
import 'deck_agent_executor.dart';
import 'deck_agent_models.dart';
import 'deck_agent_service.dart';

final List<DeckAgentMessage> _sessionMessages = [];
int _messageSeq = 0;

Future<void> showDeckAgentSheet(
  BuildContext context, {
  bool startDictation = false,
}) {
  final tokens = context.studio;
  final width = MediaQuery.sizeOf(context).width;

  if (width < 680) {
    return showModalBottomSheet<void>(
      context: context,
      isScrollControlled: true,
      useSafeArea: true,
      backgroundColor: tokens.surface1,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.vertical(top: Radius.circular(tokens.radiusSheet)),
      ),
      clipBehavior: Clip.antiAlias,
      builder: (sheetContext) {
        final screenHeight = MediaQuery.sizeOf(sheetContext).height;
        final bottomInset = MediaQuery.viewInsetsOf(sheetContext).bottom;
        final maxAvailable = (screenHeight - bottomInset - 24)
            .clamp(260.0, screenHeight)
            .toDouble();
        final targetHeight = (screenHeight * 0.82).clamp(260.0, maxAvailable).toDouble();
        return Padding(
          padding: EdgeInsets.only(bottom: bottomInset),
          child: SizedBox(
            height: targetHeight,
            child: _DeckAgentPanel(
              startDictation: startDictation,
              onClose: () => Navigator.of(sheetContext).pop(),
            ),
          ),
        );
      },
    );
  }

  return showDialog<void>(
    context: context,
    builder: (dialogContext) {
      final screenHeight = MediaQuery.sizeOf(dialogContext).height;
      final targetHeight = (screenHeight * 0.84).clamp(420.0, 640.0).toDouble();
      return Dialog(
        backgroundColor: tokens.surface1,
        shape: RoundedRectangleBorder(
          borderRadius: BorderRadius.circular(tokens.radiusLg),
          side: BorderSide(color: tokens.borderSubtle),
        ),
        clipBehavior: Clip.antiAlias,
        child: SizedBox(
          width: 560,
          height: targetHeight,
          child: _DeckAgentPanel(
            startDictation: startDictation,
            onClose: () => Navigator.of(dialogContext).pop(),
          ),
        ),
      );
    },
  );
}

class _DeckAgentPanel extends StatefulWidget {
  const _DeckAgentPanel({
    required this.startDictation,
    required this.onClose,
  });

  final bool startDictation;
  final VoidCallback onClose;

  @override
  State<_DeckAgentPanel> createState() => _DeckAgentPanelState();
}

class _DeckAgentPanelState extends State<_DeckAgentPanel> {
  final TextEditingController _inputController = TextEditingController();
  final ScrollController _scrollController = ScrollController();
  final FocusNode _inputFocus = FocusNode(debugLabel: 'deck_agent_input');
  final DeckAgentService _service = DeckAgentService();
  final DeckAgentExecutor _executor = DeckAgentExecutor();

  bool _planning = false;
  bool _executing = false;
  bool _cancelledPlanning = false;
  String? _planningStatus;

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (!mounted) return;
      _scrollToBottom(animate: false);
      if (widget.startDictation && supportsAgentDictation) {
        unawaited(_startDictation());
      }
    });
  }

  @override
  void dispose() {
    _service.cancel();
    _inputController.dispose();
    _scrollController.dispose();
    _inputFocus.dispose();
    super.dispose();
  }

  String _nextId() => 'deck-msg-${++_messageSeq}';

  String _buildContextSubtitle() {
    final deviceTitle = deckAgentRegistry.getActiveDeviceTitle?.call();
    final endpoint = deckAgentRegistry.getActiveEndpoint?.call();
    final commander = deckAgentRegistry.activeCommander;
    final activeDir = commander != null && !commander.isDisposed ? commander.mpc.dir : null;
    final workspace = deckAgentRegistry.getActiveWorkspace?.call() ?? 'devices';

    final deviceLabel = (deviceTitle != null && deviceTitle.trim().isNotEmpty)
        ? deviceTitle.trim()
        : endpoint;

    if (deviceLabel != null && activeDir != null && activeDir.isNotEmpty) {
      return '$deviceLabel · $activeDir';
    }
    if (deviceLabel != null) {
      return '$deviceLabel · ${_workspaceLabel(workspace)}';
    }
    return _workspaceLabel(workspace);
  }

  String _workspaceLabel(String workspace) => switch (workspace) {
    'devices' => 'Devices',
    'files' => 'Files',
    'remote' => 'Remote',
    'samples' => 'Samples & Projects',
    'skins' => 'Skins',
    _ => workspace,
  };

  List<String> _starterSuggestions() {
    final endpoint = deckAgentRegistry.getActiveEndpoint?.call();
    final devices = deckAgentRegistry.getDevices?.call() ?? const <DeckDeviceInfo>[];
    final connectedCount = devices.where((d) => d.connected).length;
    final commander = deckAgentRegistry.activeCommander;
    final hasSelection =
        commander != null && !commander.isDisposed && commander.mpc.selected.isNotEmpty;
    final workspace = deckAgentRegistry.getActiveWorkspace?.call() ?? 'devices';

    if (endpoint == null) {
      return const [
        'Open Files',
        'Switch to Skins',
        'Show connected devices',
      ];
    }

    return [
      'Search all WAV kicks',
      'Normalize selected WAVs to -1 dB & auto-detect BPM/Key',
      if (hasSelection) 'Create folder & organize selected' else 'Create a new Samples folder',
      if (connectedCount >= 2)
        'Copy selected to another MPC'
      else if (workspace != 'files')
        'Open Files'
      else
        'Find all .xpj projects',
      if (workspace != 'remote') 'Open Remote' else 'Open Files',
    ];
  }

  void _scrollToBottom({bool animate = true}) {
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (!mounted || !_scrollController.hasClients) return;
      final target = _scrollController.position.maxScrollExtent;
      if (animate) {
        unawaited(
          _scrollController.animateTo(
            target,
            duration: const Duration(milliseconds: 200),
            curve: Curves.easeOut,
          ),
        );
      } else {
        _scrollController.jumpTo(target);
      }
    });
  }

  Future<void> _startDictation() async {
    if (_planning || _executing || !supportsAgentDictation) return;
    final text = await showAgentDictation(context, onDevice: false);
    if (!mounted) return;
    final trimmed = text?.trim() ?? '';
    if (trimmed.isNotEmpty) {
      await _submitPrompt(trimmed);
    }
  }

  void _stopPlanning() {
    if (!_planning) return;
    _cancelledPlanning = true;
    _service.cancel();
    setState(() {
      _planning = false;
      _planningStatus = null;
    });
  }

  void _resetChat() {
    if (_planning) {
      _service.cancel();
    }
    setState(() {
      _sessionMessages.clear();
      _planning = false;
      _executing = false;
      _cancelledPlanning = false;
      _planningStatus = null;
    });
  }

  Future<void> _submitPrompt([String? explicitText]) async {
    final prompt = (explicitText ?? _inputController.text).trim();
    if (prompt.isEmpty || _planning || _executing) return;

    final historySnapshot = List<DeckAgentMessage>.of(_sessionMessages);
    _inputController.clear();
    _cancelledPlanning = false;

    setState(() {
      _sessionMessages.add(
        DeckAgentMessage(
          id: _nextId(),
          isUser: true,
          text: prompt,
        ),
      );
      _planning = true;
      _planningStatus = 'Reading workspace context…';
    });
    _scrollToBottom();

    try {
      final contextSnapshot = await deckAgentRegistry.captureContext();
      if (!mounted || _cancelledPlanning) return;

      final result = await _service.planRequest(
        userPrompt: prompt,
        context: contextSnapshot,
        history: historySnapshot,
        onStatus: (status) {
          if (!mounted || _cancelledPlanning) return;
          setState(() => _planningStatus = status);
        },
      );
      if (!mounted || _cancelledPlanning) return;

      final plan = result.plan;
      final assistantMessage = DeckAgentMessage(
        id: _nextId(),
        isUser: false,
        text: plan.reply,
        plan: plan,
        status: plan.isEmpty ? DeckPlanStatus.applied : DeckPlanStatus.pending,
        reconTrace: result.reconTrace,
      );

      setState(() {
        _planning = false;
        _planningStatus = null;
        _sessionMessages.add(assistantMessage);
      });
      _scrollToBottom();

      if (!plan.isEmpty && !plan.requiresConfirmation) {
        await _executeMessagePlan(assistantMessage);
      }
    } catch (error) {
      if (!mounted || _cancelledPlanning) return;
      setState(() {
        _planning = false;
        _planningStatus = null;
        _sessionMessages.add(
          DeckAgentMessage(
            id: _nextId(),
            isUser: false,
            text: _formatError(error),
            status: DeckPlanStatus.failed,
          ),
        );
      });
      _scrollToBottom();
    }
  }

  Future<void> _executeMessagePlan(DeckAgentMessage message) async {
    final plan = message.plan;
    if (plan == null || plan.isEmpty || _executing || _planning) return;

    setState(() {
      _executing = true;
      message.status = DeckPlanStatus.running;
      message.statusDetail = 'Executing…';
    });
    _scrollToBottom();

    try {
      final outcomes = await _executor.executePlan(
        plan,
        onStatus: (status) {
          if (!mounted) return;
          setState(() => message.statusDetail = status);
        },
      );
      if (!mounted) return;
      setState(() {
        _executing = false;
        message.status = DeckPlanStatus.applied;
        message.statusDetail = outcomes.isNotEmpty ? outcomes.join(' · ') : null;
      });
    } catch (error) {
      if (!mounted) return;
      setState(() {
        _executing = false;
        message.status = DeckPlanStatus.failed;
        message.statusDetail = _formatError(error);
      });
    }
    _scrollToBottom();
  }

  void _cancelMessagePlan(DeckAgentMessage message) {
    if (_executing) return;
    setState(() {
      message.status = DeckPlanStatus.cancelled;
      message.statusDetail = null;
    });
  }

  String _formatError(Object error) {
    var raw = error.toString().trim();
    for (final prefix in const ['BridgeException: ', 'CoreError: ', 'Exception: ']) {
      if (raw.startsWith(prefix)) {
        raw = raw.substring(prefix.length).trim();
      }
    }
    return raw.isEmpty ? 'Something went wrong.' : raw;
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final busy = _planning || _executing;

    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        _buildHeader(tokens),
        Divider(height: 1, thickness: 1, color: tokens.borderSubtle),
        Expanded(
          child: _sessionMessages.isEmpty && !_planning
              ? _buildEmptyState(tokens)
              : ListView.builder(
                  controller: _scrollController,
                  padding: EdgeInsets.all(tokens.spaceMd),
                  itemCount: _sessionMessages.length + (_planning ? 1 : 0),
                  itemBuilder: (context, index) {
                    if (index == _sessionMessages.length) {
                      return _buildThinkingBubble(tokens);
                    }
                    final message = _sessionMessages[index];
                    return Padding(
                      padding: EdgeInsets.only(bottom: tokens.spaceMd),
                      child: message.isUser
                          ? _buildUserBubble(tokens, message)
                          : _buildAssistantBubble(tokens, message, busy: busy),
                    );
                  },
                ),
        ),
        Divider(height: 1, thickness: 1, color: tokens.borderSubtle),
        _buildInputBar(tokens),
      ],
    );
  }

  Widget _buildHeader(StudioTokens tokens) {
    final subtitle = _buildContextSubtitle();
    return Padding(
      padding: EdgeInsets.fromLTRB(tokens.spaceLg, tokens.spaceMd, tokens.spaceSm, tokens.spaceMd),
      child: Row(
        children: [
          Container(
            width: 32,
            height: 32,
            decoration: BoxDecoration(
              color: tokens.accent.withValues(alpha: 0.14),
              borderRadius: BorderRadius.circular(tokens.radiusSm),
              border: Border.all(color: tokens.accent.withValues(alpha: 0.3)),
            ),
            child: Icon(Icons.auto_awesome, size: 18, color: tokens.accent),
          ),
          SizedBox(width: tokens.spaceSm),
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              mainAxisSize: MainAxisSize.min,
              children: [
                Text('Deck Agent', style: tokens.title),
                Text(
                  subtitle,
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  style: tokens.caption,
                ),
              ],
            ),
          ),
          IconButton(
            tooltip: 'New chat',
            onPressed: _sessionMessages.isEmpty && !_planning ? null : _resetChat,
            icon: const Icon(Icons.add_comment_outlined, size: 19),
          ),
          IconButton(
            tooltip: 'Close',
            onPressed: widget.onClose,
            icon: const Icon(Icons.close, size: 20),
          ),
        ],
      ),
    );
  }

  Widget _buildEmptyState(StudioTokens tokens) {
    final suggestions = _starterSuggestions();
    return Center(
      child: SingleChildScrollView(
        padding: EdgeInsets.all(tokens.spaceXl),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            Container(
              width: 48,
              height: 48,
              decoration: BoxDecoration(
                color: tokens.accent.withValues(alpha: 0.12),
                borderRadius: BorderRadius.circular(tokens.radiusLg),
                border: Border.all(color: tokens.accent.withValues(alpha: 0.28)),
              ),
              child: Icon(Icons.auto_awesome, size: 24, color: tokens.accent),
            ),
            SizedBox(height: tokens.spaceMd),
            Text(
              'Search, organize, preview, and transfer MPC files by text or voice.',
              textAlign: TextAlign.center,
              style: tokens.body.copyWith(color: tokens.textSecondary),
            ),
            SizedBox(height: tokens.spaceLg),
            Wrap(
              spacing: tokens.spaceSm,
              runSpacing: tokens.spaceSm,
              alignment: WrapAlignment.center,
              children: [
                for (final suggestion in suggestions)
                  ActionChip(
                    avatar: Icon(Icons.bolt, size: 15, color: tokens.accent),
                    label: Text(suggestion, style: tokens.body),
                    backgroundColor: tokens.surface2,
                    side: BorderSide(color: tokens.borderSubtle),
                    onPressed: () => unawaited(_submitPrompt(suggestion)),
                  ),
              ],
            ),
          ],
        ),
      ),
    );
  }

  Widget _buildThinkingBubble(StudioTokens tokens) => Align(
    alignment: Alignment.centerLeft,
    child: Container(
      padding: EdgeInsets.symmetric(horizontal: tokens.spaceMd, vertical: tokens.spaceSm),
      decoration: BoxDecoration(
        color: tokens.surface2,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: tokens.borderSubtle),
      ),
      child: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          SizedBox(
            width: 14,
            height: 14,
            child: CircularProgressIndicator(strokeWidth: 2, color: tokens.accent),
          ),
          SizedBox(width: tokens.spaceSm),
          Flexible(
            child: Text(
              _planningStatus ?? 'Thinking…',
              style: tokens.caption.copyWith(color: tokens.textSecondary),
            ),
          ),
        ],
      ),
    ),
  );

  Widget _buildUserBubble(StudioTokens tokens, DeckAgentMessage message) => Align(
    alignment: Alignment.centerRight,
    child: ConstrainedBox(
      constraints: const BoxConstraints(maxWidth: 420),
      child: Container(
        padding: EdgeInsets.symmetric(horizontal: tokens.spaceMd, vertical: tokens.spaceSm),
        decoration: BoxDecoration(
          color: tokens.accent.withValues(alpha: tokens.dark ? 0.22 : 0.14),
          borderRadius: BorderRadius.circular(tokens.radiusMd),
          border: Border.all(color: tokens.accent.withValues(alpha: 0.35)),
        ),
        child: SelectableText(message.text, style: tokens.body),
      ),
    ),
  );

  Widget _buildAssistantBubble(
    StudioTokens tokens,
    DeckAgentMessage message, {
    required bool busy,
  }) {
    final plan = message.plan;
    final hasPlan = plan != null && !plan.isEmpty;
    final hasWarnings = plan != null && plan.warnings.isNotEmpty;
    final isPlanlessError = !hasPlan && message.status == DeckPlanStatus.failed;

    return Align(
      alignment: Alignment.centerLeft,
      child: ConstrainedBox(
        constraints: const BoxConstraints(maxWidth: 480),
        child: Container(
          padding: EdgeInsets.all(tokens.spaceMd),
          decoration: BoxDecoration(
            color: tokens.surface2,
            borderRadius: BorderRadius.circular(tokens.radiusMd),
            border: Border.all(
              color: isPlanlessError ? tokens.danger.withValues(alpha: 0.5) : tokens.borderSubtle,
            ),
          ),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            mainAxisSize: MainAxisSize.min,
            children: [
              if (message.reconTrace.isNotEmpty) ...[
                _buildReconTraceChip(tokens, message.reconTrace),
                SizedBox(height: tokens.spaceSm),
              ],
              SelectableText(
                message.text,
                style: isPlanlessError ? tokens.body.copyWith(color: tokens.danger) : tokens.body,
              ),
              if (hasWarnings) ...[
                SizedBox(height: tokens.spaceSm),
                _buildWarningsBanner(tokens, plan),
              ],
              if (hasPlan) ...[
                SizedBox(height: tokens.spaceMd),
                _buildPlanCard(tokens, message, plan, busy: busy),
              ],
            ],
          ),
        ),
      ),
    );
  }

  Widget _buildReconTraceChip(StudioTokens tokens, List<String> trace) {
    final label = trace.length == 1
        ? trace.first
        : 'Inspected ${trace.length} locations';
    return Tooltip(
      message: trace.join('\n'),
      child: Container(
        padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 4),
        decoration: BoxDecoration(
          color: tokens.surface3,
          borderRadius: BorderRadius.circular(tokens.radiusPill),
          border: Border.all(color: tokens.borderSubtle),
        ),
        child: Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            Icon(Icons.travel_explore, size: 13, color: tokens.textMuted),
            const SizedBox(width: 5),
            Flexible(
              child: Text(
                label,
                maxLines: 1,
                overflow: TextOverflow.ellipsis,
                style: tokens.caption.copyWith(color: tokens.textMuted),
              ),
            ),
          ],
        ),
      ),
    );
  }

  Widget _buildWarningsBanner(StudioTokens tokens, DeckAgentPlan plan) {
    final color = plan.hasDestructive ? tokens.danger : tokens.warning;
    return Container(
      width: double.infinity,
      padding: EdgeInsets.all(tokens.spaceSm),
      decoration: BoxDecoration(
        color: color.withValues(alpha: tokens.dark ? 0.14 : 0.1),
        borderRadius: BorderRadius.circular(tokens.radiusSm),
        border: Border.all(color: color.withValues(alpha: 0.4)),
      ),
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Icon(Icons.warning_amber_rounded, size: 16, color: color),
          SizedBox(width: tokens.spaceSm),
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                for (final warning in plan.warnings)
                  Text(warning, style: tokens.caption.copyWith(color: color)),
              ],
            ),
          ),
        ],
      ),
    );
  }

  Widget _buildPlanCard(
    StudioTokens tokens,
    DeckAgentMessage message,
    DeckAgentPlan plan, {
    required bool busy,
  }) => Container(
    width: double.infinity,
    padding: EdgeInsets.all(tokens.spaceSm),
    decoration: BoxDecoration(
      color: tokens.surface1,
      borderRadius: BorderRadius.circular(tokens.radiusSm),
      border: Border.all(color: tokens.borderSubtle),
    ),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        for (var i = 0; i < plan.steps.length; i++) ...[
          if (i > 0) Divider(height: tokens.spaceMd, thickness: 1, color: tokens.borderSubtle),
          _buildStepRow(tokens, plan.steps[i]),
        ],
        SizedBox(height: tokens.spaceSm),
        Divider(height: 1, thickness: 1, color: tokens.borderSubtle),
        SizedBox(height: tokens.spaceSm),
        _buildPlanActionRow(tokens, message, plan, busy: busy),
      ],
    ),
  );

  Widget _buildStepRow(StudioTokens tokens, DeckActionStep step) {
    final pathPreview = _stepPathPreview(step);
    final iconColor = step.kind.isDestructive ? tokens.danger : tokens.accent;

    return Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Padding(
          padding: const EdgeInsets.only(top: 2),
          child: Icon(_iconForAction(step.kind), size: 16, color: iconColor),
        ),
        SizedBox(width: tokens.spaceSm),
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              RichText(
                text: TextSpan(
                  style: tokens.body,
                  children: [
                    TextSpan(
                      text: '${step.kind.label}: ',
                      style: tokens.bodyStrong.copyWith(fontSize: 12.5),
                    ),
                    TextSpan(text: step.summary),
                  ],
                ),
              ),
              if (pathPreview != null) ...[
                const SizedBox(height: 2),
                Text(
                  pathPreview,
                  maxLines: 2,
                  overflow: TextOverflow.ellipsis,
                  style: tokens.mono.copyWith(fontSize: 10.5, color: tokens.textMuted),
                ),
              ],
            ],
          ),
        ),
      ],
    );
  }

  String? _stepPathPreview(DeckActionStep step) {
    final parts = <String>[];
    if (step.sourcePaths.isNotEmpty) {
      final first = step.sourcePaths.first;
      final extra = step.sourcePaths.length > 1 ? ' (+${step.sourcePaths.length - 1} more)' : '';
      parts.add('$first$extra');
    }
    if (step.destinationDir != null) {
      final targetPrefix = step.targetEndpoint != null ? '${step.targetEndpoint}:' : '';
      if (parts.isNotEmpty) {
        parts.add('→ $targetPrefix${step.destinationDir}');
      } else {
        parts.add('$targetPrefix${step.destinationDir}');
      }
    }
    if (step.newName != null) {
      parts.add('name: ${step.newName}');
    }
    if (step.query != null || step.extension != null) {
      final q = [
        if (step.query != null) '"${step.query}"',
        if (step.extension != null) '.${step.extension}',
      ].join(' ');
      if (q.isNotEmpty) parts.add('filter: $q');
    }
    if (step.workspace != null) {
      parts.add('workspace: ${step.workspace}');
    }
    if (step.normalizeDb != null) {
      parts.add('norm: ${step.normalizeDb!.toStringAsFixed(1)} dB');
    }
    if (step.bpm != null) {
      parts.add('${step.bpm!.toStringAsFixed(1)} BPM');
    } else if (step.autoDetectBpm) {
      parts.add('auto BPM');
    }
    if (step.rootNote != null) {
      parts.add('key: ${step.rootNote}');
    } else if (step.autoDetectKey) {
      parts.add('auto key');
    }
    if (step.reverse) {
      parts.add('reverse');
    }
    if (step.stems.isNotEmpty) {
      parts.add('stems: ${step.stems.join(', ')}');
    }
    return parts.isEmpty ? null : parts.join(' ');
  }

  Widget _buildPlanActionRow(
    StudioTokens tokens,
    DeckAgentMessage message,
    DeckAgentPlan plan, {
    required bool busy,
  }) {
    switch (message.status) {
      case DeckPlanStatus.pending:
        if (!plan.requiresConfirmation) {
          return Row(
            children: [
              SizedBox(
                width: 14,
                height: 14,
                child: CircularProgressIndicator(strokeWidth: 2, color: tokens.accent),
              ),
              SizedBox(width: tokens.spaceSm),
              Text('Preparing…', style: tokens.caption),
            ],
          );
        }
        return Row(
          mainAxisAlignment: MainAxisAlignment.end,
          children: [
            TextButton(
              onPressed: busy ? null : () => _cancelMessagePlan(message),
              child: const Text('Cancel'),
            ),
            SizedBox(width: tokens.spaceSm),
            FilledButton(
              style: plan.hasDestructive
                  ? FilledButton.styleFrom(
                      backgroundColor: tokens.danger,
                      foregroundColor: Colors.white,
                    )
                  : null,
              onPressed: busy ? null : () => unawaited(_executeMessagePlan(message)),
              child: const Text('Approve & Run'),
            ),
          ],
        );

      case DeckPlanStatus.running:
        return Row(
          children: [
            SizedBox(
              width: 14,
              height: 14,
              child: CircularProgressIndicator(strokeWidth: 2, color: tokens.accent),
            ),
            SizedBox(width: tokens.spaceSm),
            Expanded(
              child: Text(
                message.statusDetail ?? 'Executing…',
                maxLines: 2,
                overflow: TextOverflow.ellipsis,
                style: tokens.caption,
              ),
            ),
          ],
        );

      case DeckPlanStatus.applied:
        return Row(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Icon(Icons.check_circle_outline, size: 16, color: tokens.success),
            SizedBox(width: tokens.spaceSm),
            Expanded(
              child: Text(
                message.statusDetail != null && message.statusDetail!.isNotEmpty
                    ? 'Done · ${message.statusDetail}'
                    : 'Done',
                style: tokens.caption.copyWith(color: tokens.success),
              ),
            ),
          ],
        );

      case DeckPlanStatus.cancelled:
        return Text(
          'Cancelled',
          style: tokens.caption.copyWith(color: tokens.textMuted),
        );

      case DeckPlanStatus.failed:
        return Row(
          crossAxisAlignment: CrossAxisAlignment.center,
          children: [
            Icon(Icons.error_outline, size: 16, color: tokens.danger),
            SizedBox(width: tokens.spaceSm),
            Expanded(
              child: Text(
                message.statusDetail ?? 'Execution failed.',
                style: tokens.caption.copyWith(color: tokens.danger),
              ),
            ),
            SizedBox(width: tokens.spaceSm),
            TextButton(
              onPressed: busy ? null : () => unawaited(_executeMessagePlan(message)),
              child: const Text('Retry'),
            ),
          ],
        );
    }
  }

  Widget _buildInputBar(StudioTokens tokens) {
    final disabled = _executing;
    return Padding(
      padding: EdgeInsets.fromLTRB(tokens.spaceMd, tokens.spaceSm, tokens.spaceSm, tokens.spaceMd),
      child: Row(
        children: [
          Expanded(
            child: TextField(
              controller: _inputController,
              focusNode: _inputFocus,
              enabled: !disabled,
              textInputAction: TextInputAction.send,
              minLines: 1,
              maxLines: 3,
              decoration: InputDecoration(
                hintText: 'Ask or command TUISkinDeck…',
                isDense: true,
                filled: true,
                fillColor: tokens.surface2,
                contentPadding: const EdgeInsets.symmetric(horizontal: 12, vertical: 10),
                border: OutlineInputBorder(
                  borderRadius: BorderRadius.circular(tokens.radiusMd),
                  borderSide: BorderSide(color: tokens.borderSubtle),
                ),
                enabledBorder: OutlineInputBorder(
                  borderRadius: BorderRadius.circular(tokens.radiusMd),
                  borderSide: BorderSide(color: tokens.borderSubtle),
                ),
              ),
              onSubmitted: (_) => unawaited(_submitPrompt()),
            ),
          ),
          if (supportsAgentDictation) ...[
            const SizedBox(width: 4),
            IconButton(
              tooltip: 'Dictate command',
              onPressed: (_planning || _executing) ? null : () => unawaited(_startDictation()),
              icon: const Icon(Icons.mic_none, size: 20),
            ),
          ],
          const SizedBox(width: 2),
          if (_planning)
            IconButton(
              tooltip: 'Stop',
              onPressed: _stopPlanning,
              icon: Icon(Icons.stop_circle_outlined, size: 22, color: tokens.danger),
            )
          else
            IconButton(
              tooltip: 'Send',
              onPressed: disabled ? null : () => unawaited(_submitPrompt()),
              icon: Icon(Icons.send_rounded, size: 20, color: tokens.accent),
            ),
        ],
      ),
    );
  }

  IconData _iconForAction(DeckActionKind kind) => switch (kind) {
    DeckActionKind.openFolder => Icons.folder_open_outlined,
    DeckActionKind.searchFiles => Icons.search,
    DeckActionKind.playPreview => Icons.play_arrow_rounded,
    DeckActionKind.switchWorkspace => Icons.tab_outlined,
    DeckActionKind.switchDevice => Icons.speaker_group_outlined,
    DeckActionKind.refresh => Icons.refresh,
    DeckActionKind.createFolder => Icons.create_new_folder_outlined,
    DeckActionKind.moveFiles => Icons.drive_file_move_outlined,
    DeckActionKind.copyFiles => Icons.file_copy_outlined,
    DeckActionKind.renameFile => Icons.drive_file_rename_outline,
    DeckActionKind.deleteFiles => Icons.delete_outline,
    DeckActionKind.uploadToMpc => Icons.upload_outlined,
    DeckActionKind.downloadToLocal => Icons.download_outlined,
    DeckActionKind.transferBetweenDevices => Icons.swap_horiz,
    DeckActionKind.processWav => Icons.tune,
    DeckActionKind.separateStems => Icons.graphic_eq,
  };
}
