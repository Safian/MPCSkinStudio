// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:file_picker/file_picker.dart';
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import '../core/studio_log.dart';
import '../core/wav_processor.dart';
import '../core/wav_summary.dart';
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
import '../widgets/page_header.dart';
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
    this.deviceTitle,
    this.headerActions = const [],
  });

  final SampleProjectRequest? openProject;

  /// Embedded in the shell the screen draws its own page header.
  final String? deviceTitle;
  final List<Widget> headerActions;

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
  /// One search over project and sample names.
  final TextEditingController _searchController = TextEditingController();
  MpcRemoteProject? _selectedProject;

  bool _loadingSamples = false;
  String? _samplesError;
  List<MpcRemoteSample> _samples = const [];
  final Set<String> _selectedPaths = <String>{};
  /// Length and root note by path; `null` for a file that could not be read.
  final Map<String, WavSummary?> _summaries = {};
  int _summaryRun = 0;
  bool _processing = false;
  final GlobalKey _panelKey = GlobalKey();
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
    _searchController.dispose();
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
    if (endpoint == null || _processing) return;
    _summaryRun++;
    setState(() {
      _summaries.clear();
      _selectedProject = project;
      _loadingSamples = true;
      _samplesError = null;
      _samples = const [];
      _selectedPaths.clear();
      _lastClickedIndex = null;
      _lastOutcomes = const {};
    });
    try {
      final samples = await remote_mpc.listProjectSamples(endpoint, project);
      if (!mounted || _selectedProject?.xpjPath != project.xpjPath) return;
      setState(() {
        _samples = samples;
        _loadingSamples = false;
      });
      unawaited(_loadSummaries(endpoint));
    } catch (error) {
      if (!mounted || _selectedProject?.xpjPath != project.xpjPath) return;
      setState(() {
        _samplesError = error.toString();
        _loadingSamples = false;
      });
    }
  }

  /// Reads the missing lengths and root notes one file at a time.
  Future<void> _loadSummaries(String endpoint) async {
    final run = ++_summaryRun;
    for (final sample in List.of(_samples)) {
      if (_summaries.containsKey(sample.remotePath)) continue;
      WavSummary? summary;
      try {
        summary = await remote_mpc.readMpcSampleSummary(endpoint, sample);
      } catch (error) {
        StudioLog.warn('remote', 'Sample header could not be read: $error');
      }
      if (!mounted || run != _summaryRun) return;
      setState(() => _summaries[sample.remotePath] = summary);
    }
  }

  /// Lists the project again after a run, keeping the selection and results.
  Future<void> _afterProcessing(BatchRunProgress result) async {
    final endpoint = _selectedEndpoint;
    final project = _selectedProject;
    setState(() => _lastOutcomes = result.outcomes);
    if (endpoint == null || project == null || result.succeeded == 0) return;
    showStudioSnackBar(
      context,
      'Processed ${result.succeeded} of ${result.total} samples'
      '${result.failed > 0 ? ' (${result.failed} errors)' : ''}.',
    );
    try {
      final samples = await remote_mpc.listProjectSamples(endpoint, project);
      if (!mounted || _selectedProject?.xpjPath != project.xpjPath) return;
      setState(() {
        _samples = samples;
        for (final path in result.outcomes.keys) {
          _summaries.remove(path);
        }
      });
      unawaited(_loadSummaries(endpoint));
    } catch (error) {
      StudioLog.warn('remote', 'Samples could not be listed again: $error');
    }
  }

  String get _query => _searchController.text.trim().toLowerCase();

  List<MpcRemoteProject> get _filteredProjects {
    final q = _query;
    if (q.isEmpty) return _projects;
    return [
      for (final project in _projects)
        if (project.name.toLowerCase().contains(q) ||
            project.driveLabel.toLowerCase().contains(q) ||
            project.xpjPath == _selectedProject?.xpjPath)
          project,
    ];
  }

  List<MpcRemoteSample> get _filteredSamples {
    final q = _query;
    // A query that names the open project keeps all of its samples.
    if (q.isEmpty || (_selectedProject?.name.toLowerCase().contains(q) ?? false)) return _samples;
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
    if (_processing) return;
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
    final active = _activeDeviceEntry;
    final searchInHeader = widget.embedded && MediaQuery.sizeOf(context).width >= 720;
    final content = Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (widget.embedded)
          PageHeader(
            title: 'Samples',
            chip: widget.deviceTitle ?? active?.displayTitle,
            chipColor: active?.connected ?? false ? tokens.success : null,
            actions: [
              if (searchInHeader) SizedBox(width: 240, child: _buildSearchField()),
              ...widget.headerActions,
            ],
          ),
        if (!hideDeviceBar)
          Padding(
            padding: EdgeInsets.all(tokens.spaceMd),
            child: _buildDeviceBar(tokens),
          ),
        Expanded(child: _buildWorkspace(tokens, searchInHeader: searchInHeader)),
      ],
    );

    if (!widget.standalone || widget.embedded) return content;

    final deviceTitle = active?.displayTitle;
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

  Widget _buildSearchField() => TextField(
    controller: _searchController,
    decoration: const InputDecoration(hintText: 'Search projects and samples'),
    onChanged: (_) => setState(() {}),
  );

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

  Widget _buildWorkspace(StudioTokens tokens, {required bool searchInHeader}) {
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

    return LayoutBuilder(
      builder: (context, bounds) {
        final phone = bounds.maxWidth < 600;
        final processColumn = bounds.maxWidth >= 860;
        final divider = VerticalDivider(width: 1, color: tokens.borderSubtle);
        final search = searchInHeader
            ? null
            : Padding(
                padding: EdgeInsets.fromLTRB(tokens.spaceLg, 0, tokens.spaceLg, tokens.spaceSm),
                child: _buildSearchField(),
              );
        if (phone && _selectedProject == null) {
          return Column(
            children: [
              ?search,
              Expanded(child: _buildProjectsPane(tokens)),
            ],
          );
        }

        final selected = _selectedSamples;
        final panel = selected.isEmpty || _selectedEndpoint == null
            ? null
            : SampleProcessPanel(
                key: _panelKey,
                endpoint: _selectedEndpoint!,
                samples: selected,
                fill: processColumn,
                phone: phone,
                onRunningChanged: (running) {
                  if (mounted) setState(() => _processing = running);
                },
                onFinished: (result) => unawaited(_afterProcessing(result)),
              );
        final samples = _buildSamplesPane(tokens, phone: phone);

        if (processColumn) {
          return Row(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              SizedBox(width: 220, child: _buildProjectsPane(tokens)),
              divider,
              Expanded(child: samples),
              divider,
              SizedBox(
                width: 304,
                child: Padding(
                  padding: EdgeInsets.all(tokens.spaceLg),
                  child:
                      panel ??
                      Text('Select samples to process them.', style: tokens.caption),
                ),
              ),
            ],
          );
        }

        final table = Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            if (phone) _buildProjectPicker(tokens),
            ?search,
            Expanded(child: samples),
            if (panel != null)
              ConstrainedBox(
                constraints: BoxConstraints(maxHeight: bounds.maxHeight * 0.65),
                child: Material(
                  color: tokens.surface2,
                  shape: RoundedRectangleBorder(
                    side: BorderSide(color: tokens.borderSubtle),
                    borderRadius: BorderRadius.vertical(top: Radius.circular(tokens.radiusSheet)),
                  ),
                  child: Padding(padding: EdgeInsets.all(tokens.spaceLg), child: panel),
                ),
              ),
          ],
        );
        if (phone) return table;
        return Row(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            SizedBox(width: 200, child: _buildProjectsPane(tokens)),
            divider,
            Expanded(child: table),
          ],
        );
      },
    );
  }

  Widget _buildProjectPicker(StudioTokens tokens) => Padding(
    padding: EdgeInsets.fromLTRB(tokens.spaceLg, 0, tokens.spaceLg, tokens.spaceSm),
    child: Align(
      alignment: Alignment.centerRight,
      child: OutlinedButton.icon(
        onPressed: _processing
            ? null
            : () => unawaited(
                showModalBottomSheet<void>(
                  context: context,
                  showDragHandle: true,
                  builder: (sheet) => _buildProjectsPane(
                    tokens,
                    projects: _projects,
                    onPicked: () => Navigator.of(sheet).pop(),
                  ),
                ),
              ),
        iconAlignment: IconAlignment.end,
        icon: const Icon(Icons.arrow_drop_down, size: 18),
        label: Text(_selectedProject?.name ?? '', maxLines: 1, overflow: TextOverflow.ellipsis),
      ),
    ),
  );

  Widget _buildProjectsPane(
    StudioTokens tokens, {
    List<MpcRemoteProject>? projects,
    VoidCallback? onPicked,
  }) {
    final filtered = projects ?? _filteredProjects;
    final severalDrives = _projects.map((p) => p.driveLabel).toSet().length > 1;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Padding(
          padding: EdgeInsets.fromLTRB(14, tokens.spaceSm, tokens.spaceSm, tokens.spaceXs),
          child: Row(
            children: [
              Expanded(
                child: Text(
                  'PROJECTS ON THE MPC',
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  style: tokens.sectionHeader,
                ),
              ),
              if (_selectedEndpoint != null)
                IconButton(
                  tooltip: 'Reload projects',
                  visualDensity: VisualDensity.compact,
                  onPressed: _loadingProjects
                      ? null
                      : () => unawaited(_loadProjects(_selectedEndpoint!)),
                  icon: const Icon(Icons.refresh, size: 17),
                ),
            ],
          ),
        ),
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
                  itemCount: filtered.length,
                  separatorBuilder: (_, _) => Divider(height: 1, color: tokens.borderSubtle),
                  itemBuilder: (_, i) {
                    final project = filtered[i];
                    return Material(
                      type: MaterialType.transparency,
                      child: ListTile(
                        selected: _selectedProject?.xpjPath == project.xpjPath,
                        selectedTileColor: tokens.accentSoft,
                        selectedColor: tokens.textPrimary,
                        shape: const RoundedRectangleBorder(),
                        title: Text(project.name, maxLines: 1, overflow: TextOverflow.ellipsis),
                        subtitle: severalDrives ? Text(project.driveLabel) : null,
                        trailing: Text('${project.wavCount}', style: tokens.caption),
                        onTap: _processing
                            ? null
                            : () {
                                onPicked?.call();
                                unawaited(_openProject(project));
                              },
                      ),
                    );
                  },
                ),
        ),
      ],
    );
  }

  Widget _buildSamplesPane(StudioTokens tokens, {required bool phone}) {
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

    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Padding(
          padding: EdgeInsets.symmetric(horizontal: tokens.spaceMd, vertical: tokens.spaceXs),
          child: Wrap(
            alignment: WrapAlignment.spaceBetween,
            crossAxisAlignment: WrapCrossAlignment.center,
            children: [
              Text('${_samples.length} WAVs · $selectedCount selected', style: tokens.caption),
              Wrap(
                crossAxisAlignment: WrapCrossAlignment.center,
                children: [
                  TextButton(
                    onPressed: visible.isEmpty || _processing
                        ? null
                        : () => setState(
                            () => _selectedPaths.addAll([for (final s in visible) s.remotePath]),
                          ),
                    child: const Text('Select all'),
                  ),
                  TextButton(
                    onPressed: _selectedPaths.isEmpty || _processing
                        ? null
                        : () => setState(_selectedPaths.clear),
                    child: const Text('Clear'),
                  ),
                  TextButton.icon(
                    onPressed: _samples.isEmpty || _exporting || _processing
                        ? null
                        : () => unawaited(_exportSamples()),
                    icon: const Icon(Icons.download_outlined, size: 16),
                    label: Text('Export ($exportCount)'),
                  ),
                ],
              ),
            ],
          ),
        ),
        if (_exporting && _exportProgress != null)
          Padding(
            padding: EdgeInsets.symmetric(horizontal: tokens.spaceMd),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                LinearProgressIndicator(value: _exportProgress!.fraction),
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
                    _samples.isEmpty ? 'No WAV files found in this project.' : 'No matching samples.',
                    style: tokens.caption,
                  ),
                )
              : LayoutBuilder(
                  builder: (context, bounds) {
                    final showSize = !phone && bounds.maxWidth >= 480;
                    return Column(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        if (!phone) ...[
                          Padding(
                            padding: const EdgeInsets.fromLTRB(52, 8, 12, 8),
                            child: Row(
                              children: [
                                Expanded(child: Text('SAMPLE', style: tokens.sectionHeader)),
                                _cell(Text('LENGTH', style: tokens.sectionHeader), 64),
                                _cell(Text('ROOT', style: tokens.sectionHeader), 48),
                                if (showSize) _cell(Text('SIZE', style: tokens.sectionHeader), 76),
                              ],
                            ),
                          ),
                          Divider(height: 1, color: tokens.borderSubtle),
                        ],
                        Expanded(
                          child: ListView.separated(
                            itemCount: visible.length,
                            separatorBuilder: (_, _) =>
                                Divider(height: 1, color: tokens.borderSubtle),
                            itemBuilder: (_, i) =>
                                _buildSampleRow(tokens, visible, i, phone: phone, showSize: showSize),
                          ),
                        ),
                      ],
                    );
                  },
                ),
        ),
      ],
    );
  }

  Widget _cell(Widget child, double width) => SizedBox(width: width, child: child);

  Widget _buildSampleRow(
    StudioTokens tokens,
    List<MpcRemoteSample> visible,
    int index, {
    required bool phone,
    required bool showSize,
  }) {
    final sample = visible[index];
    final checked = _selectedPaths.contains(sample.remotePath);
    final outcome = _lastOutcomes[sample.remotePath];
    final summary = _summaries[sample.remotePath];
    final length = summary == null ? '' : '${summary.seconds.toStringAsFixed(1)} s';
    final note = summary?.rootNote;
    final root = note == null ? '' : midiNoteLabel(note).split(' ').first;
    return Material(
      color: checked ? tokens.accentSoft : Colors.transparent,
      child: InkWell(
        onTap: () => _toggleSample(visible, index, null),
        child: Padding(
          padding: const EdgeInsets.fromLTRB(8, 2, 12, 2),
          child: Row(
            children: [
              Checkbox(value: checked, onChanged: (next) => _toggleSample(visible, index, next)),
              const SizedBox(width: 4),
              Expanded(
                child: Text(
                  sample.relativePath.replaceFirst(RegExp(r'\.wav$', caseSensitive: false), ''),
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  style: tokens.body,
                ),
              ),
              if (outcome != null) ...[_OutcomeBadge(outcome: outcome), const SizedBox(width: 8)],
              if (phone)
                Text(
                  [length, root].where((s) => s.isNotEmpty).join(' · '),
                  style: tokens.caption,
                )
              else ...[
                _cell(Text(length, style: tokens.caption), 64),
                _cell(Text(root, style: tokens.caption), 48),
                if (showSize) _cell(Text(_formatBytes(sample.sizeBytes), style: tokens.caption), 76),
              ],
            ],
          ),
        ),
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
