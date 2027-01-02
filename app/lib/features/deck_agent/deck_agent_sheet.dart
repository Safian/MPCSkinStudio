// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../../agent_dictation.dart';
import '../../studio_theme.dart';
import 'deck_agent_executor.dart';
import 'deck_agent_models.dart';
import 'deck_agent_service.dart';

final List<DeckAgentMessage> _sessionMessages = [];
int _messageSeq = 0;

/// A plan keeps running when the panel closes, so a panel opened later listens for its changes.
final ValueNotifier<int> _sessionRevision = ValueNotifier(0);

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
  int _generation = 0;
  String? _planningStatus;

  bool get _executing =>
      _sessionMessages.any((message) => message.status == DeckPlanStatus.running);

  void _sessionChanged() => setState(() {});

  @override
  void initState() {
    super.initState();
    _sessionRevision.addListener(_sessionChanged);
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
    _sessionRevision.removeListener(_sessionChanged);
    _service.cancel();
    _inputController.dispose();
    _scrollController.dispose();
    _inputFocus.dispose();
    super.dispose();
  }

  String _nextId() => 'deck-msg-${++_messageSeq}';

  String _buildContextSubtitle() {
    final rawTitle = deckAgentRegistry.getActiveDeviceTitle?.call()?.trim();
    final endpoint = deckAgentRegistry.getActiveEndpoint?.call();
    final commander = deckAgentRegistry.activeCommander;
    final activeDir = commander != null && !commander.isDisposed ? commander.mpc.dir : null;
    final workspace = deckAgentRegistry.getActiveWorkspace?.call() ?? 'devices';

    String? deviceLabel = (rawTitle != null && rawTitle.isNotEmpty) ? rawTitle : null;
    if (deviceLabel == null && endpoint != null) {
      final devices = deckAgentRegistry.getDevices?.call() ?? const <DeckDeviceInfo>[];
      final match = devices
          .where((d) => d.endpoint.toLowerCase() == endpoint.toLowerCase())
          .firstOrNull;
      final matchedTitle = match?.title.trim();
      deviceLabel = (matchedTitle != null && matchedTitle.isNotEmpty) ? matchedTitle : 'MPC';
    }

    if (deviceLabel != null && activeDir != null && activeDir.isNotEmpty) {
      final folderLabel = _friendlyFolderName(activeDir);
      return '$deviceLabel · $folderLabel';
    }
    if (deviceLabel != null) {
      return '$deviceLabel · ${_workspaceLabel(workspace)}';
    }
    return _workspaceLabel(workspace);
  }

  String _friendlyFolderName(String dir) {
    final trimmed = _trimTrailingSlash(dir);
    final commander = deckAgentRegistry.activeCommander;
    if (commander != null && !commander.isDisposed) {
      for (final drive in commander.drives) {
        if (_trimTrailingSlash(drive.path) == trimmed) {
          return drive.label;
        }
      }
    }
    final driveMatch = _matchDrivePrefix(trimmed);
    if (driveMatch != null && driveMatch.relative.isEmpty) {
      return driveMatch.label;
    }
    final base = p.posix.basename(trimmed);
    return base.isEmpty ? 'Files' : base;
  }

  String _trimTrailingSlash(String path) {
    var result = path.trim();
    while (result.length > 1 && result.endsWith('/')) {
      result = result.substring(0, result.length - 1);
    }
    return result;
  }

  ({String label, String relative})? _matchDrivePrefix(String trimmedPath) {
    final commander = deckAgentRegistry.activeCommander;
    if (commander != null && !commander.isDisposed && commander.drives.isNotEmpty) {
      final sorted = List.of(commander.drives)
        ..sort((a, b) => b.path.length.compareTo(a.path.length));
      for (final drive in sorted) {
        final root = _trimTrailingSlash(drive.path);
        if (trimmedPath == root) {
          return (label: drive.label, relative: '');
        }
        if (trimmedPath.startsWith('$root/')) {
          return (label: drive.label, relative: trimmedPath.substring(root.length + 1));
        }
      }
    }

    const knownRoots = <(String, String)>[
      ('/media/az01-internal-sd', 'SD Card'),
      ('/media/az01-internal', 'Internal'),
      ('/media/az01-sata', 'SSD'),
      ('/sdcard', 'SD Card'),
    ];
    for (final (root, label) in knownRoots) {
      if (trimmedPath == root) {
        return (label: label, relative: '');
      }
      if (trimmedPath.startsWith('$root/')) {
        return (label: label, relative: trimmedPath.substring(root.length + 1));
      }
    }
    if (trimmedPath.startsWith('/media/az01-usb')) {
      final rest = trimmedPath.substring('/media/'.length);
      final slash = rest.indexOf('/');
      if (slash < 0) {
        return (label: 'USB', relative: '');
      }
      return (label: 'USB', relative: rest.substring(slash + 1));
    }
    return null;
  }

  String _friendlyPath(String path, {bool isDirectory = false}) {
    final trimmed = _trimTrailingSlash(path);
    if (trimmed.isEmpty) return path;
    if (!isDirectory) {
      final base = p.posix.basename(trimmed);
      return base.isEmpty ? trimmed : base;
    }

    final driveMatch = _matchDrivePrefix(trimmed);
    if (driveMatch != null) {
      if (driveMatch.relative.isEmpty) return driveMatch.label;
      var segments = driveMatch.relative.split('/').where((s) => s.isNotEmpty).toList();
      if (segments.length > 1 && segments.first.toLowerCase() == 'mpc documents') {
        segments = segments.sublist(1);
      }
      if (segments.length > 2) {
        segments = segments.sublist(segments.length - 2);
      }
      return '${driveMatch.label} › ${segments.join(' › ')}';
    }

    final base = p.posix.basename(trimmed);
    return base.isEmpty ? 'Folder' : base;
  }

  String _friendlyDeviceName(String? endpoint) {
    if (endpoint == null || endpoint.trim().isEmpty) return 'Other MPC';
    final devices = deckAgentRegistry.getDevices?.call() ?? const <DeckDeviceInfo>[];
    final match = devices
        .where((d) => d.endpoint.toLowerCase() == endpoint.trim().toLowerCase())
        .firstOrNull;
    final title = match?.title.trim();
    return (title != null && title.isNotEmpty) ? title : 'Other MPC';
  }

  String _friendlyLiveStatus(String status) {
    final lower = status.toLowerCase();
    if (status.contains('/') || lower.contains('recon') || lower.contains('inspect')) {
      return 'Checking your files…';
    }
    return status;
  }

  String _workspaceLabel(String workspace) => switch (workspace) {
    'devices' => 'Devices',
    'files' => 'Files',
    'screen' || 'remote' => 'Screen',
    'samples' => 'Samples',
    'skins' => 'Skins',
    _ => workspace,
  };

  List<({String label, IconData icon})> _starterSuggestions() => const [
    (label: 'Normalize selected samples', icon: Icons.tune),
    (label: 'Separate stems from a track', icon: Icons.graphic_eq),
    (label: 'Move files to another MPC', icon: Icons.swap_horiz),
    (label: 'Find all kick samples', icon: Icons.search),
  ];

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
    _generation++;
    _service.cancel();
    setState(() {
      _planning = false;
      _planningStatus = null;
    });
  }

  void _resetChat() {
    if (_executing) return;
    if (_planning) {
      _generation++;
      _service.cancel();
    }
    setState(() {
      _sessionMessages.clear();
      _planning = false;
      _planningStatus = null;
    });
  }

  Future<void> _submitPrompt([String? explicitText]) async {
    final prompt = (explicitText ?? _inputController.text).trim();
    if (prompt.isEmpty || _planning || _executing) return;

    final historySnapshot = List<DeckAgentMessage>.of(_sessionMessages);
    _inputController.clear();
    final generation = ++_generation;
    bool stale() => !mounted || generation != _generation;

    setState(() {
      _sessionMessages.add(
        DeckAgentMessage(
          id: _nextId(),
          isUser: true,
          text: prompt,
        ),
      );
      _planning = true;
      _planningStatus = 'Checking your files…';
    });
    _scrollToBottom();

    try {
      final contextSnapshot = await deckAgentRegistry.captureContext();
      if (stale()) return;

      final result = await _service.planRequest(
        userPrompt: prompt,
        context: contextSnapshot,
        history: historySnapshot,
        onStatus: (status) {
          if (stale()) return;
          setState(() => _planningStatus = _friendlyLiveStatus(status));
        },
      );
      if (stale()) return;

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
      if (stale()) return;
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
      message.status = DeckPlanStatus.running;
      message.statusDetail = 'Working…';
    });
    _sessionRevision.value++;
    _scrollToBottom();

    // The message is updated even when this panel has closed meanwhile.
    try {
      final outcomes = await _executor.executePlan(
        plan,
        startAt: message.completedSteps,
        onStepDone: (completed) => message.completedSteps = completed,
        onStatus: (status) {
          message.statusDetail = status;
          _sessionRevision.value++;
        },
      );
      message.status = DeckPlanStatus.applied;
      message.statusDetail = outcomes.isNotEmpty ? outcomes.join(' · ') : null;
    } catch (error) {
      message.status = DeckPlanStatus.failed;
      message.statusDetail = message.completedSteps == 0
          ? _formatError(error)
          : '${message.completedSteps} of ${plan.steps.length} steps done. ${_formatError(error)}';
    }
    _sessionRevision.value++;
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
                Text('Assistant', style: tokens.title),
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
            onPressed: (_sessionMessages.isEmpty && !_planning) || _executing
                ? null
                : _resetChat,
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
              'Ask by voice or text to organize samples, split stems, or move files between MPCs.',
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
                    avatar: Icon(suggestion.icon, size: 15, color: tokens.accent),
                    label: Text(suggestion.label, style: tokens.body),
                    backgroundColor: tokens.surface2,
                    side: BorderSide(color: tokens.borderSubtle),
                    onPressed: () => unawaited(_submitPrompt(suggestion.label)),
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
    final detailPreview = _stepDetailPreview(step);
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
              if (step.sourcePaths.isNotEmpty) ...[
                const SizedBox(height: 6),
                Wrap(
                  spacing: 4,
                  runSpacing: 4,
                  children: [
                    for (final path in step.sourcePaths.take(4))
                      _buildFileChip(tokens, _friendlyPath(path)),
                    if (step.sourcePaths.length > 4)
                      _buildFileChip(
                        tokens,
                        '+${step.sourcePaths.length - 4} more',
                        muted: true,
                      ),
                  ],
                ),
              ],
              if (detailPreview != null) ...[
                const SizedBox(height: 4),
                Text(
                  detailPreview,
                  maxLines: 2,
                  overflow: TextOverflow.ellipsis,
                  style: tokens.caption.copyWith(color: tokens.textSecondary),
                ),
              ],
            ],
          ),
        ),
      ],
    );
  }

  Widget _buildFileChip(StudioTokens tokens, String label, {bool muted = false}) => Container(
    padding: const EdgeInsets.symmetric(horizontal: 7, vertical: 2),
    decoration: BoxDecoration(
      color: muted ? tokens.surface3 : tokens.surface2,
      borderRadius: BorderRadius.circular(tokens.radiusPill),
      border: Border.all(color: tokens.borderSubtle),
    ),
    child: Text(
      label,
      maxLines: 1,
      overflow: TextOverflow.ellipsis,
      style: tokens.caption.copyWith(
        fontSize: 11,
        color: muted ? tokens.textMuted : tokens.textPrimary,
      ),
    ),
  );

  String? _stepDetailPreview(DeckActionStep step) {
    final parts = <String>[];
    if (step.destinationDir != null) {
      final dirLabel = _friendlyPath(step.destinationDir!, isDirectory: true);
      if (step.targetEndpoint != null) {
        parts.add('To ${_friendlyDeviceName(step.targetEndpoint)} · $dirLabel');
      } else {
        parts.add('To $dirLabel');
      }
    }
    if (step.newName != null) {
      parts.add('Rename to ${step.newName}');
    }
    if (step.query != null || step.extension != null) {
      final q = [
        if (step.query != null) '"${step.query}"',
        if (step.extension != null) '.${step.extension}',
      ].join(' ');
      if (q.isNotEmpty) parts.add('Search $q');
    }
    if (step.workspace != null) {
      parts.add('Open ${_workspaceLabel(step.workspace!)}');
    }
    if (step.normalizeDb != null) {
      parts.add('Normalize ${step.normalizeDb!.toStringAsFixed(1)} dB');
    }
    if (step.bpm != null) {
      parts.add('${step.bpm!.toStringAsFixed(1)} BPM');
    } else if (step.autoDetectBpm) {
      parts.add('Auto BPM');
    }
    if (step.rootNote != null) {
      parts.add('Key ${step.rootNote}');
    } else if (step.autoDetectKey) {
      parts.add('Auto key');
    }
    if (step.reverse) {
      parts.add('Reverse');
    }
    if (step.stems.isNotEmpty) {
      parts.add('Stems: ${step.stems.join(', ')}');
    }
    return parts.isEmpty ? null : parts.join(' · ');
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
                      foregroundColor: Theme.of(context).colorScheme.onError,
                    )
                  : null,
              onPressed: busy ? null : () => unawaited(_executeMessagePlan(message)),
              child: Text(plan.hasDestructive ? 'Delete' : 'Do It'),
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
                message.statusDetail ?? 'Working…',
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
                message.statusDetail ?? 'Something went wrong.',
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
                hintText: 'Ask your assistant…',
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
            const SizedBox(width: 6),
            IconButton.filledTonal(
              tooltip: 'Speak',
              style: IconButton.styleFrom(
                backgroundColor: tokens.accent.withValues(alpha: 0.16),
                foregroundColor: tokens.accent,
                shape: const CircleBorder(),
              ),
              constraints: const BoxConstraints.tightFor(width: 42, height: 42),
              onPressed: (_planning || _executing) ? null : () => unawaited(_startDictation()),
              icon: const Icon(Icons.mic_rounded, size: 22),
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
