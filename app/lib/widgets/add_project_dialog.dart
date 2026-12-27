// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:material_ui/material_ui.dart';

import 'studio_chrome.dart';

enum AddProjectChoice { newSkin, zip, folder, github, mpc, tui, compose, backups }

/// Presents a streamlined dialog for creating or importing a skin project.
Future<AddProjectChoice?> showAddProjectDialog(
  BuildContext context, {
  required bool showFolder,
  required bool showGitHub,
  required bool showMpc,
  required bool showCompose,
  required bool hasBackups,
}) => showDialog<AddProjectChoice>(
  context: context,
  builder: (_) => _AddProjectDialog(
    showFolder: showFolder,
    showGitHub: showGitHub,
    showMpc: showMpc,
    showCompose: showCompose,
    hasBackups: hasBackups,
  ),
);

class _AddProjectDialog extends StatelessWidget {
  const _AddProjectDialog({
    required this.showFolder,
    required this.showGitHub,
    required this.showMpc,
    required this.showCompose,
    required this.hasBackups,
  });

  final bool showFolder;
  final bool showGitHub;
  final bool showMpc;
  final bool showCompose;
  final bool hasBackups;

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final scheme = theme.colorScheme;
    final sources = <({String label, IconData icon, AddProjectChoice choice})>[
      (label: 'ZIP', icon: Icons.folder_zip_outlined, choice: AddProjectChoice.zip),
      (label: 'TUI.json', icon: Icons.data_object_outlined, choice: AddProjectChoice.tui),
      if (showFolder)
        (label: 'Folder', icon: Icons.folder_open_outlined, choice: AddProjectChoice.folder),
      if (showGitHub)
        (label: 'GitHub', icon: Icons.cloud_download_outlined, choice: AddProjectChoice.github),
      if (showMpc) (label: 'MPC', icon: Icons.devices_outlined, choice: AddProjectChoice.mpc),
    ];

    return StudioModal(
      title: 'Add project',
      titleIcon: Icons.add_box_outlined,
      width: 380,
      footer: Row(
        mainAxisAlignment: MainAxisAlignment.spaceBetween,
        children: [
          if (showCompose || hasBackups)
            PopupMenuButton<AddProjectChoice>(
              tooltip: 'More options',
              onSelected: (choice) => Navigator.pop(context, choice),
              itemBuilder: (_) => [
                if (showCompose)
                  const PopupMenuItem(
                    value: AddProjectChoice.compose,
                    child: Text('Build from screen'),
                  ),
                if (hasBackups)
                  const PopupMenuItem(
                    value: AddProjectChoice.backups,
                    child: Text('MPC local backups'),
                  ),
              ],
              child: Padding(
                padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 8),
                child: Row(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    Text(
                      'More options',
                      style: theme.textTheme.labelLarge?.copyWith(color: scheme.onSurfaceVariant),
                    ),
                    const SizedBox(width: 2),
                    Icon(Icons.arrow_drop_down, size: 18, color: scheme.onSurfaceVariant),
                  ],
                ),
              ),
            )
          else
            const SizedBox.shrink(),
          TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
        ],
      ),
      child: SingleChildScrollView(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Text(
              'IMPORT FROM',
              style: TextStyle(
                fontSize: 10.5,
                fontWeight: FontWeight.w700,
                letterSpacing: 0.8,
                color: scheme.onSurfaceVariant,
              ),
            ),
            const SizedBox(height: 10),
            for (var i = 0; i < sources.length; i += 2) ...[
              if (i > 0) const SizedBox(height: 10),
              Row(
                children: [
                  Expanded(
                    child: _SourceTile(
                      label: sources[i].label,
                      icon: sources[i].icon,
                      onTap: () => Navigator.pop(context, sources[i].choice),
                    ),
                  ),
                  const SizedBox(width: 10),
                  Expanded(
                    child: i + 1 < sources.length
                        ? _SourceTile(
                            label: sources[i + 1].label,
                            icon: sources[i + 1].icon,
                            onTap: () => Navigator.pop(context, sources[i + 1].choice),
                          )
                        : const SizedBox.shrink(),
                  ),
                ],
              ),
            ],
            const SizedBox(height: 14),
            const Divider(height: 1),
            const SizedBox(height: 14),
            OutlinedButton.icon(
              onPressed: () => Navigator.pop(context, AddProjectChoice.newSkin),
              style: OutlinedButton.styleFrom(minimumSize: const Size.fromHeight(44)),
              icon: const Icon(Icons.add),
              label: const Text('New empty skin'),
            ),
          ],
        ),
      ),
    );
  }
}

class _SourceTile extends StatelessWidget {
  const _SourceTile({required this.label, required this.icon, required this.onTap});

  final String label;
  final IconData icon;
  final VoidCallback onTap;

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final scheme = theme.colorScheme;
    return Material(
      color: scheme.surfaceContainerHigh,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(12),
        side: BorderSide(color: scheme.outlineVariant),
      ),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        onTap: onTap,
        child: Padding(
          padding: const EdgeInsets.symmetric(vertical: 18, horizontal: 12),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              Icon(icon, size: 28, color: scheme.primary),
              const SizedBox(height: 8),
              Text(label, style: theme.textTheme.titleSmall, textAlign: TextAlign.center),
            ],
          ),
        ),
      ),
    );
  }
}
