// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async' show unawaited;

import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';
import 'package:url_launcher/url_launcher.dart';

import 'core/github_device_auth.dart' show githubNewTokenUrl;
import 'core/github_exchange.dart';
import 'core/lossless_json.dart' show CoreError;
import 'core/plugin_export.dart';
import 'core/skin_projects.dart';
import 'platform/skin_store_default.dart';
import 'studio_theme.dart';
import 'tool_bridge.dart';
import 'widgets/studio_chrome.dart';

Future<Json?> showGitHubImport(
  BuildContext context,
  String projects, {
  String repository = '',
  String base = '',
  String initialToken = '',
  bool autoLoad = false,
}) => showDialog<Json>(
  context: context,
  barrierDismissible: false,
  builder: (_) => _GitHubDialog(
    projects: projects,
    repository: repository,
    base: base,
    initialToken: initialToken,
    autoLoad: autoLoad,
  ),
);

Future<bool> showGitHubExport(
  BuildContext context, {
  String repository = '',
  String base = '',
  required String folder,
  required Future<PluginExportPlan> Function() prepare,
}) async =>
    // Escape closes it; the dialog's PopScope holds it while the export runs.
    await showDialog<bool>(
      context: context,
      builder: (_) =>
          _GitHubDialog(repository: repository, base: base, folder: folder, prepare: prepare),
    ) ??
    false;

class _GitHubDialog extends StatefulWidget {
  const _GitHubDialog({
    this.projects,
    this.folder,
    this.prepare,
    this.repository,
    this.base,
    this.initialToken = '',
    this.autoLoad = false,
  });
  final String? projects, folder, repository, base;
  final String initialToken;
  final bool autoLoad;
  final Future<PluginExportPlan> Function()? prepare;

  @override
  State<_GitHubDialog> createState() => _GitHubDialogState();
}

class _GitHubDialogState extends State<_GitHubDialog> {
  late final repository = TextEditingController(text: widget.repository);
  late final ref = TextEditingController(text: widget.base);
  late final token = TextEditingController(text: widget.initialToken);
  late final folder = TextEditingController(text: widget.folder);
  GitHubRepository? downloadedFrom;
  RepositorySkinArchive? archive;
  String? selectedFolder, error;
  String downloadedRef = '';
  ({Uri url, bool opened})? review;
  bool busy = false, nothingChanged = false, openPullRequest = false;
  bool get exporting => widget.prepare != null;

  @override
  void initState() {
    super.initState();
    if (widget.autoLoad && !exporting && repository.text.trim().isNotEmpty) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (mounted) unawaited(submit());
      });
    }
  }

  @override
  void dispose() {
    repository.dispose();
    ref.dispose();
    token.dispose();
    folder.dispose();
    super.dispose();
  }

  Future<void> run(Future<void> Function() action) async {
    if (busy) return;
    setState(() {
      error = null;
      busy = true;
    });
    try {
      await action();
    } catch (failure) {
      if (mounted) {
        setState(
          () => error = switch (failure) {
            StateError() => failure.message,
            FormatException() => failure.message,
            CoreError() => failure.message,
            _ => 'GitHub exchange failed. Check the connection and try again.',
          },
        );
      }
    } finally {
      if (mounted) setState(() => busy = false);
    }
  }

  Future<void> importFolder() async {
    final repo = downloadedFrom!;
    final result = await archive!.importProject(
      appStore,
      widget.projects!,
      selectedFolder!,
      repo.url,
      repo.name,
      ref: downloadedRef,
    );
    if (mounted) Navigator.pop(context, result);
  }

  Future<void> submit() => run(() async {
    if (archive != null) {
      await importFolder();
      return;
    }
    final repo = GitHubRepository.parse(repository.text);
    final client = GitHubExchange(repo, token: token.text);
    if (exporting) {
      final destination = githubFolder(folder.text);
      if (destination.isEmpty) throw const FormatException('Choose a destination folder.');
      if (token.text.trim().isEmpty) throw const FormatException('Enter a GitHub token to export.');
      final plan = await widget.prepare!();
      final result = await client.propose(
        base: ref.text,
        folder: destination,
        openPullRequest: openPullRequest,
        files: await plan.repositorySnapshot(),
        modular: plan.layout == 'modular',
      );
      if (mounted) {
        setState(() {
          token.clear();
          review = result;
          nothingChanged = result == null;
        });
      }
      return;
    }
    final requested = await client.resolveRef(ref.text);
    final selection = RepositorySkinArchive(await client.archive(requested));
    if (!mounted) return;
    setState(() {
      token.clear();
      downloadedFrom = repo;
      downloadedRef = requested;
      archive = selection;
      selectedFolder = selection.folders.length == 1 ? selection.folders.single : null;
    });
    if (selectedFolder != null) await importFolder();
  });

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final result = review;
    final imported = archive;
    return PopScope(
      // After an export, closing by Escape still reports it.
      canPop: !busy && result == null,
      onPopInvokedWithResult: (popped, _) {
        if (!popped && !busy) Navigator.pop(context, true);
      },
      child: StudioModal(
        title: exporting ? 'Export to GitHub' : 'Import from GitHub',
        titleIcon: Icons.hub_outlined,
        width: 480,
        canClose: !busy,
        onClose: () => Navigator.pop(context, result == null ? null : true),
        footer: Wrap(
          alignment: WrapAlignment.end,
          spacing: tokens.spaceSm,
          runSpacing: tokens.spaceSm,
          children: [
            TextButton(
              onPressed: busy ? null : () => Navigator.pop(context, result == null ? null : true),
              child: Text(result == null && !nothingChanged ? 'Cancel' : 'Done'),
            ),
            if (imported != null)
              TextButton(
                onPressed: busy
                    ? null
                    : () => setState(() {
                        archive = null;
                        selectedFolder = null;
                        error = null;
                      }),
                child: const Text('Change repository'),
              ),
            if (result != null) ...[
              TextButton(
                onPressed: busy
                    ? null
                    : () => run(() => Clipboard.setData(ClipboardData(text: result.url.toString()))),
                child: const Text('Copy link'),
              ),
              FilledButton(
                onPressed: busy
                    ? null
                    : () => run(() async {
                        if (!await launchUrl(result.url, mode: LaunchMode.externalApplication)) {
                          throw StateError('Could not open GitHub. Copy the link to open it.');
                        }
                      }),
                child: Text(
                  !openPullRequest
                      ? 'Open branch'
                      : result.opened
                      ? 'Open pull request'
                      : 'Open comparison',
                ),
              ),
            ] else if (!nothingChanged)
              FilledButton(
                onPressed: busy || (imported != null && selectedFolder == null) ? null : submit,
                child: Text(
                  exporting
                      ? (openPullRequest ? 'Create pull request' : 'Create branch')
                      : imported == null
                      ? 'Find skins'
                      : 'Import skin',
                ),
              ),
          ],
        ),
        child: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              if (result != null)
                SelectableText(
                  !openPullRequest
                      ? 'Branch created: ${result.url.pathSegments.last}\n${result.url}'
                      : result.opened
                      ? 'Pull request opened.\n${result.url}'
                      : 'Branch created. Check for an existing pull request before opening one from this comparison.\n${result.url}',
                )
              else if (nothingChanged)
                const Text('The skin files already match the target branch.')
              else if (imported != null) ...[
                Text('${downloadedFrom!.owner}/${downloadedFrom!.name} · $downloadedRef'),
                DropdownButtonFormField<String>(
                  initialValue: selectedFolder,
                  isExpanded: true,
                  decoration: const InputDecoration(labelText: 'Skin folder'),
                  items: [
                    for (final path in imported.folders)
                      DropdownMenuItem(
                        value: path,
                        child: Text(
                          path.isEmpty ? 'Repository root' : path,
                          maxLines: 1,
                          overflow: TextOverflow.ellipsis,
                        ),
                      ),
                  ],
                  onChanged: busy ? null : (path) => setState(() => selectedFolder = path),
                ),
              ] else ...[
                TextField(
                  controller: repository,
                  enabled: !busy,
                  decoration: const InputDecoration(
                    labelText: 'Repository',
                    hintText: 'owner/repository',
                  ),
                  autocorrect: false,
                  keyboardType: TextInputType.url,
                ),
                TextField(
                  controller: ref,
                  enabled: !busy,
                  autocorrect: false,
                  decoration: InputDecoration(
                    labelText: exporting ? 'Base branch' : 'Branch, tag or commit',
                    hintText: 'Default branch',
                    helperText: exporting
                        ? 'For a tag or commit, enter a branch to export against.'
                        : null,
                  ),
                ),
                if (exporting)
                  TextField(
                    controller: folder,
                    enabled: !busy,
                    autocorrect: false,
                    decoration: const InputDecoration(
                      labelText: 'Skin folder',
                      helperText: 'Use . for an existing skin at the repository root.',
                    ),
                  ),
                TextField(
                  controller: token,
                  enabled: !busy,
                  obscureText: true,
                  autocorrect: false,
                  enableSuggestions: false,
                  decoration: InputDecoration(
                    labelText: exporting ? 'GitHub token' : 'GitHub token for private repositories',
                  ),
                ),
                Align(
                  alignment: Alignment.centerLeft,
                  child: TextButton.icon(
                    onPressed: busy
                        ? null
                        : () => launchUrl(
                            Uri.parse(githubNewTokenUrl),
                            mode: LaunchMode.externalApplication,
                          ),
                    icon: const Icon(Icons.open_in_new, size: 16),
                    label: const Text('Create token in browser'),
                  ),
                ),
                if (exporting) ...[
                  SwitchListTile(
                    contentPadding: EdgeInsets.zero,
                    title: const Text('Open a pull request'),
                    subtitle: const Text(
                      'Each changed export creates a new branch. The base stays unchanged.',
                    ),
                    value: openPullRequest,
                    onChanged: busy ? null : (value) => setState(() => openPullRequest = value),
                  ),
                ],
              ],
              if (busy)
                const Padding(padding: EdgeInsets.only(top: 16), child: LinearProgressIndicator()),
              if (error != null)
                Padding(
                  padding: const EdgeInsets.only(top: 12),
                  child: Text(error!, style: TextStyle(color: tokens.danger)),
                ),
            ],
          ),
        ),
      ),
    );
  }
}
