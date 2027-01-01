// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:file_picker/file_picker.dart';
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import '../mpc/lan_stub.dart' if (dart.library.io) '../mpc/lan_dialog.dart' as lan;
import '../mpc/mpc_picker_stub.dart'
    if (dart.library.io) '../mpc/mpc_picker_dialog.dart'
    as mpc_picker;
import '../mpc/mpc_remote_models.dart';
import '../mpc/mpc_remote_stub.dart'
    if (dart.library.io) '../mpc/mpc_remote_projects.dart'
    as remote_mpc;
import '../platform/platform_info.dart';
import '../state/ui_effect_cubit.dart';
import '../studio_theme.dart';
import 'sample_batch_dialog.dart';

/// Asks an open [RemoteToolsScreen] to show one project. Each request is a new
/// object, so asking for the same project again opens it again.
class SampleProjectRequest {
  SampleProjectRequest(this.endpoint, this.project);

  final String endpoint;
  final MpcRemoteProject project;
}

class RemoteToolsScreen extends StatefulWidget {
  const RemoteToolsScreen({
    super.key,
    this.initialEndpoint,
    this.standalone = false,
    this.embedded = false,
    this.openProject,
  });

  final SampleProjectRequest? openProject;

  final String? initialEndpoint;
  final bool standalone;
  final bool embedded;

  @override
  State<RemoteToolsScreen> createState() => _RemoteToolsScreenState();
}

class _RemoteToolsScreenState extends State<RemoteToolsScreen> {
  List<mpc_picker.MpcDeviceEntry> _devices = const [];
  String? _selectedEndpoint;
  bool _loadingDevices = true;
  bool _connecting = false;

  bool _loadingProjects = false;
  String? _projectsError;
  List<MpcRemoteProject> _projects = const [];
  String _projectQuery = '';
  MpcRemoteProject? _selectedProject;

  bool _loadingSamples = false;
  String? _samplesError;
  List<MpcRemoteSample> _samples = const [];
  String _sampleQuery = '';
  final Set<String> _selectedPaths = <String>{};
  int? _lastClickedIndex;
  Map<String, BatchItemOutcome> _lastOutcomes = const {};

  bool _exporting = false;
  BatchRunProgress? _exportProgress;
  BatchCancelToken? _exportCancelToken;

  @override
  void initState() {
    super.initState();
    _selectedEndpoint = widget.initialEndpoint?.trim().toLowerCase();
    lan.lanStatus.addListener(_onLanStatusChanged);
    unawaited(_refreshDevices(autoLoadProjects: true));
    if (widget.openProject case final request?) unawaited(_openProject(request.project));
  }

  @override
  void didUpdateWidget(covariant RemoteToolsScreen oldWidget) {
    super.didUpdateWidget(oldWidget);
    final request = widget.openProject;
    if (request != null && !identical(request, oldWidget.openProject)) {
      unawaited(_openProject(request.project));
    }
    final nextEndpoint = widget.initialEndpoint?.trim().toLowerCase();
    final prevEndpoint = oldWidget.initialEndpoint?.trim().toLowerCase();
    if (nextEndpoint != prevEndpoint && nextEndpoint != null) {
      setState(() {
        _selectedEndpoint = nextEndpoint;
        _projects = const [];
        _selectedProject = null;
        _samples = const [];
        _selectedPaths.clear();
        _lastOutcomes = const {};
        _projectsError = null;
        _samplesError = null;
      });
      unawaited(_refreshDevices(autoLoadProjects: true));
    }
  }

  @override
  void dispose() {
    lan.lanStatus.removeListener(_onLanStatusChanged);
    super.dispose();
  }

  void _onLanStatusChanged() {
    if (!mounted) return;
    unawaited(_refreshDevices(autoLoadProjects: _projects.isEmpty));
  }

  Future<void> _refreshDevices({bool autoLoadProjects = false}) async {
    if (!remote_mpc.remoteMpcSupported) {
      setState(() => _loadingDevices = false);
      return;
    }
    final entries = await mpc_picker.listMpcEntries();
    if (!mounted) return;

    String? nextSelected = _selectedEndpoint;
    if (nextSelected == null || !entries.any((e) => e.endpoint == nextSelected)) {
      final activeEndpoint = lan.lanStatus.value?.endpoint;
      nextSelected = entries.where((e) => e.endpoint == activeEndpoint).firstOrNull?.endpoint ??
          entries.where((e) => e.connected).firstOrNull?.endpoint ??
          entries.firstOrNull?.endpoint;
    }

    setState(() {
      _devices = entries;
      _selectedEndpoint = nextSelected;
      _loadingDevices = false;
    });

    if (autoLoadProjects && nextSelected != null) {
      final entry = entries.where((e) => e.endpoint == nextSelected).firstOrNull;
      if (entry != null && entry.connected) {
        await _loadProjects(entry.endpoint);
      }
    }
  }

  mpc_picker.MpcDeviceEntry? get _activeDeviceEntry {
    final endpoint = _selectedEndpoint;
    if (endpoint == null) return null;
    return _devices.where((e) => e.endpoint == endpoint).firstOrNull;
  }

  Future<void> _selectDevice(mpc_picker.MpcDeviceEntry entry) async {
    if (_connecting) return;
    setState(() {
      _selectedEndpoint = entry.endpoint;
      _projects = const [];
      _selectedProject = null;
      _samples = const [];
      _selectedPaths.clear();
      _lastOutcomes = const {};
      _projectsError = null;
      _samplesError = null;
    });

    if (!entry.connected) {
      setState(() => _connecting = true);
      try {
        final ok = await mpc_picker.connectMpcEntry(context, entry);
        if (!mounted) return;
        await _refreshDevices();
        if (!ok) return;
      } finally {
        if (mounted) setState(() => _connecting = false);
      }
    }
    await _loadProjects(entry.endpoint);
  }

  Future<void> _addMpc() async {
    final added = await mpc_picker.showAddMpcFlow(context);
    if (!mounted) return;
    if (added) {
      await _refreshDevices(autoLoadProjects: true);
    }
  }

  Future<void> _loadProjects(String endpoint) async {
    setState(() {
      _loadingProjects = true;
      _projectsError = null;
    });
    try {
      final projects = await remote_mpc.listMpcProjects(endpoint);
      if (!mounted || _selectedEndpoint != endpoint) return;
      setState(() {
        _projects = projects;
        _loadingProjects = false;
      });
    } catch (error) {
      if (!mounted || _selectedEndpoint != endpoint) return;
      setState(() {
        _projectsError = error.toString();
        _loadingProjects = false;
      });
    }
  }

  Future<void> _openProject(MpcRemoteProject project) async {
    final endpoint = _selectedEndpoint;
    if (endpoint == null) return;
    setState(() {
      _selectedProject = project;
      _loadingSamples = true;
      _samplesError = null;
      _samples = const [];
      _selectedPaths.clear();
      _lastClickedIndex = null;
      _lastOutcomes = const {};
      _sampleQuery = '';
    });
    try {
      final samples = await remote_mpc.listProjectSamples(endpoint, project);
      if (!mounted || _selectedProject?.xpjPath != project.xpjPath) return;
      setState(() {
        _samples = samples;
        _loadingSamples = false;
      });
    } catch (error) {
      if (!mounted || _selectedProject?.xpjPath != project.xpjPath) return;
      setState(() {
        _samplesError = error.toString();
        _loadingSamples = false;
      });
    }
  }

  List<MpcRemoteProject> get _filteredProjects {
    final q = _projectQuery.trim().toLowerCase();
    if (q.isEmpty) return _projects;
    return [
      for (final project in _projects)
        if (project.name.toLowerCase().contains(q) ||
            project.driveLabel.toLowerCase().contains(q))
          project,
    ];
  }

  List<MpcRemoteSample> get _filteredSamples {
    final q = _sampleQuery.trim().toLowerCase();
    if (q.isEmpty) return _samples;
    return [
      for (final sample in _samples)
        if (sample.relativePath.toLowerCase().contains(q)) sample,
    ];
  }

  List<MpcRemoteSample> get _selectedSamples => [
    for (final sample in _samples)
      if (_selectedPaths.contains(sample.remotePath)) sample,
  ];

  void _toggleSample(List<MpcRemoteSample> visible, int index, bool? next) {
    final sample = visible[index];
    final shift = HardwareKeyboard.instance.isShiftPressed;
    final shouldSelect = next ?? !_selectedPaths.contains(sample.remotePath);
    setState(() {
      if (shift && _lastClickedIndex != null && _lastClickedIndex! < visible.length) {
        final start = _lastClickedIndex! < index ? _lastClickedIndex! : index;
        final end = _lastClickedIndex! > index ? _lastClickedIndex! : index;
        for (var i = start; i <= end; i++) {
          if (shouldSelect) {
            _selectedPaths.add(visible[i].remotePath);
          } else {
            _selectedPaths.remove(visible[i].remotePath);
          }
        }
      } else {
        if (shouldSelect) {
          _selectedPaths.add(sample.remotePath);
        } else {
          _selectedPaths.remove(sample.remotePath);
        }
      }
      _lastClickedIndex = index;
    });
  }

  Future<void> _openBatchProcess() async {
    final endpoint = _selectedEndpoint;
    final project = _selectedProject;
    final selected = _selectedSamples;
    if (endpoint == null || project == null || selected.isEmpty) return;
    final result = await showSampleBatchProcessDialog(
      context,
      endpoint: endpoint,
      projectName: project.name,
      samples: selected,
    );
    if (!mounted || result == null) return;
    setState(() {
      _lastOutcomes = result.outcomes;
    });
    if (result.succeeded > 0) {
      showStudioSnackBar(
        context,
        'Processed ${result.succeeded} of ${result.total} samples'
        '${result.failed > 0 ? ' (${result.failed} errors)' : ''}.',
      );
    }
  }

  Future<void> _exportSamples() async {
    final endpoint = _selectedEndpoint;
    final project = _selectedProject;
    if (endpoint == null || project == null || _samples.isEmpty || _exporting) return;

    final targets = _selectedPaths.isNotEmpty ? _selectedSamples : _samples;
    String? destinationDir;
    if (isDesktop) {
      destinationDir = await FilePicker.platform.getDirectoryPath(
        dialogTitle: 'Choose export folder for ${project.name} WAVs',
      );
      if (destinationDir == null || !mounted) return;
    }

    final token = BatchCancelToken();
    setState(() {
      _exporting = true;
      _exportCancelToken = token;
      _exportProgress = BatchRunProgress(
        total: targets.length,
        completed: 0,
        succeeded: 0,
        skipped: 0,
        failed: 0,
        currentFile: targets.first.name,
        outcomes: const {},
      );
    });

    try {
      final result = await remote_mpc.exportProjectSamples(
        endpoint: endpoint,
        project: project,
        samples: targets,
        destinationDir: destinationDir,
        cancelToken: token,
        onProgress: (p) {
          if (mounted) setState(() => _exportProgress = p);
        },
      );
      if (!mounted) return;
      setState(() {
        _exporting = false;
        _exportProgress = null;
      });
      if (result.cancelled) {
        showStudioSnackBar(context, 'Export cancelled (${result.succeeded} saved).');
      } else {
        showStudioSnackBar(
          context,
          destinationDir != null
              ? 'Exported ${result.succeeded} WAVs to folder.'
              : 'Prepared ${result.succeeded} WAVs for sharing.',
        );
      }
    } catch (error) {
      if (!mounted) return;
      setState(() {
        _exporting = false;
        _exportProgress = null;
      });
      showStudioSnackBar(context, 'Export failed: $error');
    }
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    if (!remote_mpc.remoteMpcSupported) {
      return Center(
        child: ConstrainedBox(
          constraints: const BoxConstraints(maxWidth: 440),
          child: Padding(
            padding: EdgeInsets.all(tokens.spaceXl),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                Icon(Icons.router_outlined, size: 42, color: tokens.textMuted),
                SizedBox(height: tokens.spaceMd),
                Text('MPC Remote requires native app', style: tokens.title),
                SizedBox(height: tokens.spaceXs),
                Text(
                  'Batch sample processing and project WAV export connect to your MPC over LAN SSH '
                  'and are available on macOS, Windows, Linux, iOS, and Android.',
                  textAlign: TextAlign.center,
                  style: tokens.caption,
                ),
              ],
            ),
          ),
        ),
      );
    }

    final hideDeviceBar = widget.embedded && widget.initialEndpoint != null;
    final content = LayoutBuilder(
      builder: (context, bounds) {
        final wide = bounds.maxWidth >= 860;
        final hPad = bounds.maxWidth < 600 ? 16.0 : 32.0;

        return Center(
          child: ConstrainedBox(
            constraints: const BoxConstraints(maxWidth: 1384),
            child: Padding(
              padding: EdgeInsets.fromLTRB(hPad, widget.embedded ? 12 : 16, hPad, 20),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  if (!hideDeviceBar) ...[
                    _buildDeviceBar(tokens),
                    SizedBox(height: tokens.spaceMd),
                  ],
                  if (!widget.embedded) ...[
                    _buildToolSelector(tokens),
                    SizedBox(height: tokens.spaceMd),
                  ],
                  Expanded(
                    child: _buildWorkspace(tokens, wide: wide),
                  ),
                ],
              ),
            ),
          ),
        );
      },
    );

    if (!widget.standalone || widget.embedded) return content;

    final deviceTitle = _activeDeviceEntry?.displayTitle;
    return Scaffold(
      backgroundColor: Theme.of(context).colorScheme.surfaceContainerLow,
      appBar: AppBar(
        centerTitle: false,
        title: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            const Text('Projects & Samples', style: TextStyle(fontSize: 16, fontWeight: FontWeight.w700)),
            if (deviceTitle != null)
              Text(deviceTitle, style: tokens.caption),
          ],
        ),
      ),
      body: SafeArea(child: content),
    );
  }

  Widget _buildDeviceBar(StudioTokens tokens) {
    final active = _activeDeviceEntry;
    return Container(
      padding: EdgeInsets.symmetric(horizontal: tokens.spaceMd, vertical: tokens.spaceSm),
      decoration: BoxDecoration(
        color: tokens.surface2,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: tokens.borderSubtle),
      ),
      child: Wrap(
        spacing: tokens.spaceSm,
        runSpacing: tokens.spaceSm,
        crossAxisAlignment: WrapCrossAlignment.center,
        children: [
          Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Icon(Icons.speaker_group_outlined, size: 17, color: tokens.accent),
              SizedBox(width: tokens.spaceXs),
              Text('MPC Device:', style: tokens.bodyStrong),
            ],
          ),
          if (_loadingDevices)
            const SizedBox(
              width: 16,
              height: 16,
              child: CircularProgressIndicator(strokeWidth: 2),
            )
          else if (_devices.isEmpty)
            Text('No saved MPCs yet', style: tokens.caption)
          else
            for (final entry in _devices)
              ChoiceChip(
                avatar: Icon(
                  Icons.circle,
                  size: 9,
                  color: entry.connected ? tokens.success : tokens.textMuted,
                ),
                label: Text(entry.displayTitle),
                selected: entry.endpoint == _selectedEndpoint,
                onSelected: _connecting ? null : (_) => unawaited(_selectDevice(entry)),
              ),
          if (_connecting)
            Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                const SizedBox(
                  width: 14,
                  height: 14,
                  child: CircularProgressIndicator(strokeWidth: 2),
                ),
                SizedBox(width: tokens.spaceXs),
                Text('Connecting…', style: tokens.caption),
              ],
            ),
          OutlinedButton.icon(
            onPressed: _connecting ? null : () => unawaited(_addMpc()),
            style: OutlinedButton.styleFrom(
              minimumSize: const Size(0, 32),
              padding: const EdgeInsets.symmetric(horizontal: 10),
            ),
            icon: const Icon(Icons.add, size: 16),
            label: const Text('Add MPC'),
          ),
          if (active != null && active.connected)
            IconButton(
              tooltip: 'Reload projects',
              visualDensity: VisualDensity.compact,
              onPressed: _loadingProjects ? null : () => unawaited(_loadProjects(active.endpoint)),
              icon: const Icon(Icons.refresh, size: 18),
            ),
        ],
      ),
    );
  }

  Widget _buildToolSelector(StudioTokens tokens) {
    return Row(
      children: [
        ChoiceChip(
          avatar: const Icon(Icons.graphic_eq, size: 16),
          label: const Text('Sample Batch & Export'),
          selected: true,
          onSelected: (_) {},
        ),
      ],
    );
  }

  Widget _buildWorkspace(StudioTokens tokens, {required bool wide}) {
    final active = _activeDeviceEntry;
    if (active == null) {
      return _emptyPanel(
        tokens,
        icon: Icons.cable_outlined,
        title: 'Connect an Akai MPC',
        subtitle: 'Add or select an MPC device above to browse projects and batch-process WAVs.',
        action: FilledButton.icon(
          onPressed: () => unawaited(_addMpc()),
          icon: const Icon(Icons.add, size: 18),
          label: const Text('Connect MPC'),
        ),
      );
    }
    if (!active.connected) {
      return _emptyPanel(
        tokens,
        icon: Icons.link_off_outlined,
        title: '${active.displayTitle} is disconnected',
        subtitle: 'Connect to browse projects and samples on this MPC.',
        action: FilledButton.icon(
          onPressed: _connecting ? null : () => unawaited(_selectDevice(active)),
          icon: const Icon(Icons.power_settings_new, size: 18),
          label: const Text('Connect'),
        ),
      );
    }

    if (wide) {
      return Row(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          SizedBox(width: 310, child: _buildProjectsPane(tokens)),
          SizedBox(width: tokens.spaceMd),
          Expanded(child: _buildSamplesPane(tokens, showBack: false)),
        ],
      );
    }

    if (_selectedProject == null) {
      return _buildProjectsPane(tokens);
    }
    return _buildSamplesPane(tokens, showBack: true);
  }

  Widget _buildProjectsPane(StudioTokens tokens) {
    final filtered = _filteredProjects;
    return Container(
      decoration: BoxDecoration(
        color: tokens.surface1,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: tokens.borderSubtle),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Padding(
            padding: EdgeInsets.fromLTRB(tokens.spaceMd, tokens.spaceMd, tokens.spaceMd, tokens.spaceSm),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                Row(
                  children: [
                    Text('Projects on MPC', style: tokens.bodyStrong),
                    const Spacer(),
                    Text('${_projects.length}', style: tokens.caption),
                    if (widget.embedded && _selectedEndpoint != null) ...[
                      SizedBox(width: tokens.spaceXs),
                      IconButton(
                        tooltip: 'Reload projects',
                        visualDensity: VisualDensity.compact,
                        constraints: const BoxConstraints(minWidth: 28, minHeight: 28),
                        padding: EdgeInsets.zero,
                        onPressed: _loadingProjects
                            ? null
                            : () => unawaited(_loadProjects(_selectedEndpoint!)),
                        icon: const Icon(Icons.refresh, size: 17),
                      ),
                    ],
                  ],
                ),
                SizedBox(height: tokens.spaceSm),
                TextField(
                  decoration: const InputDecoration(
                    isDense: true,
                    prefixIcon: Icon(Icons.search, size: 18),
                    hintText: 'Filter projects…',
                    border: OutlineInputBorder(),
                    contentPadding: EdgeInsets.symmetric(horizontal: 10, vertical: 8),
                  ),
                  onChanged: (v) => setState(() => _projectQuery = v),
                ),
              ],
            ),
          ),
          Divider(height: 1, color: tokens.borderSubtle),
          Expanded(
            child: _loadingProjects
                ? const Center(child: CircularProgressIndicator())
                : _projectsError != null
                ? _errorBox(
                    tokens,
                    _projectsError!,
                    onRetry: () {
                      final ep = _selectedEndpoint;
                      if (ep != null) unawaited(_loadProjects(ep));
                    },
                  )
                : filtered.isEmpty
                ? Center(
                    child: Padding(
                      padding: EdgeInsets.all(tokens.spaceLg),
                      child: Text(
                        _projects.isEmpty
                            ? 'No .xpj projects with [ProjectData] found on mounted drives.'
                            : 'No matching projects.',
                        textAlign: TextAlign.center,
                        style: tokens.caption,
                      ),
                    ),
                  )
                : ListView.separated(
                    padding: EdgeInsets.all(tokens.spaceXs),
                    itemCount: filtered.length,
                    separatorBuilder: (_, _) => const SizedBox(height: 2),
                    itemBuilder: (_, i) {
                      final project = filtered[i];
                      final selected = _selectedProject?.xpjPath == project.xpjPath;
                      return ListTile(
                        dense: true,
                        selected: selected,
                        selectedTileColor: tokens.accent.withValues(alpha: 0.14),
                        shape: RoundedRectangleBorder(
                          borderRadius: BorderRadius.circular(tokens.radiusSm),
                        ),
                        title: Text(
                          project.name,
                          maxLines: 1,
                          overflow: TextOverflow.ellipsis,
                          style: tokens.bodyStrong,
                        ),
                        subtitle: Text(
                          '${project.driveLabel} · ${project.wavCount} WAVs',
                          style: tokens.caption,
                        ),
                        onTap: () => unawaited(_openProject(project)),
                      );
                    },
                  ),
          ),
        ],
      ),
    );
  }

  Widget _buildSamplesPane(StudioTokens tokens, {required bool showBack}) {
    final project = _selectedProject;
    if (project == null) {
      return _emptyPanel(
        tokens,
        icon: Icons.folder_open_outlined,
        title: 'Select a project',
        subtitle: 'Choose an MPC project on the left to view, batch-process, or export its WAVs.',
      );
    }

    final visible = _filteredSamples;
    final selectedCount = _selectedPaths.length;
    final exportCount = selectedCount > 0 ? selectedCount : _samples.length;

    return Container(
      decoration: BoxDecoration(
        color: tokens.surface1,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: tokens.borderSubtle),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Padding(
            padding: EdgeInsets.all(tokens.spaceMd),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                Row(
                  children: [
                    if (showBack) ...[
                      IconButton(
                        tooltip: 'Back to projects',
                        visualDensity: VisualDensity.compact,
                        onPressed: () => setState(() => _selectedProject = null),
                        icon: const Icon(Icons.arrow_back, size: 18),
                      ),
                      SizedBox(width: tokens.spaceXs),
                    ],
                    Expanded(
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Text(
                            project.name,
                            maxLines: 1,
                            overflow: TextOverflow.ellipsis,
                            style: tokens.title,
                          ),
                          Text(
                            '${project.driveLabel} · ${_samples.length} WAVs · $selectedCount selected',
                            style: tokens.caption,
                          ),
                        ],
                      ),
                    ),
                    SizedBox(width: tokens.spaceSm),
                    OutlinedButton.icon(
                      onPressed: _samples.isEmpty || _exporting ? null : () => unawaited(_exportSamples()),
                      icon: const Icon(Icons.download_outlined, size: 17),
                      label: Text('Export ($exportCount)'),
                    ),
                    SizedBox(width: tokens.spaceSm),
                    FilledButton.icon(
                      onPressed: selectedCount == 0 || _exporting
                          ? null
                          : () => unawaited(_openBatchProcess()),
                      icon: const Icon(Icons.tune, size: 17),
                      label: const Text('Process…'),
                    ),
                  ],
                ),
                SizedBox(height: tokens.spaceSm),
                Row(
                  children: [
                    Expanded(
                      child: TextField(
                        decoration: const InputDecoration(
                          isDense: true,
                          prefixIcon: Icon(Icons.search, size: 18),
                          hintText: 'Filter samples…',
                          border: OutlineInputBorder(),
                          contentPadding: EdgeInsets.symmetric(horizontal: 10, vertical: 8),
                        ),
                        onChanged: (v) => setState(() => _sampleQuery = v),
                      ),
                    ),
                    SizedBox(width: tokens.spaceSm),
                    TextButton(
                      onPressed: visible.isEmpty
                          ? null
                          : () => setState(() {
                              for (final s in visible) {
                                _selectedPaths.add(s.remotePath);
                              }
                            }),
                      child: const Text('Select all'),
                    ),
                    TextButton(
                      onPressed: _selectedPaths.isEmpty
                          ? null
                          : () => setState(() => _selectedPaths.clear()),
                      child: const Text('Clear'),
                    ),
                  ],
                ),
                if (_exporting && _exportProgress != null) ...[
                  SizedBox(height: tokens.spaceSm),
                  LinearProgressIndicator(value: _exportProgress!.fraction),
                  SizedBox(height: tokens.spaceXs),
                  Row(
                    children: [
                      Expanded(
                        child: Text(
                          'Exporting ${_exportProgress!.completed} / ${_exportProgress!.total}'
                          '${_exportProgress!.currentFile != null ? ' · ${_exportProgress!.currentFile}' : ''}',
                          maxLines: 1,
                          overflow: TextOverflow.ellipsis,
                          style: tokens.caption,
                        ),
                      ),
                      TextButton(
                        onPressed: () => _exportCancelToken?.cancel(),
                        child: const Text('Cancel'),
                      ),
                    ],
                  ),
                ],
              ],
            ),
          ),
          Divider(height: 1, color: tokens.borderSubtle),
          Expanded(
            child: _loadingSamples
                ? const Center(child: CircularProgressIndicator())
                : _samplesError != null
                ? _errorBox(
                    tokens,
                    _samplesError!,
                    onRetry: () => unawaited(_openProject(project)),
                  )
                : visible.isEmpty
                ? Center(
                    child: Text(
                      _samples.isEmpty
                          ? 'No WAV files found in this project.'
                          : 'No matching samples.',
                      style: tokens.caption,
                    ),
                  )
                : ListView.separated(
                    itemCount: visible.length,
                    separatorBuilder: (_, _) => Divider(height: 1, color: tokens.borderSubtle),
                    itemBuilder: (_, i) {
                      final sample = visible[i];
                      final checked = _selectedPaths.contains(sample.remotePath);
                      final outcome = _lastOutcomes[sample.remotePath];
                      return CheckboxListTile(
                        dense: true,
                        controlAffinity: ListTileControlAffinity.leading,
                        value: checked,
                        onChanged: (next) => _toggleSample(visible, i, next),
                        title: Text(
                          sample.relativePath,
                          maxLines: 1,
                          overflow: TextOverflow.ellipsis,
                          style: tokens.body,
                        ),
                        subtitle: Text(_formatBytes(sample.sizeBytes), style: tokens.caption),
                        secondary: outcome == null ? null : _OutcomeBadge(outcome: outcome),
                      );
                    },
                  ),
          ),
        ],
      ),
    );
  }

  Widget _emptyPanel(
    StudioTokens tokens, {
    required IconData icon,
    required String title,
    required String subtitle,
    Widget? action,
  }) {
    return Container(
      decoration: BoxDecoration(
        color: tokens.surface1,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: tokens.borderSubtle),
      ),
      child: Center(
        child: ConstrainedBox(
          constraints: const BoxConstraints(maxWidth: 380),
          child: Padding(
            padding: EdgeInsets.all(tokens.spaceXl),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                Icon(icon, size: 38, color: tokens.textMuted),
                SizedBox(height: tokens.spaceMd),
                Text(title, textAlign: TextAlign.center, style: tokens.title),
                SizedBox(height: tokens.spaceXs),
                Text(subtitle, textAlign: TextAlign.center, style: tokens.caption),
                if (action != null) ...[
                  SizedBox(height: tokens.spaceLg),
                  action,
                ],
              ],
            ),
          ),
        ),
      ),
    );
  }

  Widget _errorBox(StudioTokens tokens, String message, {required VoidCallback onRetry}) {
    return Center(
      child: Padding(
        padding: EdgeInsets.all(tokens.spaceLg),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            Text(message, textAlign: TextAlign.center, style: tokens.body.copyWith(color: tokens.danger)),
            SizedBox(height: tokens.spaceSm),
            OutlinedButton.icon(
              onPressed: onRetry,
              icon: const Icon(Icons.refresh, size: 16),
              label: const Text('Retry'),
            ),
          ],
        ),
      ),
    );
  }
}

class _OutcomeBadge extends StatelessWidget {
  const _OutcomeBadge({required this.outcome});

  final BatchItemOutcome outcome;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final (icon, color) = switch (outcome.status) {
      BatchItemStatus.done => (Icons.check_circle_outline, tokens.success),
      BatchItemStatus.skipped => (Icons.remove_circle_outline, tokens.textSecondary),
      BatchItemStatus.error => (Icons.error_outline, tokens.danger),
      BatchItemStatus.running => (Icons.hourglass_top, tokens.accent),
      BatchItemStatus.pending => (Icons.circle_outlined, tokens.textMuted),
    };

    return Tooltip(
      message: outcome.message,
      child: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          Icon(icon, size: 16, color: color),
          const SizedBox(width: 4),
          ConstrainedBox(
            constraints: const BoxConstraints(maxWidth: 180),
            child: Text(
              outcome.message,
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
              style: tokens.caption.copyWith(color: color),
            ),
          ),
        ],
      ),
    );
  }
}

String _formatBytes(int bytes) {
  if (bytes < 1024) return '$bytes B';
  if (bytes < 1024 * 1024) return '${(bytes / 1024).toStringAsFixed(1)} KB';
  return '${(bytes / (1024 * 1024)).toStringAsFixed(2)} MB';
}
