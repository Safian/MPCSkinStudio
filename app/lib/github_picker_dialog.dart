// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';
import 'package:url_launcher/url_launcher.dart';

import 'core/github_device_auth.dart';
import 'core/github_exchange.dart';
import 'github_accounts.dart';
import 'github_dialog.dart';
import 'tool_bridge.dart';
import 'widgets/studio_chrome.dart';

Future<Json?> showGitHubImportPicker(BuildContext context, String projects) => showDialog<Json>(
  context: context,
  barrierDismissible: false,
  builder: (_) => _GitHubPickerDialog(projects: projects),
);

Future<bool> showAddGitHubRepoFlow(BuildContext context) async =>
    await showDialog<bool>(
      context: context,
      barrierDismissible: false,
      builder: (_) => const _AddGitHubRepoDialog(),
    ) ??
    false;

Future<bool> showEditGitHubRepoDialog(BuildContext context, SavedGitHubRepo existing) async =>
    await showDialog<bool>(
      context: context,
      barrierDismissible: false,
      builder: (_) => _AddGitHubRepoDialog(existing: existing),
    ) ??
    false;

class _GitHubPickerDialog extends StatefulWidget {
  const _GitHubPickerDialog({required this.projects});
  final String projects;

  @override
  State<_GitHubPickerDialog> createState() => _GitHubPickerDialogState();
}

class _GitHubPickerDialogState extends State<_GitHubPickerDialog> {
  bool _loading = true;
  bool _busy = false;
  List<SavedGitHubRepo> _repos = const [];

  @override
  void initState() {
    super.initState();
    unawaited(_reload());
  }

  Future<void> _reload() async {
    final repos = await listSavedGitHubRepos();
    if (!mounted) return;
    setState(() {
      _repos = repos;
      _loading = false;
    });
  }

  Future<void> _selectRepo(SavedGitHubRepo repo) async {
    if (_busy) return;
    setState(() => _busy = true);
    String? token;
    try {
      if (repo.authMode != 'public') {
        token = await readGitHubToken(repoId: repo.id);
      }
    } finally {
      if (mounted) setState(() => _busy = false);
    }
    if (!mounted) return;
    final imported = await showGitHubImport(
      context,
      widget.projects,
      repository: repo.fullName,
      base: repo.branch,
      initialToken: token ?? '',
      autoLoad: true,
    );
    if (!mounted) return;
    if (imported != null) {
      await saveGitHubRepo(repo);
      if (mounted) Navigator.pop(context, imported);
    } else {
      await _reload();
    }
  }

  Future<void> _addNew() async {
    if (_busy) return;
    final imported = await showDialog<Json?>(
      context: context,
      barrierDismissible: false,
      builder: (_) => _AddGitHubRepoDialog(projects: widget.projects),
    );
    if (!mounted) return;
    if (imported != null) {
      Navigator.pop(context, imported);
    } else {
      await _reload();
    }
  }

  Future<void> _editRepo(SavedGitHubRepo repo) async {
    if (_busy) return;
    final edited = await showEditGitHubRepoDialog(context, repo);
    if (edited && mounted) await _reload();
  }

  Future<void> _deleteRepo(SavedGitHubRepo repo) async {
    if (_busy) return;
    setState(() => _busy = true);
    try {
      await removeSavedGitHubRepo(repo.id);
    } finally {
      if (mounted) setState(() => _busy = false);
    }
    await _reload();
  }

  String _authLabel(String mode) => switch (mode) {
    'pat' => 'PAT',
    'web' => 'Web',
    _ => 'Public',
  };

  @override
  Widget build(BuildContext context) {
    final colours = Theme.of(context).colorScheme;
    return StudioModal(
      title: 'GitHub repositories',
      titleIcon: Icons.hub_outlined,
      width: 480,
      canClose: !_busy,
      footer: Row(
        children: [
          FilledButton.icon(
            onPressed: _busy ? null : _addNew,
            icon: const Icon(Icons.add, size: 17),
            label: const Text('Add GitHub repository'),
          ),
          const Spacer(),
          TextButton(
            onPressed: _busy ? null : () => Navigator.pop(context),
            child: const Text('Cancel'),
          ),
        ],
      ),
      child: Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          if (_loading)
            const Padding(
              padding: EdgeInsets.symmetric(vertical: 24),
              child: Center(child: CircularProgressIndicator()),
            )
          else if (_repos.isEmpty)
            Padding(
              padding: const EdgeInsets.symmetric(vertical: 12),
              child: Text(
                'No saved GitHub repositories yet. Add one below using a public URL, PAT, or Web sign-in.',
                style: TextStyle(color: colours.onSurfaceVariant),
              ),
            )
          else
            ConstrainedBox(
              constraints: const BoxConstraints(maxHeight: 320),
              child: ListView.separated(
                shrinkWrap: true,
                itemCount: _repos.length,
                separatorBuilder: (_, _) => const Divider(height: 1),
                itemBuilder: (_, i) {
                  final repo = _repos[i];
                  final branchText = repo.branch.isEmpty ? 'default branch' : repo.branch;
                  return ListTile(
                    contentPadding: const EdgeInsets.symmetric(horizontal: 4),
                    leading: const Icon(Icons.cloud_outlined),
                    title: Text(repo.fullName, maxLines: 1, overflow: TextOverflow.ellipsis),
                    subtitle: Text('$branchText · ${_authLabel(repo.authMode)}'),
                    trailing: Row(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        IconButton(
                          tooltip: 'Edit saved repository',
                          onPressed: _busy ? null : () => _editRepo(repo),
                          icon: const Icon(Icons.edit_outlined, size: 19),
                        ),
                        IconButton(
                          tooltip: 'Remove saved repository',
                          onPressed: _busy ? null : () => _deleteRepo(repo),
                          icon: const Icon(Icons.delete_outline, size: 19),
                        ),
                      ],
                    ),
                    onTap: _busy ? null : () => _selectRepo(repo),
                  );
                },
              ),
            ),
        ],
      ),
    );
  }
}

class _AddGitHubRepoDialog extends StatefulWidget {
  const _AddGitHubRepoDialog({this.projects, this.existing});
  final String? projects;
  final SavedGitHubRepo? existing;

  @override
  State<_AddGitHubRepoDialog> createState() => _AddGitHubRepoDialogState();
}

class _AddGitHubRepoDialogState extends State<_AddGitHubRepoDialog> {
  late final _repoController = TextEditingController(text: widget.existing?.fullName ?? '');
  late final _branchController = TextEditingController(text: widget.existing?.branch ?? '');
  final _tokenController = TextEditingController();
  final _clientIdController = TextEditingController(text: githubOAuthClientId);

  late String _authMode = widget.existing?.authMode ?? 'public';
  bool _busy = false;
  String? _error;
  GitHubDeviceCode? _deviceCode;
  Timer? _pollTimer;
  String? _webStatus;

  @override
  void dispose() {
    _pollTimer?.cancel();
    _repoController.dispose();
    _branchController.dispose();
    _tokenController.dispose();
    _clientIdController.dispose();
    super.dispose();
  }

  Future<void> _pasteInto(TextEditingController target) async {
    final data = await Clipboard.getData('text/plain');
    final text = data?.text?.trim();
    if (!mounted || text == null || text.isEmpty) return;
    setState(() => target.text = text);
  }

  Future<void> _openBrowser(String url) async {
    final uri = Uri.parse(url);
    if (!await launchUrl(uri, mode: LaunchMode.externalApplication) && mounted) {
      setState(() => _error = 'Could not open browser. Visit: $url');
    }
  }

  Future<void> _startDeviceSignIn() async {
    final clientId = _clientIdController.text.trim();
    if (clientId.isEmpty) {
      setState(() => _error = 'Enter a GitHub OAuth Client ID or use browser token sign-in.');
      return;
    }
    _pollTimer?.cancel();
    setState(() {
      _busy = true;
      _error = null;
      _deviceCode = null;
      _webStatus = 'Requesting GitHub sign-in code…';
    });
    try {
      final code = await startGitHubDeviceFlow(clientId);
      if (!mounted) return;
      setState(() {
        _busy = false;
        _deviceCode = code;
        _webStatus = 'Enter code ${code.userCode} in your browser to authorize.';
      });
      await Clipboard.setData(ClipboardData(text: code.userCode));
      unawaited(_openBrowser(code.verificationUri));
      _schedulePoll(clientId, code.deviceCode, code.interval);
    } catch (e) {
      if (mounted) {
        setState(() {
          _busy = false;
          _webStatus = null;
          _error = e.toString();
        });
      }
    }
  }

  void _schedulePoll(String clientId, String deviceCode, int seconds) {
    _pollTimer?.cancel();
    _pollTimer = Timer(Duration(seconds: seconds.clamp(2, 30)), () async {
      if (!mounted) return;
      try {
        final result = await pollGitHubDeviceToken(clientId, deviceCode);
        if (!mounted) return;
        switch (result) {
          case GitHubDeviceAuthorized(:final accessToken):
            setState(() {
              _tokenController.text = accessToken;
              _deviceCode = null;
              _webStatus = 'Authorized on GitHub!';
            });
          case GitHubDevicePending(:final slowDownSeconds):
            _schedulePoll(clientId, deviceCode, slowDownSeconds ?? seconds);
          case GitHubDeviceFailed(:final message):
            setState(() {
              _deviceCode = null;
              _webStatus = null;
              _error = message;
            });
        }
      } catch (e) {
        if (mounted) {
          setState(() {
            _deviceCode = null;
            _webStatus = null;
            _error = e.toString();
          });
        }
      }
    });
  }

  Future<void> _saveAndContinue() async {
    if (_busy) return;
    setState(() {
      _busy = true;
      _error = null;
    });
    try {
      final parsed = GitHubRepository.parse(_repoController.text);
      final branch = _branchController.text.trim();
      var token = _tokenController.text.trim();
      final existing = widget.existing;
      if (_authMode != 'public' &&
          token.isEmpty &&
          existing != null &&
          existing.authMode != 'public') {
        token = (await readGitHubToken(repoId: existing.id)) ?? '';
      }
      if (_authMode != 'public' && token.isEmpty) {
        throw const FormatException('Enter or authorize a GitHub token, or switch to Public.');
      }
      final saved = SavedGitHubRepo(
        owner: parsed.owner,
        name: parsed.name,
        branch: branch,
        folder: existing?.folder ?? '',
        authMode: _authMode,
      );
      await saveGitHubRepo(saved, token: _authMode == 'public' ? null : token);
      if (existing != null && existing.id != saved.id) {
        await removeSavedGitHubRepo(existing.id);
      }
      if (!mounted) return;
      if (widget.projects == null) {
        Navigator.pop(context, true);
        return;
      }
      final imported = await showGitHubImport(
        context,
        widget.projects!,
        repository: saved.fullName,
        base: saved.branch,
        initialToken: token,
        autoLoad: true,
      );
      if (!mounted) return;
      if (imported != null) {
        Navigator.pop(context, imported);
      } else {
        setState(() => _busy = false);
      }
    } catch (e) {
      if (mounted) {
        setState(() {
          _busy = false;
          _error = e is FormatException ? e.message : e.toString();
        });
      }
    }
  }

  @override
  Widget build(BuildContext context) {
    final editing = widget.existing != null;
    return StudioModal(
      title: editing ? 'Edit GitHub repository' : 'Add GitHub repository',
      titleIcon: Icons.hub_outlined,
      width: 480,
      canClose: !_busy,
      footer: Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          TextButton(
            onPressed: _busy ? null : () => Navigator.pop(context),
            child: const Text('Cancel'),
          ),
          const SizedBox(width: 8),
          FilledButton(
            onPressed: _busy ? null : _saveAndContinue,
            child: Text(widget.projects == null ? 'Save' : 'Save & import'),
          ),
        ],
      ),
      child: SingleChildScrollView(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            TextField(
              controller: _repoController,
              enabled: !_busy,
              autocorrect: false,
              keyboardType: TextInputType.url,
              decoration: const InputDecoration(
                labelText: 'Repository',
                hintText: 'owner/repository or https://github.com/...',
              ),
            ),
            const SizedBox(height: 8),
            TextField(
              controller: _branchController,
              enabled: !_busy,
              autocorrect: false,
              decoration: const InputDecoration(
                labelText: 'Branch (optional)',
                hintText: 'Default branch',
              ),
            ),
            const SizedBox(height: 14),
            const Text('Authentication', style: TextStyle(fontWeight: FontWeight.w600)),
            const SizedBox(height: 6),
            SegmentedButton<String>(
              showSelectedIcon: false,
              segments: const [
                ButtonSegment(value: 'public', label: Text('Public')),
                ButtonSegment(value: 'pat', label: Text('Token (PAT)')),
                ButtonSegment(value: 'web', label: Text('Web sign-in')),
              ],
              selected: {_authMode},
              onSelectionChanged: _busy
                  ? null
                  : (v) => setState(() {
                      _authMode = v.single;
                      _error = null;
                    }),
            ),
            if (_authMode == 'pat') ...[
              const SizedBox(height: 10),
              TextField(
                controller: _tokenController,
                enabled: !_busy,
                obscureText: true,
                autocorrect: false,
                enableSuggestions: false,
                decoration: InputDecoration(
                  labelText: 'Personal Access Token',
                  hintText: editing && widget.existing?.authMode != 'public'
                      ? 'Leave blank to keep saved token'
                      : null,
                  suffixIcon: IconButton(
                    tooltip: 'Paste token',
                    onPressed: _busy ? null : () => _pasteInto(_tokenController),
                    icon: const Icon(Icons.content_paste, size: 18),
                  ),
                ),
              ),
              Align(
                alignment: Alignment.centerLeft,
                child: TextButton.icon(
                  onPressed: _busy ? null : () => _openBrowser(githubNewTokenUrl),
                  icon: const Icon(Icons.open_in_new, size: 16),
                  label: const Text('Generate on GitHub'),
                ),
              ),
            ] else if (_authMode == 'web') ...[
              const SizedBox(height: 10),
              Wrap(
                spacing: 8,
                runSpacing: 8,
                children: [
                  OutlinedButton.icon(
                    onPressed: _busy ? null : () => _openBrowser(githubNewTokenUrl),
                    icon: const Icon(Icons.open_in_browser),
                    label: const Text('Sign in on GitHub in browser'),
                  ),
                  TextButton.icon(
                    onPressed: _busy ? null : () => _pasteInto(_tokenController),
                    icon: const Icon(Icons.content_paste, size: 18),
                    label: const Text('Paste token from browser'),
                  ),
                ],
              ),
              if (_clientIdController.text.trim().isNotEmpty)
                Padding(
                  padding: const EdgeInsets.only(top: 8),
                  child: FilledButton.tonalIcon(
                    onPressed: _busy ? null : _startDeviceSignIn,
                    icon: const Icon(Icons.qr_code_2),
                    label: const Text('Start GitHub Device Flow'),
                  ),
                ),
              ExpansionTile(
                tilePadding: EdgeInsets.zero,
                title: const Text('GitHub OAuth App Client ID (optional)'),
                children: [
                  TextField(
                    controller: _clientIdController,
                    enabled: !_busy,
                    autocorrect: false,
                    decoration: const InputDecoration(labelText: 'OAuth Client ID'),
                  ),
                  if (_clientIdController.text.trim().isNotEmpty)
                    Align(
                      alignment: Alignment.centerLeft,
                      child: TextButton(
                        onPressed: _busy ? null : _startDeviceSignIn,
                        child: const Text('Start Device Flow'),
                      ),
                    ),
                ],
              ),
              if (_deviceCode != null) ...[
                const SizedBox(height: 8),
                SelectableText(
                  'Code: ${_deviceCode!.userCode}',
                  style: const TextStyle(fontSize: 18, fontWeight: FontWeight.w700),
                ),
              ],
              if (_webStatus != null)
                Padding(
                  padding: const EdgeInsets.only(top: 6),
                  child: Text(_webStatus!, style: const TextStyle(fontSize: 12)),
                ),
            ],
            if (_busy)
              const Padding(padding: EdgeInsets.only(top: 12), child: LinearProgressIndicator()),
            if (_error != null)
              Padding(
                padding: const EdgeInsets.only(top: 10),
                child: Text(_error!, style: TextStyle(color: Theme.of(context).colorScheme.error)),
              ),
          ],
        ),
      ),
    );
  }
}
