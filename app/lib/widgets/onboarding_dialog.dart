// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:material_ui/material_ui.dart';

import '../ai_connection.dart';
import 'add_project_dialog.dart';

/// Persists whether the user has completed or dismissed first-open onboarding.
class OnboardingPrefs {
  static const storage = FlutterSecureStorage(
    mOptions: MacOsOptions(useDataProtectionKeyChain: false),
  );
  static const slot = 'studio.onboarding.v1';

  static Future<bool> isCompleted() async {
    try {
      final value = await storage.read(key: slot);
      return value == 'true' || value == '1';
    } catch (_) {
      return false;
    }
  }

  static Future<void> markCompleted() async {
    try {
      await storage.write(key: slot, value: 'true');
    } catch (_) {}
  }

  static Future<void> reset() async {
    try {
      await storage.delete(key: slot);
    } catch (_) {}
  }
}

/// Checks AI availability in the background and shows onboarding on first open.
Future<void> maybeShowOnboarding(
  BuildContext context, {
  Future<void> Function()? onAddMpc,
  Future<void> Function()? onAddGitHub,
  Future<int> Function()? savedMpcCount,
  Future<int> Function()? savedGitHubCount,
  bool showMpc = true,
  bool showGitHub = true,
  bool showFolder = true,
  Future<void> Function(AddProjectChoice choice)? onImport,
}) async {
  unawaited(refreshAppleAgent().catchError((Object _) {}));
  unawaited(checkAiConnection().catchError((Object _) => null));
  if (await OnboardingPrefs.isCompleted()) return;
  if (!context.mounted) return;
  unawaited(OnboardingPrefs.markCompleted());
  await showOnboarding(
    context,
    onAddMpc: onAddMpc,
    onAddGitHub: onAddGitHub,
    savedMpcCount: savedMpcCount,
    savedGitHubCount: savedGitHubCount,
    showMpc: showMpc,
    showGitHub: showGitHub,
    showFolder: showFolder,
    onImport: onImport,
  );
}

/// Displays the 3-step MPC Skin Studio onboarding wizard dialog.
Future<void> showOnboarding(
  BuildContext context, {
  Future<void> Function()? onAddMpc,
  Future<void> Function()? onAddGitHub,
  Future<int> Function()? savedMpcCount,
  Future<int> Function()? savedGitHubCount,
  bool showMpc = true,
  bool showGitHub = true,
  bool showFolder = true,
  Future<void> Function(AddProjectChoice choice)? onImport,
}) async {
  final choice = await showDialog<AddProjectChoice>(
    context: context,
    barrierDismissible: false,
    builder: (_) => _OnboardingDialog(
      onAddMpc: onAddMpc,
      onAddGitHub: onAddGitHub,
      savedMpcCount: savedMpcCount,
      savedGitHubCount: savedGitHubCount,
      showMpc: showMpc,
      showGitHub: showGitHub,
      showFolder: showFolder,
      canImport: onImport != null,
    ),
  );
  if (choice != null && onImport != null) await onImport(choice);
}

class _OnboardingDialog extends StatefulWidget {
  const _OnboardingDialog({
    required this.onAddMpc,
    required this.onAddGitHub,
    required this.savedMpcCount,
    required this.savedGitHubCount,
    required this.showMpc,
    required this.showGitHub,
    required this.showFolder,
    required this.canImport,
  });

  final bool showFolder;
  final bool canImport;
  final Future<void> Function()? onAddMpc;
  final Future<void> Function()? onAddGitHub;
  final Future<int> Function()? savedMpcCount;
  final Future<int> Function()? savedGitHubCount;
  final bool showMpc;
  final bool showGitHub;

  @override
  State<_OnboardingDialog> createState() => _OnboardingDialogState();
}

class _OnboardingDialogState extends State<_OnboardingDialog> {
  static const _totalSteps = 3;
  int _step = 0;
  int _mpcCount = 0;
  int _gitHubCount = 0;
  bool _busyAction = false;

  @override
  void initState() {
    super.initState();
    unawaited(_refreshCounts());
  }

  Future<void> _refreshCounts() async {
    int? nextMpc;
    int? nextGitHub;
    try {
      if (widget.showMpc && widget.savedMpcCount != null) {
        nextMpc = await widget.savedMpcCount!();
      }
      if (widget.showGitHub && widget.savedGitHubCount != null) {
        nextGitHub = await widget.savedGitHubCount!();
      }
    } catch (_) {
      // Non-fatal: keep previous count if lookup fails.
    }
    if (!mounted) return;
    setState(() {
      if (nextMpc != null) _mpcCount = nextMpc;
      if (nextGitHub != null) _gitHubCount = nextGitHub;
    });
  }

  Future<void> _runAction(Future<void> Function() action) async {
    if (_busyAction) return;
    setState(() => _busyAction = true);
    try {
      await action();
    } finally {
      if (mounted) {
        await _refreshCounts();
        if (mounted) setState(() => _busyAction = false);
      }
    }
  }

  String get _stepTitle => switch (_step) {
    0 => 'Connect MPC & GitHub (Optional)',
    1 => 'Connect an AI Agent (Optional)',
    _ => 'Welcome to MPC Skin Studio',
  };

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final colors = theme.colorScheme;

    return AlertDialog(
      title: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        mainAxisSize: MainAxisSize.min,
        children: [
          Row(
            children: [
              Container(
                padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 4),
                decoration: BoxDecoration(
                  color: colors.primaryContainer,
                  borderRadius: BorderRadius.circular(999),
                ),
                child: Text(
                  'Step ${_step + 1} of $_totalSteps',
                  style: theme.textTheme.labelMedium?.copyWith(
                    color: colors.onPrimaryContainer,
                    fontWeight: FontWeight.w600,
                  ),
                ),
              ),
              const Spacer(),
              for (var i = 0; i < _totalSteps; i++) ...[
                if (i > 0) const SizedBox(width: 6),
                Container(
                  width: i == _step ? 18 : 8,
                  height: 8,
                  decoration: BoxDecoration(
                    color: i <= _step ? colors.primary : colors.outlineVariant,
                    borderRadius: BorderRadius.circular(999),
                  ),
                ),
              ],
            ],
          ),
          const SizedBox(height: 12),
          Text(_stepTitle),
        ],
      ),
      content: ConstrainedBox(
        constraints: const BoxConstraints(maxWidth: 520),
        child: SingleChildScrollView(
          child: switch (_step) {
            0 => _ConnectionsStep(
              showMpc: widget.showMpc && widget.onAddMpc != null,
              showGitHub: widget.showGitHub && widget.onAddGitHub != null,
              mpcCount: _mpcCount,
              gitHubCount: _gitHubCount,
              busy: _busyAction,
              onAddMpc: widget.onAddMpc == null ? null : () => _runAction(widget.onAddMpc!),
              onAddGitHub: widget.onAddGitHub == null
                  ? null
                  : () => _runAction(widget.onAddGitHub!),
            ),
            1 => _AiAgentStep(
              onConfigure: () => _runAction(() => showAiSettings(context)),
              busy: _busyAction,
            ),
            _ => _WelcomeStep(
              showFolder: widget.showFolder,
              showGitHub: widget.showGitHub && widget.onAddGitHub != null,
              showMpc: widget.showMpc && widget.onAddMpc != null,
              onPick: widget.canImport ? (c) => Navigator.of(context).pop(c) : null,
            ),
          },
        ),
      ),
      actions: [
        TextButton(
          onPressed: _busyAction ? null : () => Navigator.of(context).pop(),
          child: const Text('Close'),
        ),
        if (_step > 0)
          OutlinedButton(
            onPressed: _busyAction ? null : () => setState(() => _step--),
            child: const Text('Back'),
          ),
        if (_step < _totalSteps - 1)
          FilledButton(
            onPressed: _busyAction ? null : () => setState(() => _step++),
            child: const Text('Next'),
          )
        else
          FilledButton(
            onPressed: _busyAction ? null : () => Navigator.of(context).pop(),
            child: const Text('Get started'),
          ),
      ],
    );
  }
}

class _WelcomeStep extends StatelessWidget {
  const _WelcomeStep({
    required this.showFolder,
    required this.showGitHub,
    required this.showMpc,
    required this.onPick,
  });

  final bool showFolder;
  final bool showGitHub;
  final bool showMpc;
  final void Function(AddProjectChoice choice)? onPick;

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final colors = theme.colorScheme;
    void Function()? tap(AddProjectChoice c) => onPick == null ? null : () => onPick!(c);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      mainAxisSize: MainAxisSize.min,
      children: [
        Text(
          'Start by opening a skin. Tap a source to import it now, or press Get started and add one later.',
          style: theme.textTheme.bodyMedium?.copyWith(color: colors.onSurfaceVariant),
        ),
        const SizedBox(height: 14),
        Wrap(
          spacing: 10,
          runSpacing: 10,
          children: [
            _SourceTile(
              icon: Icons.folder_zip_outlined,
              title: 'Open ZIP',
              subtitle: 'Import a skin from a .zip file',
              onTap: tap(AddProjectChoice.zip),
            ),
            if (showFolder)
              _SourceTile(
                icon: Icons.folder_outlined,
                title: 'Open folder',
                subtitle: 'Edit a skin or plugin folder',
                onTap: tap(AddProjectChoice.folder),
              ),
            if (showGitHub)
              _SourceTile(
                icon: Icons.code_outlined,
                title: 'From GitHub',
                subtitle: 'Pull a skin from a repository',
                onTap: tap(AddProjectChoice.github),
              ),
            if (showMpc)
              _SourceTile(
                icon: Icons.dns_outlined,
                title: 'From MPC',
                subtitle: 'Read the skin from your hardware',
                onTap: tap(AddProjectChoice.mpc),
              ),
          ],
        ),
      ],
    );
  }
}

class _SourceTile extends StatelessWidget {
  const _SourceTile({
    required this.icon,
    required this.title,
    required this.subtitle,
    required this.onTap,
  });

  final VoidCallback? onTap;

  final IconData icon;
  final String title;
  final String subtitle;

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final colors = theme.colorScheme;
    return Material(
      color: colors.surfaceContainer,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(10),
        side: BorderSide(color: colors.outlineVariant),
      ),
      child: InkWell(
        borderRadius: BorderRadius.circular(10),
        onTap: onTap,
        child: Container(
          width: 245,
          padding: const EdgeInsets.all(12),
          child: Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Icon(icon, size: 20, color: colors.primary),
              const SizedBox(width: 10),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(
                      title,
                      style: theme.textTheme.titleSmall?.copyWith(fontWeight: FontWeight.w600),
                    ),
                    const SizedBox(height: 2),
                    Text(
                      subtitle,
                      style: theme.textTheme.bodySmall?.copyWith(color: colors.onSurfaceVariant),
                    ),
                  ],
                ),
              ),
            ],
          ),
        ),
      ),
    );
  }
}

class _AiAgentStep extends StatelessWidget {
  const _AiAgentStep({required this.onConfigure, required this.busy});

  final VoidCallback onConfigure;
  final bool busy;

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final colors = theme.colorScheme;

    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      mainAxisSize: MainAxisSize.min,
      children: [
        Text(
          'Use the built-in AI Agent to design layouts, edit screens, and generate artwork for your MPC skins.',
          style: theme.textTheme.bodyMedium?.copyWith(color: colors.onSurfaceVariant),
        ),
        const SizedBox(height: 14),
        ListenableBuilder(
          listenable: aiAgentConnections,
          builder: (context, _) {
            final cloud = aiConnection.value;
            final statusText = appleAgentSelected.value
                ? 'Apple Intelligence'
                : cloud?.label ?? 'Not connected yet';
            final isConnected = appleAgentSelected.value || cloud != null;

            return Container(
              width: double.infinity,
              padding: const EdgeInsets.all(14),
              decoration: BoxDecoration(
                color: isConnected ? colors.primaryContainer : colors.surfaceContainer,
                borderRadius: BorderRadius.circular(10),
                border: Border.all(color: isConnected ? colors.primary : colors.outlineVariant),
              ),
              child: Row(
                children: [
                  Icon(
                    isConnected ? Icons.check_circle_outline : Icons.auto_awesome_outlined,
                    color: isConnected ? colors.onPrimaryContainer : colors.onSurfaceVariant,
                  ),
                  const SizedBox(width: 12),
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Text(
                          'Connected provider',
                          style: theme.textTheme.labelSmall?.copyWith(
                            color: isConnected
                                ? colors.onPrimaryContainer
                                : colors.onSurfaceVariant,
                          ),
                        ),
                        const SizedBox(height: 2),
                        Text(
                          statusText,
                          style: theme.textTheme.titleSmall?.copyWith(
                            fontWeight: FontWeight.w600,
                            color: isConnected ? colors.onPrimaryContainer : colors.onSurface,
                          ),
                        ),
                      ],
                    ),
                  ),
                ],
              ),
            );
          },
        ),
        const SizedBox(height: 16),
        FilledButton.tonalIcon(
          onPressed: busy ? null : onConfigure,
          icon: const Icon(Icons.tune_outlined),
          label: const Text('Configure AI Agent…'),
        ),
      ],
    );
  }
}

class _ConnectionsStep extends StatelessWidget {
  const _ConnectionsStep({
    required this.showMpc,
    required this.showGitHub,
    required this.mpcCount,
    required this.gitHubCount,
    required this.busy,
    required this.onAddMpc,
    required this.onAddGitHub,
  });

  final bool showMpc;
  final bool showGitHub;
  final int mpcCount;
  final int gitHubCount;
  final bool busy;
  final VoidCallback? onAddMpc;
  final VoidCallback? onAddGitHub;

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final colors = theme.colorScheme;

    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      mainAxisSize: MainAxisSize.min,
      children: [
        _ConnectionGuideCard(
          icon: Icons.dns_outlined,
          title: 'MPC over SSH',
          description: 'Turn on Developer Mode on your MPC, save it once, and enjoy 1-click reconnect later.',
          actionLabel: '+ Add MPC device',
          savedCount: mpcCount,
          showAction: showMpc,
          busy: busy,
          onAction: onAddMpc,
        ),
        const SizedBox(height: 12),
        _ConnectionGuideCard(
          icon: Icons.code_outlined,
          title: 'GitHub repositories',
          description:
              'Save skin repositories using a Personal Access Token (PAT) or browser sign-in.',
          actionLabel: '+ Add GitHub repository',
          savedCount: gitHubCount,
          showAction: showGitHub,
          busy: busy,
          onAction: onAddGitHub,
        ),
        const SizedBox(height: 14),
        Row(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Icon(Icons.info_outline, size: 18, color: colors.onSurfaceVariant),
            const SizedBox(width: 8),
            Expanded(
              child: Text(
                'ZIP files and local folders require no setup — you can open and export them right away.',
                style: theme.textTheme.bodySmall?.copyWith(color: colors.onSurfaceVariant),
              ),
            ),
          ],
        ),
      ],
    );
  }
}

class _ConnectionGuideCard extends StatelessWidget {
  const _ConnectionGuideCard({
    required this.icon,
    required this.title,
    required this.description,
    required this.actionLabel,
    required this.savedCount,
    required this.showAction,
    required this.busy,
    required this.onAction,
  });

  final IconData icon;
  final String title;
  final String description;
  final String actionLabel;
  final int savedCount;
  final bool showAction;
  final bool busy;
  final VoidCallback? onAction;

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final colors = theme.colorScheme;

    return Container(
      width: double.infinity,
      padding: const EdgeInsets.all(12),
      decoration: BoxDecoration(
        color: colors.surfaceContainer,
        borderRadius: BorderRadius.circular(10),
        border: Border.all(color: colors.outlineVariant),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Icon(icon, size: 20, color: colors.primary),
              const SizedBox(width: 8),
              Expanded(
                child: Text(
                  title,
                  style: theme.textTheme.titleSmall?.copyWith(fontWeight: FontWeight.w600),
                ),
              ),
              if (showAction)
                Text(
                  '$savedCount saved',
                  style: theme.textTheme.labelMedium?.copyWith(color: colors.onSurfaceVariant),
                ),
            ],
          ),
          const SizedBox(height: 6),
          Text(
            description,
            style: theme.textTheme.bodySmall?.copyWith(color: colors.onSurfaceVariant),
          ),
          if (showAction) ...[
            const SizedBox(height: 10),
            OutlinedButton(onPressed: busy ? null : onAction, child: Text(actionLabel)),
          ],
        ],
      ),
    );
  }
}
