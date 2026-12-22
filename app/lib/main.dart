// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'number_selection.dart';

import 'parameter_settings.dart';

import 'dart:async' show Timer, unawaited;

import 'package:flutter/foundation.dart' show debugPrint, kIsWeb;

import 'dart:convert' show jsonDecode, utf8;

import 'control_replacement.dart';

import 'dart:math' as math;

import 'package:file_picker/file_picker.dart';
import 'package:material_ui/material_ui.dart';
import 'package:flutter/services.dart';
import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:path/path.dart' as p;

import 'state/appearance_cubit.dart';
import 'state/busy_cubit.dart';
import 'state/document_providers.dart';
import 'state/mpc_session_cubit.dart';
import 'state/project_library_cubit.dart';
import 'state/ui_effect_cubit.dart';
import 'state/workspace_layout_cubit.dart';
import 'widgets/studio_loader_overlay.dart';

import 'core/skin_structure.dart' show fontNames, fontStyles;
import 'component_inspector.dart';
import 'label_layout.dart' show nativeLabelPosition;
import 'component_background.dart';
import 'metal_dial.dart';
import 'wave_strip.dart';
import 'place_panel.dart';
import 'canvas.dart';
import 'catalogue_panel.dart';
import 'geometry.dart';
import 'palette_editor.dart';
import 'inspector_colour.dart';
import 'document.dart';
import 'parameter_editor.dart';
import 'tool_bridge.dart';
import 'ai_assistant.dart';
import 'agent_dictation.dart';
import 'ai_connection.dart';
import 'ai_screen_element.dart';
import 'platform/apple_agent.dart';
import 'generic_inspector.dart';
import 'artwork_repair.dart';
import 'asset_manager.dart';
import 'generic_dashboard.dart';
import 'projects.dart';
import 'core/skin_core.dart' show SdkKit;
import 'core/parameter_catalogue.dart';
import 'platform/bridge_factory.dart';
import 'platform/platform_info.dart';
import 'platform/skin_store_default.dart';

import 'mpc/xl_touch_route.dart';
import 'core/plugin_export.dart';
import 'mpc/lan_stub.dart' if (dart.library.io) 'mpc/lan_dialog.dart' as lan;
import 'issue_report.dart';
import 'diagnostic_log_dialog.dart';
import 'platform/project_share.dart';
import 'project_export_dialog.dart';
import 'display_names.dart';
import 'qlink_selection.dart';
import 'studio_theme.dart';

import 'inspector_panel.dart';
import 'navigator_panel.dart';
import 'mobile_panels.dart';
import 'qlink_panel.dart';

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();
  final store = await openDefaultStore();

  final kit = SdkKit.parse(await rootBundle.loadString('assets/sdk_widgets.json'));
  final appearancePath = p.posix.join(storeRoot(), 'studio-appearance.txt');
  var dark = false;
  try {
    final saved = await store.read(appearancePath);
    dark = saved != null && utf8.decode(saved).trim() == 'dark';
  } catch (error) {
    debugPrint('Could not read the Studio appearance: $error');
  }
  runApp(
    ProviderScope(
      overrides: [bridgeProvider.overrideWithValue(createBridge(store, kit))],
      child: StudioApp(
        dark: dark,
        saveAppearance: (dark) => store.write(appearancePath, utf8.encode(dark ? 'dark' : 'light')),
      ),
    ),
  );
}

class StudioApp extends ConsumerStatefulWidget {
  const StudioApp({super.key, this.dark = false, this.saveAppearance});
  final bool dark;
  final Future<void> Function(bool)? saveAppearance;
  @override
  ConsumerState<StudioApp> createState() => _StudioAppState();
}

class _StudioAppState extends ConsumerState<StudioApp> with WidgetsBindingObserver {
  late final AppearanceCubit _appearanceCubit = AppearanceCubit(
    initialDark: widget.dark,
    saveAppearance: widget.saveAppearance,
  );

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addObserver(this);
    unawaited(lan.reconnectLastMpc());
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    if (state == AppLifecycleState.resumed) {
      unawaited(refreshAppleAgent());
      unawaited(lan.reconnectLastMpc());
    }
  }

  @override
  void dispose() {
    WidgetsBinding.instance.removeObserver(this);
    _appearanceCubit.close();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final busyCubit = ref.watch(busyCubitProvider);
    final effectCubit = ref.watch(uiEffectCubitProvider);
    final layoutCubit = ref.watch(workspaceLayoutCubitProvider);
    final mpcCubit = ref.watch(mpcSessionCubitProvider);
    final bridge = ref.watch(bridgeProvider);
    final orchestrator = ref.watch(orchestratorProvider);

    return MultiBlocProvider(
      providers: [
        BlocProvider<BusyCubit>.value(value: busyCubit),
        BlocProvider<UiEffectCubit>.value(value: effectCubit),
        BlocProvider<AppearanceCubit>.value(value: _appearanceCubit),
        BlocProvider<WorkspaceLayoutCubit>.value(value: layoutCubit),
        BlocProvider<MpcSessionCubit>.value(value: mpcCubit),
        BlocProvider<ProjectLibraryCubit>(
          create: (_) => ProjectLibraryCubit(
            bridge: bridge,
            storePath: projectStore,
            orchestrator: orchestrator,
            effects: effectCubit,
          ),
        ),
      ],
      child: BlocBuilder<AppearanceCubit, AppearanceState>(
        builder: (context, appearance) => StudioAppearance(
          dark: appearance.dark,
          onToggle: _appearanceCubit.toggle,
          child: MaterialApp(
            title: 'MPC Skin Studio',
            debugShowCheckedModeBanner: false,
            theme: studioTheme(Brightness.light),
            darkTheme: studioTheme(Brightness.dark),
            themeMode: appearance.dark ? ThemeMode.dark : ThemeMode.light,
            builder: (_, child) => UiEffectListener(
              child: StudioLoaderOverlay(
                child: RepaintBoundary(key: issueScreenshotKey, child: child),
              ),
            ),
            home: const ProjectsScreen(),
          ),
        ),
      ),
    );
  }
}

class Workspace extends ConsumerStatefulWidget {
  const Workspace({super.key});
  @override
  ConsumerState<Workspace> createState() => _WorkspaceState();
}

class _WorkspaceState extends ConsumerState<Workspace> with WidgetsBindingObserver {
  bool _closing = false;
  bool _retryOnResume = false;
  bool _landscapeHud = false;
  Timer? _landscapeHudTimer;
  VoidCallback? _stopVoiceLabels;
  String? _lastMpcEndpoint;

  void _toggleLandscapeHud([bool? show]) {
    _landscapeHudTimer?.cancel();
    final next = show ?? !_landscapeHud;
    setState(() => _landscapeHud = next);
    if (next) {
      _landscapeHudTimer = Timer(const Duration(seconds: 4), () {
        if (mounted && _landscapeHud) setState(() => _landscapeHud = false);
      });
    }
  }

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addObserver(this);
    lan.lanStatus.addListener(_checkMpcLink);
    WidgetsBinding.instance.addPostFrameCallback((_) => _checkMpcLink());
    if (supportsAppleAgent) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (mounted) _stopVoiceLabels = listenForVoiceLabel(_reviewVoiceLabel);
      });
    }
  }

  void _checkMpcLink() {
    if (!mounted || _closing || ModalRoute.of(context)?.isCurrent != true) return;
    final endpoint = lan.lanStatus.value?.endpoint;
    if (_lastMpcEndpoint == endpoint) return;
    _lastMpcEndpoint = endpoint;
    if (endpoint != null) unawaited(lan.reconcileMpcProject(context, ref.read(documentProvider)));
  }

  Future<void> _reviewVoiceLabel(String text) async {
    if (!mounted || _closing || ModalRoute.of(context)?.isActive != true) return;
    final doc = ref.read(documentProvider);
    try {
      if (doc.busy) {
        throw const BridgeException('Wait for the edit to finish, then ask Siri again.');
      }
      final element = AiScreenElement.voiceLabel(doc, text);
      final approval = await showDialog<bool>(
        context: context,
        builder: (dialog) => AlertDialog(
          title: const Text('Review Siri label'),
          content: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text('Screen: ${doc.screen?['name'] ?? 'Current screen'}'),
              const SizedBox(height: 8),
              SelectableText(element.title),
            ],
          ),
          actions: [
            TextButton(onPressed: () => Navigator.pop(dialog, false), child: const Text('Cancel')),
            FilledButton(
              onPressed: () => Navigator.pop(dialog, true),
              child: const Text('Add label'),
            ),
          ],
        ),
      );
      if (!mounted || _closing || approval != true) return;
      if (doc.busy ||
          !identical(doc.projection, element.projection) ||
          !canPlaceAgentElement(doc)) {
        throw const BridgeException('The screen changed. Ask Siri again on the intended screen.');
      }
      await doc.placeElements([element.part]);
    } on BridgeException catch (error) {
      if (mounted) {
        ScaffoldMessenger.of(context).showSnackBar(SnackBar(content: Text(error.message)));
      }
    }
  }

  @override
  void dispose() {
    _landscapeHudTimer?.cancel();
    lan.lanStatus.removeListener(_checkMpcLink);
    _stopVoiceLabels?.call();
    WidgetsBinding.instance.removeObserver(this);
    super.dispose();
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    if (!mounted || isDesktop || _closing) return;
    final doc = ref.read(documentProvider);
    if (doc.activeProject == null) return;
    // A normal edit already saves as part of the document transaction.
    // Avoid starting a second write while that transaction is still active.
    if (state == AppLifecycleState.hidden) {
      _retryOnResume = doc.busy || doc.needsSave;
      if (!doc.busy && doc.needsSave) unawaited(doc.retryAutosave());
    } else if (state == AppLifecycleState.resumed && _retryOnResume) {
      _retryOnResume = false;
      if (!doc.busy && doc.needsSave) unawaited(doc.retryAutosave());
    }
  }

  Future<void> _save(StudioDocument doc) async {
    if (doc.activeProject == null || doc.busy) return;
    if (doc.needsSave) await doc.retryAutosave();
    if (!mounted || doc.needsSave || doc.error != null || doc.activeProject == null) return;
    ref.read(uiEffectCubitProvider).showSnackBar(
      kIsWeb ? 'Applied changes saved in this browser.' : 'Applied changes saved on this device.',
      duration: const Duration(seconds: 2),
    );
  }

  bool sidebar = true, inspector = true, problems = false;
  Future<void> _open(StudioDocument doc, {bool genericMode = false}) async {
    if (doc.needsSave) {
      final proceed = await showDialog<bool>(
        context: context,
        builder: (c) => AlertDialog(
          title: const Text('Open another document?'),
          content: const Text(
            'Current edits are stored in a temporary snapshot. Export them first if needed.',
          ),
          actions: [
            TextButton(onPressed: () => Navigator.pop(c, false), child: const Text('Cancel')),
            FilledButton(onPressed: () => Navigator.pop(c, true), child: const Text('Continue')),
          ],
        ),
      );
      if (proceed != true || !mounted) return;
    }
    try {
      final directory = await FilePicker.platform.getDirectoryPath(
        dialogTitle: genericMode ? 'Open generic MPC draft' : 'Open native skin folder',
      );
      if (directory == null || !mounted) return;
      if (genericMode) {
        final info = await doc.bridge.call('inspectGeneric', {'source': directory}) as Json;
        if (!mounted) return;
        if ((info['assets'] as List).any((a) => a['available'] != true)) {
          final plan = await doc.bridge.call('repairArtworkPlan', {
            'adapter': 'generic',
            'source': directory,
          }) as Json;
          if (!mounted) return;
          final repaired = await showDialog<String>(
            context: context,
            barrierDismissible: false,
            builder: (_) => ArtworkRepair(
              bridge: doc.bridge,
              source: directory,
              plan: plan,
              budget: doc.aiBudget,
            ),
          );
          if (repaired != null && mounted) await doc.open(repaired, genericMode: true);
          return;
        }
      }
      final catalogue = await ParameterCatalogue.fromStore(
        appStore,
        directory,
        name: p.basename(directory),
      );
      await doc.open(directory, genericMode: genericMode, plugin: catalogue);
    } catch (e) {
      if (mounted) doc.reportError(e);
    }
  }

  Future<void> _export(StudioDocument doc, {bool native = false}) async {
    try {
      final parent = await FilePicker.platform.getDirectoryPath(
        dialogTitle: 'Choose export parent folder',
      );
      if (parent == null || !mounted) return;
      final name = await showDialog<String>(
        context: context,
        builder: (_) => const OutputNameDialog(),
      );
      if (name != null && mounted) await doc.exportDocument(p.join(parent, name), native: native);
    } catch (e) {
      if (mounted) doc.reportError(e);
    }
  }

  Future<void> _inspectGeneric(StudioDocument doc) async {
    try {
      final directory = await FilePicker.platform.getDirectoryPath(
        dialogTitle: 'Inspect MPC skin folder (read-only)',
      );
      if (directory == null || !mounted) return;
      // Modal progress is separate from the current editable document.
      final report = doc.bridge.call('inspectGeneric', {'source': directory});
      await showDialog<void>(
        context: context,
        builder: (_) => FutureBuilder<dynamic>(
          future: report,
          builder: (c, snapshot) {
            if (snapshot.hasData) return GenericInspector(report: snapshot.data as Json);
            return AlertDialog(
              title: const Text('Generic MPC inspection'),
              content: snapshot.hasError
                  ? Text(snapshot.error.toString())
                  : const SizedBox(height: 64, child: Center(child: CircularProgressIndicator())),
              actions: [TextButton(onPressed: () => Navigator.pop(c), child: const Text('Close'))],
            );
          },
        ),
      );
    } catch (e) {
      if (mounted) doc.reportError(e);
    }
  }

  Future<bool> _confirmArchiveOpen(StudioDocument doc) async {
    if (!doc.needsSave) return true;
    final confirmed = await showDialog<bool>(
      context: context,
      builder: (c) => AlertDialog(
        title: const Text('Open another document?'),
        content: const Text('Export current edits first if you need a permanent copy.'),
        actions: [
          TextButton(onPressed: () => Navigator.pop(c, false), child: const Text('Cancel')),
          FilledButton(onPressed: () => Navigator.pop(c, true), child: const Text('Continue')),
        ],
      ),
    );
    return confirmed == true;
  }

  Future<void> _openSkinZip(StudioDocument doc) async {
    if (!await _confirmArchiveOpen(doc) || !mounted) return;
    try {
      final result = await FilePicker.platform.pickFiles(
        type: FileType.custom,
        allowedExtensions: ['zip'],
      );
      final path = result?.files.single.path;
      if (path != null && mounted) await doc.openSkinZip(path);
    } catch (error) {
      if (mounted) doc.reportError(error);
    }
  }

  Future<void> _workspaceFile(StudioDocument doc, String action) async {
    try {
      if (!isDesktop || action == 'share') {
        final bytes = await doc.exportPackage();
        if (bytes != null && mounted) {
          doc.clearNotice();
          if (action == 'share') {
            final box = context.findRenderObject();
            final origin = box is RenderBox && box.hasSize
                ? box.localToGlobal(Offset.zero) & box.size
                : null;
            await shareProjectArchive(bytes, '${doc.activeProject!['id']}.zip', origin: origin);
            return;
          }
          final path = await FilePicker.platform.saveFile(
            dialogTitle: 'Save editable copy',
            fileName: '${doc.activeProject!['id']}.zip',
            bytes: bytes,
            type: FileType.custom,
            allowedExtensions: ['zip'],
          );
          if (mounted && (kIsWeb || path != null)) {
            ScaffoldMessenger.of(context).showSnackBar(
              SnackBar(content: Text(kIsWeb ? 'Download started.' : 'Editable copy saved.')),
            );
          }
        }
        return;
      }
      final folder = await FilePicker.platform.getDirectoryPath(
        dialogTitle: action == 'open' ? 'Open Studio workspace' : 'Choose a destination',
      );
      if (folder == null || !mounted) return;
      if (action == 'open') {
        if (await _confirmArchiveOpen(doc) && mounted) await doc.openProject(folder);
        return;
      }
      final name = await showDialog<String>(
        context: context,
        builder: (_) => const OutputNameDialog(),
      );
      if (name == null || !mounted) return;
      final output = p.join(folder, name);
      switch (action) {
        case 'backup':
          await doc.exportPackage(output: output.endsWith('.zip') ? output : '$output.zip');
        case 'folder':
          await doc.exportProjectFolder(output);
        case 'save':
          await doc.saveProject(output);
      }
    } catch (e) {
      if (mounted) doc.reportError(e);
    }
  }

  Widget _workspaceMenu(
    BuildContext c,
    StudioDocument doc, {
    bool phone = false,
    VoidCallback? export,
  }) {
    final width = MediaQuery.sizeOf(c).width;
    final narrow = width < 1160 || MediaQuery.sizeOf(c).height < 530;
    Widget item(String title, VoidCallback? action) =>
        MenuItemButton(onPressed: action, child: Text(title));
    Widget group(String title, List<Widget> items) =>
        SubmenuButton(menuChildren: items, child: Text(title));
    Future<void> review(bool layout) async {
      if (layout) {
        await doc.auditLayout();
      } else {
        await doc.validate();
      }
      if (mounted) setState(() => problems = true);
    }

    return Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        MenuAnchor(
          builder: (_, controller, child) => IconButton(
            tooltip: 'Editor menu',
            onPressed: doc.busy
                ? null
                : () => controller.isOpen ? controller.close() : controller.open(),
            icon: const Icon(Icons.more_horiz),
          ),
          menuChildren: [
            if (doc.activeProject != null && !doc.livePreview)
              item('Rand · dummy values', doc.busy ? null : () => doc.randomizeMock()),
            if (doc.preview.mockMode) item('Follow MPC', doc.followPlugin),
            if (phone) item('Export…', export),
            if (phone && doc.activeProject != null && doc.needsSave)
              item('Retry save', () => _save(doc)),
            if (lan.lanAvailable)
              item(
                lan.lanLinked ? 'MPC network session…' : 'Connect to MPC…',
                doc.source == null ? null : () => showMpcSession(context, doc),
              ),
            if (lan.xlCutoffAvailable && isXlFilterScreen(doc))
              item('Control Filter 1 on XL…', doc.busy ? null : () => _startXlFilterTouch(doc)),
            if (doc.physicalLinks != null)
              item(
                'Q-Link assignments…',
                () => showDialog<void>(
                  context: context,
                  builder: (_) => QLinkEditor(doc: doc),
                ),
              ),
            if (isDesktop || (doc.activeProject != null && !doc.generic && !doc.binding.reference))
              group('File', [
                if (isDesktop) ...[
                  item('Open Studio workspace…', () => _workspaceFile(doc, 'open')),
                  item('Save workspace as…', () => _workspaceFile(doc, 'save')),
                  item('Open skin folder…', () => _open(doc)),
                  item('Open other MPC layout…', () => _open(doc, genericMode: true)),
                  if (doc.activeProject != null)
                    item('Copy to a new folder…', () => _workspaceFile(doc, 'folder')),
                  item('Save source copy…', () => _export(doc)),
                  item('Save native skin folder…', () => _export(doc, native: true)),
                ],
                if (doc.activeProject != null &&
                    !doc.generic &&
                    !doc.binding.reference &&
                    doc.projection?['qlinks'] != null)
                  item('Save editable Studio ZIP…', () => _workspaceFile(doc, 'backup')),
                if (supportsProjectSharing &&
                    doc.activeProject != null &&
                    !doc.generic &&
                    !doc.binding.reference &&
                    doc.projection?['qlinks'] != null)
                  item('Share editable Studio ZIP…', () => _workspaceFile(doc, 'share')),
              ]),
            if (StudioAppearance.of(c) case final appearance?)
              item(appearance.dark ? 'Light appearance' : 'Dark appearance', appearance.onToggle),
            if (!narrow) ...[
              item(
                sidebar ? 'Hide navigation' : 'Show navigation',
                () => setState(() => sidebar = !sidebar),
              ),
              item(
                inspector ? 'Hide properties' : 'Show properties',
                () => setState(() => inspector = !inspector),
              ),
            ],
            if (!kIsWeb) item('AI settings…', () => showAiSettings(context)),
            if (isDesktop)
              item(
                'Advanced AI settings…',
                () => showDialog<void>(
                  context: context,
                  builder: (_) => AiAssistant(document: doc, advancedSettings: true),
                ),
              ),
            item('Report a problem…', () => showIssueReporter(context)),
            item('Diagnostic log…', () => showDiagnosticLog(context)),
            if (doc.generic) ...[
              item(
                'Images…',
                () => showDialog<void>(
                  context: context,
                  builder: (_) => AssetManager(doc: doc),
                ),
              ),
              item(
                'Dashboard…',
                () => showDialog<void>(
                  context: context,
                  builder: (_) => GenericDashboard(doc: doc),
                ),
              ),
            ],
            if (isDesktop)
              group('Skin ZIP', [
                item('New empty skin', () async {
                  if (await _confirmArchiveOpen(doc) && mounted) await doc.newSkin();
                }),
                item('Open ZIP…', () => _openSkinZip(doc)),
                item(
                  'Export skin…',
                  doc.source == null ? null : () => showProjectExportDialog(c, doc),
                ),
              ]),
            group('Review', [
              item('Review layout', doc.screen == null ? null : () => review(true)),
              item('Validate skin', doc.source == null ? null : () => review(false)),
              item(
                problems ? 'Hide issues' : 'Show issues',
                () => setState(() => problems = !problems),
              ),
              if (isDesktop) item('Inspect another skin…', () => _inspectGeneric(doc)),
            ]),
          ],
        ),
      ],
    );
  }

  @override
  Widget build(BuildContext context) {
    final doc = ref.watch(documentProvider);
    Future<void> closeEditor() async {
      if (doc.busy || _closing) return;
      _closing = true;
      try {
        final project = doc.activeProject;
        if (project != null && doc.needsSave) await doc.retryAutosave();
        if (!context.mounted || doc.busy || doc.activeProject != project) return;
        if (doc.needsSave) {
          final leave = await showDialog<bool>(
            context: context,
            builder: (c) => AlertDialog(
              scrollable: true,
              title: Text(
                project == null ? 'Discard unsaved changes?' : 'Project could not be saved',
              ),
              content: Text(
                [
                  if (doc.error != null) doc.error!,
                  'Keep editing to retry or export a copy before closing.',
                ].join('\n\n'),
              ),
              actions: [
                TextButton(onPressed: () => Navigator.pop(c, true), child: const Text('Discard')),
                FilledButton(
                  autofocus: true,
                  onPressed: () => Navigator.pop(c, false),
                  child: const Text('Keep editing'),
                ),
              ],
            ),
          );
          if (leave != true || !context.mounted || doc.busy || doc.activeProject != project) return;
        }
        await doc.closeSkinProject();
        if (context.mounted) Navigator.of(context).pop();
      } finally {
        _closing = false;
      }
    }

    void back() {
      if (doc.livePreview) {
        _play(doc);
      } else if (MediaQuery.viewInsetsOf(context).bottom > 0) {
        FocusManager.instance.primaryFocus?.unfocus();
      } else if (!focused && !problems && _agentDock != _AgentDock.hidden) {
        _minimizeAgent();
      } else if (mobileKey.currentState?.hasPanel == true && !problems) {
        mobileKey.currentState!.collapse();
      } else if (focused || pane != null || problems) {
        setState(() {
          focused = false;
          pane = null;
          placing = false;
          problems = false;
        });
      } else {
        closeEditor();
      }
    }

    return PopScope<void>(
      canPop: false,
      onPopInvokedWithResult: (popped, _) {
        if (!popped) back();
      },
      child: Shortcuts(
        shortcuts: {
          const SingleActivator(LogicalKeyboardKey.keyO, control: true): const OpenIntent(),
          const SingleActivator(LogicalKeyboardKey.keyO, meta: true): const OpenIntent(),
        },
        child: Actions(
          actions: {
            OpenIntent: CallbackAction<OpenIntent>(
              onInvoke: (_) {
                if (isDesktop && !doc.busy && !doc.livePreview) _open(doc);
                return null;
              },
            ),
          },
          child: Focus(
            autofocus: true,
            onKeyEvent: (_, event) {
              final keyboard = HardwareKeyboard.instance;
              if (event is KeyDownEvent &&
                  (keyboard.isControlPressed || keyboard.isMetaPressed) &&
                  !keyboard.isAltPressed &&
                  !keyboard.isShiftPressed &&
                  !doc.livePreview &&
                  (event.logicalKey == LogicalKeyboardKey.keyC ||
                      event.logicalKey == LogicalKeyboardKey.keyV)) {
                final field = FocusManager.instance.primaryFocus?.context;
                if (field?.widget is EditableText ||
                    field?.findAncestorWidgetOfExactType<EditableText>() != null) {
                  return KeyEventResult.ignored;
                }
                final selected = doc.selected;
                if (event.logicalKey == LogicalKeyboardKey.keyC &&
                    selected != null &&
                    doc.selectedIds.length == 1 &&
                    doc.canChangeLayer(selected)) {
                  unawaited(doc.copyLayer(selected));
                  return KeyEventResult.handled;
                }
                if (event.logicalKey == LogicalKeyboardKey.keyV && doc.acceptsLayerPasteShortcut) {
                  unawaited(doc.pasteLayer());
                  return KeyEventResult.handled;
                }
              }
              if (event is KeyDownEvent &&
                  event.logicalKey == LogicalKeyboardKey.keyS &&
                  (HardwareKeyboard.instance.isMetaPressed ||
                      HardwareKeyboard.instance.isControlPressed) &&
                  doc.activeProject != null &&
                  !doc.livePreview) {
                unawaited(_save(doc));
                return KeyEventResult.handled;
              }
              if (event is KeyDownEvent &&
                  event.logicalKey == LogicalKeyboardKey.escape &&
                  (doc.livePreview ||
                      focused ||
                      pane != null ||
                      problems ||
                      _agentDock != _AgentDock.hidden ||
                      mobileKey.currentState?.hasPanel == true)) {
                back();
                return KeyEventResult.handled;
              }
              return KeyEventResult.ignored;
            },
            child: Builder(
              builder: (context) {
                final isLandscape = MediaQuery.orientationOf(context) == Orientation.landscape;
                final landscapePlay = doc.livePreview && isLandscape;
                final fullDark = focused || doc.livePreview;
                return Scaffold(
                  backgroundColor: fullDark ? SkinCanvas.compactBackground : null,
                  body: Stack(
                    fit: StackFit.expand,
                    children: [
                      if (!fullDark && MediaQuery.paddingOf(context).bottom > 0)
                        Positioned(
                          left: 0,
                          right: 0,
                          bottom: 0,
                          height: MediaQuery.paddingOf(context).bottom,
                          child: ColoredBox(
                            color: MediaQuery.sizeOf(context).width < 670
                                ? SkinCanvas.compactBackground
                                : Theme.of(context).colorScheme.surface,
                          ),
                        ),
                      SafeArea(
                        top: !landscapePlay,
                        bottom: !landscapePlay,
                        child: LayoutBuilder(
                          builder: (context, bounds) => _studio(doc, bounds, closeEditor, back),
                        ),
                      ),
                    ],
                  ),
                );
              },
            ),
          ),
        ),
      ),
    );
  }

  _AgentDock _agentDock = _AgentDock.hidden;
  int _voiceLaunch = 0;
  bool _agentOpened = false;

  void _minimizeAgent() {
    FocusManager.instance.primaryFocus?.unfocus();
    setState(() => _agentDock = _AgentDock.hidden);
  }

  void _openAgent({bool voice = false}) {
    mobileKey.currentState?.collapse();
    setState(() {
      _agentOpened = true;
      _agentDock = voice ? _AgentDock.voice : _AgentDock.compact;
      if (voice) _voiceLaunch++;
    });
  }

  bool focused = false;
  String? pane;
  VoidCallback? restore;
  final mobileKey = GlobalKey<MobilePanelsState>();
  bool placing = false;
  final canvasKey = GlobalKey();

  bool _armingXlCutoff = false;

  Future<void> _startXlFilterTouch(StudioDocument doc) async {
    final source = doc.source;
    final revision = doc.inspection?['revision'];
    final projection = doc.projection;
    if (_armingXlCutoff || source == null || revision is! String || !isXlFilterScreen(doc)) return;
    final anchors = doc.nodes.map((node) => xlFilterCutoffAnchor(doc, node)).nonNulls.toSet();
    if (anchors.length != 1) {
      doc.reportError('The active skin does not expose a compatible Filter 1 Cutoff dial.');
      return;
    }
    setState(() => _armingXlCutoff = true);
    void check() {
      if (!mounted ||
          doc.busy ||
          doc.source != source ||
          !identical(doc.projection, projection) ||
          doc.inspection?['revision'] != revision) {
        throw const FormatException('The open Filter 1 screen changed. Enable live control again.');
      }
    }

    try {
      final remoteView = await lan.armXlFilterTouch(
        context,
        () {
          check();
          return preparePluginExport(appStore, source: source, revision: revision);
        },
        check,
        anchors.single,
      );
      if (!mounted || remoteView == null) return;
      check();
      await Navigator.of(context).push<void>(MaterialPageRoute(builder: (_) => remoteView));
    } catch (error) {
      if (mounted) doc.reportError(error);
    } finally {
      if (mounted) setState(() => _armingXlCutoff = false);
    }
  }

  void _play(StudioDocument doc) {
    if (doc.livePreview) {
      restore?.call();
      restore = null;
      doc.setLivePreview(false);
      return;
    }
    final preview = doc.preview;
    final page = doc.projection;
    final values = {...preview.values}, locals = {...preview.locals};
    final overlay = preview.overlay, focus = preview.showFocus;
    final parameter = doc.previewParameter, palette = doc.previewPalette;
    restore = () {
      preview.values
        ..clear()
        ..addAll(values);
      final samePage = identical(page, doc.projection);
      preview.locals.clear();
      if (samePage) preview.locals.addAll(locals);
      preview.overlay = samePage ? overlay : null;
      preview.showFocus = focus;
      doc.previewParameter = samePage ? parameter : null;
      doc.previewPalette = palette;
    };
    doc.setLivePreview(true);
  }

  Widget _studio(
    StudioDocument doc,
    BoxConstraints size,
    VoidCallback closeEditor,
    VoidCallback back,
  ) => ListenableBuilder(
    listenable: aiAgentConnections,
    builder: (context, _) {
      final provider = aiConnection.value;
      final useApple = appleAgentSelected.value;
      final enabled = !kIsWeb && (provider != null || useApple) && doc.screen != null;
      final available = enabled && !focused && !doc.livePreview && !problems;
      final visible = available && _agentDock != _AgentDock.hidden;
      final keyboard = MediaQuery.viewInsetsOf(context).bottom;
      final phoneViewport = size.maxHeight + keyboard < 530 || size.maxWidth < 670;
      final side =
          size.maxWidth >= 1000 ||
          (size.maxWidth >= 620 && size.maxWidth > (size.maxHeight + keyboard) * 1.15);
      final expanded = _agentDock == _AgentDock.expanded;
      final voiceOnly = _agentDock == _AgentDock.voice;
      final extent = side
          ? math.min(size.maxWidth * (expanded ? .51 : .42), expanded ? 560.0 : 360.0)
          : voiceOnly
          ? math.min(size.maxHeight * .42, 154.0)
          : expanded
          ? math.min(size.maxHeight * .63, 560.0)
          : math.min(size.maxHeight * .49, 252.0);
      const duration = Duration(milliseconds: 185);
      const curve = Curves.easeOutCubic;
      final inset = visible ? extent : 0.0;
      final showNotice =
          doc.error != null ||
          doc.notice != null ||
          (doc.activeProject != null && doc.needsSave && !doc.busy);
      final agentButtons = available && !visible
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
                      onPressed: doc.busy ? null : () => _openAgent(voice: true),
                      tooltip: 'Dictate to Agent',
                      icon: const Icon(Icons.mic_outlined, size: 20),
                    ),
                  IconButton(
                    onPressed: doc.busy ? null : _openAgent,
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
              builder: (_, content) => _workspaceContent(
                doc,
                content,
                size,
                closeEditor,
                back,
                phoneAgent: phoneViewport && !showNotice ? agentButtons : null,
              ),
            ),
          ),
          if (_agentOpened && enabled)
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
                      openVoice: _voiceLaunch,
                      onMinimize: _minimizeAgent,
                      onResize: () => setState(
                        () => _agentDock = expanded || voiceOnly
                            ? _AgentDock.compact
                            : _AgentDock.expanded,
                      ),
                      onShowConversation: () {
                        if (_agentDock == _AgentDock.voice) {
                          setState(() => _agentDock = _AgentDock.compact);
                        }
                      },
                    ),
                  ),
                ),
              ),
            ),
          if (!phoneViewport && agentButtons != null)
            Positioned(right: 16, bottom: showNotice ? 78 : 16, child: agentButtons),
        ],
      );
    },
  );

  Widget _workspaceContent(
    StudioDocument doc,
    BoxConstraints size,
    BoxConstraints viewport,
    VoidCallback closeEditor,
    VoidCallback back, {
    Widget? phoneAgent,
  }) {
    // The IME shrinks the Scaffold body. Keep the same inspector subtree
    // while typing, even when the remaining height crosses a breakpoint.
    final keyboard = MediaQuery.viewInsetsOf(context).bottom;
    final phone = viewport.maxHeight + keyboard < 530 || viewport.maxWidth < 670;
    final tablet = !phone && size.maxWidth < 1160;
    final full = focused || doc.livePreview;
    final links = doc.projection?['qlinks']?['Q-Links'] != null;
    void focus() => setState(() => focused = !focused);
    Widget icon(String text, IconData shape, VoidCallback? action) =>
        IconButton(tooltip: text, onPressed: action, icon: Icon(shape, size: 21));
    Widget tab(String id, IconData symbol) => IconButton(
      tooltip: id,
      isSelected: pane == id,
      onPressed: () => setState(() {
        pane = pane == id && !placing ? null : id;
        placing = false;
      }),
      icon: Icon(symbol),
    );
    final play = doc.busy || doc.projection == null ? null : () => _play(doc);
    final export = doc.busy || doc.source == null
        ? null
        : () => showProjectExportDialog(context, doc);
    final projects = icon('Projects', Icons.arrow_back, doc.busy ? null : closeEditor);
    final save = icon(
      doc.needsSave ? 'Retry save' : 'Saved locally',
      doc.needsSave ? Icons.save_outlined : Icons.check_circle_outline,
      doc.busy ? null : () => _save(doc),
    );
    final undo = icon('Undo', Icons.undo, doc.busy || !doc.canUndo ? null : doc.undo);
    final redo = icon('Redo', Icons.redo, doc.busy || !doc.canRedo ? null : doc.redo);
    final menu = _workspaceMenu(context, doc, phone: phone, export: export);
    void report() => showIssueReporter(context);
    final reportButton = icon('Report a problem', Icons.bug_report_outlined, report);
    void inspect() {
      if (!mounted) return;
      setState(() {
        placing = false;
        focused = false;
        inspector = true;
        pane = tablet ? 'Properties' : null;
      });
      if (phone) {
        WidgetsBinding.instance.addPostFrameCallback(
          (_) => mobileKey.currentState?.snap(SheetStop.inspector),
        );
      }
    }

    void openPlaceSheet({Offset? origin}) {
      if (!mounted || doc.busy || doc.generic || doc.projection?['editablePage'] != true) return;
      showModalBottomSheet<void>(
        context: context,
        isScrollControlled: true,
        useSafeArea: true,
        builder: (sheet) => Padding(
          padding: EdgeInsets.only(bottom: MediaQuery.viewInsetsOf(sheet).bottom),
          child: PlacePanel(
            doc: doc,
            origin: origin,
            onInserted: origin == null ? null : () => Navigator.pop(sheet),
            done: () {
              Navigator.pop(sheet);
              inspect();
            },
          ),
        ),
      );
    }

    void place() {
      setState(() {
        placing = !placing || (tablet && pane != 'Properties');
        if (placing) inspector = true;
        if (tablet) pane = placing ? 'Properties' : null;
      });
    }

    Widget mpcStatus({bool badgeOnly = false}) => BlocBuilder<MpcSessionCubit, MpcSessionState>(
      builder: (context, session) {
        final colors = Theme.of(context).colorScheme;
        final liveReadings = session.linked && !doc.preview.mockMode && doc.preview.live.isNotEmpty;
        final liveCtrl =
            doc.livePreview &&
            doc.liveControlEnabled &&
            session.linked &&
            !doc.preview.mockMode;
        final mode = liveReadings
            ? 'LIVE'
            : liveCtrl
            ? 'LIVE CTRL'
            : (doc.livePreview && !doc.liveControlEnabled)
            ? 'LOCAL'
            : 'DUMMY';
        final device = session.model ?? session.endpoint;
        final status = device == null ? 'Connect to MPC · $mode' : 'Connected to $device · $mode';
        final dark = Theme.of(context).brightness == Brightness.dark;
        final tint = (liveReadings || liveCtrl)
            ? (dark ? const Color(0xff65e3ae) : const Color(0xff006849))
            : (dark ? const Color(0xffffcf83) : const Color(0xff824700));
        final badge = Text(
          mode,
          maxLines: 1,
          style: TextStyle(
            color: tint,
            fontSize: 11,
            fontWeight: FontWeight.w800,
            letterSpacing: .6,
          ),
        );
        if (badgeOnly || !session.available) {
          if (doc.livePreview) {
            return Material(
              color: colors.surface.withValues(alpha: 0.88),
              borderRadius: BorderRadius.circular(10),
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  if (session.linked)
                    InkWell(
                      borderRadius: BorderRadius.circular(10),
                      onTap: () => doc.setLiveControlEnabled(!doc.liveControlEnabled),
                      child: Padding(
                        padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
                        child: Row(
                          mainAxisSize: MainAxisSize.min,
                          children: [
                            Icon(
                              doc.liveControlEnabled ? Icons.sensors : Icons.sensors_off,
                              size: 14,
                              color: tint,
                            ),
                            const SizedBox(width: 4),
                            badge,
                          ],
                        ),
                      ),
                    )
                  else
                    Padding(
                      padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
                      child: badge,
                    ),
                  IconButton(
                    tooltip: 'Diagnostic log',
                    visualDensity: VisualDensity.compact,
                    constraints: const BoxConstraints(minWidth: 32, minHeight: 32),
                    padding: const EdgeInsets.all(4),
                    onPressed: () => showDiagnosticLog(context),
                    icon: const Icon(Icons.receipt_long_outlined, size: 16),
                  ),
                ],
              ),
            );
          }
          return Material(
            color: colors.surface,
            borderRadius: BorderRadius.circular(8),
            child: Padding(
              padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
              child: badge,
            ),
          );
        }
        final compact =
            tablet || (phone && MediaQuery.orientationOf(context) == Orientation.landscape);
        final name = session.model ?? 'MPC';
        return Tooltip(
          message: status,
          child: TextButton(
            onPressed: doc.busy || doc.source == null ? null : () => showMpcSession(context, doc),
            style: TextButton.styleFrom(
              foregroundColor: !session.linked ? colors.onSurfaceVariant : colors.primary,
              padding: const EdgeInsets.symmetric(horizontal: 3),
              minimumSize: const Size(44, 44),
            ),
            child: SizedBox(
              width: compact
                  ? 48
                  : phone
                  ? 72
                  : 116,
              child: FittedBox(
                fit: BoxFit.scaleDown,
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    Row(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        Icon(!session.linked ? Icons.link_off : Icons.link, size: 14),
                        const SizedBox(width: 3),
                        Text(
                          compact ? name.replaceFirst('MPC ', '') : name,
                          style: const TextStyle(fontSize: 12),
                          maxLines: 1,
                        ),
                      ],
                    ),
                    badge,
                  ],
                ),
              ),
            ),
          ),
        );
      },
    );
    final properties = placing ? PlacePanel(doc: doc, done: inspect) : Inspector(doc: doc);
    final canvas = SkinCanvas(
      key: canvasKey,
      reviewable: true,
      document: doc,
      compact: phone,
      focused: focused,
      onFocus: focus,
      onInspect: inspect,
      onAddAt: (point) => openPlaceSheet(origin: point),
      onSelection: full
          ? null
          : phone
          ? () => mobileKey.currentState?.peekSelection()
          : (placing || !inspector || (tablet && pane == null))
          ? inspect
          : null,
      phoneChrome: !phone || full
          ? null
          : (board, modes, viewOptions) => MobilePanels(
              key: mobileKey,
              doc: doc,
              canvas: board,
              keyboard: keyboard > 0,
              canvasModes: modes,
              viewOptions: viewOptions,
              onReport: report,
              agent: phoneAgent,
              toolbar: IconButtonTheme(
                data: IconButtonThemeData(
                  style: IconButton.styleFrom(
                    minimumSize: const Size.square(44),
                    padding: const EdgeInsets.all(8),
                  ),
                ),
                child: Wrap(
                  children: [
                    if (keyboard > 0)
                      icon(
                        'Hide keyboard',
                        Icons.keyboard_hide,
                        () => FocusManager.instance.primaryFocus?.unfocus(),
                      ),
                    projects,
                    mpcStatus(),
                    undo,
                    redo,
                    if (!doc.generic && doc.projection != null)
                      icon('Place element', Icons.add_box_outlined, openPlaceSheet),
                    icon('Play screen', Icons.play_arrow, play),
                    menu,
                  ],
                ),
              ),
            ),
    );
    Widget editor;
    if (full) {
      final isLandscape = MediaQuery.orientationOf(context) == Orientation.landscape;
      final landscapePlay = doc.livePreview && isLandscape;
      final showHud = !landscapePlay || _landscapeHud;
      final showRotateHint = doc.livePreview && !isLandscape && phone;
      editor = Stack(
        fit: StackFit.expand,
        children: [
          canvas,
          if (showRotateHint)
            Positioned(
              top: 64,
              left: 16,
              right: 16,
              child: IgnorePointer(
                child: Center(
                  child: Container(
                    padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 7),
                    decoration: BoxDecoration(
                      color: Colors.white.withValues(alpha: 0.08),
                      borderRadius: BorderRadius.circular(20),
                      border: Border.all(color: Colors.white.withValues(alpha: 0.12)),
                    ),
                    child: Row(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        Icon(
                          Icons.screen_rotation_rounded,
                          size: 15,
                          color: Colors.white.withValues(alpha: 0.72),
                        ),
                        const SizedBox(width: 8),
                        Text(
                          'Rotate phone to landscape for full-screen Play',
                          style: TextStyle(
                            color: Colors.white.withValues(alpha: 0.78),
                            fontSize: 12,
                            fontWeight: FontWeight.w500,
                          ),
                        ),
                      ],
                    ),
                  ),
                ),
              ),
            ),
          if (showHud) ...[
            Positioned(
              left: 6,
              top: 6,
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  FilledButton.icon(
                    onPressed: back,
                    icon: Icon(doc.livePreview ? Icons.stop : Icons.fullscreen_exit, size: 18),
                    label: Text(doc.livePreview ? 'Stop' : 'Exit focus'),
                  ),
                  if (doc.livePreview && doc.screen?['name'] is String) ...[
                    const SizedBox(width: 8),
                    Material(
                      color: Theme.of(context).colorScheme.surface.withValues(alpha: 0.88),
                      borderRadius: BorderRadius.circular(10),
                      child: Padding(
                        padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
                        child: Row(
                          mainAxisSize: MainAxisSize.min,
                          children: [
                            Text(
                              doc.screen!['name'] as String,
                              style: const TextStyle(fontSize: 12, fontWeight: FontWeight.w700),
                            ),
                            if (doc.mpcOverlayState?.startsWith('hidden') == true) ...[
                              const SizedBox(width: 6),
                              Container(
                                padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 2),
                                decoration: BoxDecoration(
                                  color: Theme.of(context).brightness == Brightness.dark
                                      ? const Color(0xff593b00)
                                      : const Color(0xffffe2a8),
                                  borderRadius: BorderRadius.circular(6),
                                ),
                                child: Text(
                                  'MPC popup',
                                  style: TextStyle(
                                    fontSize: 10,
                                    fontWeight: FontWeight.w700,
                                    color: Theme.of(context).brightness == Brightness.dark
                                        ? const Color(0xffffcf83)
                                        : const Color(0xff704000),
                                  ),
                                ),
                              ),
                            ],
                          ],
                        ),
                      ),
                    ),
                  ],
                ],
              ),
            ),
            PositionedDirectional(
              top: 12,
              end: 12,
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  mpcStatus(badgeOnly: true),
                  if (landscapePlay) ...[
                    const SizedBox(width: 6),
                    Material(
                      color: Theme.of(context).colorScheme.surface.withValues(alpha: 0.88),
                      borderRadius: BorderRadius.circular(10),
                      child: InkWell(
                        borderRadius: BorderRadius.circular(10),
                        onTap: () => _toggleLandscapeHud(false),
                        child: const Padding(
                          padding: EdgeInsets.all(6),
                          child: Icon(Icons.close, size: 16),
                        ),
                      ),
                    ),
                  ],
                ],
              ),
            ),
          ] else
            PositionedDirectional(
              top: 8,
              end: 8,
              child: Material(
                color: Colors.black.withValues(alpha: 0.35),
                borderRadius: BorderRadius.circular(14),
                child: InkWell(
                  borderRadius: BorderRadius.circular(14),
                  onTap: () => _toggleLandscapeHud(true),
                  child: Padding(
                    padding: const EdgeInsets.all(6),
                    child: Icon(
                      Icons.more_horiz,
                      size: 16,
                      color: Colors.white.withValues(alpha: 0.65),
                    ),
                  ),
                ),
              ),
            ),
        ],
      );
    } else if (phone) {
      editor = canvas;
    } else {
      final left = !tablet && sidebar, right = !tablet && inspector;
      final strip = links && size.maxHeight >= 670;
      final compactActions =
          tablet && (size.maxWidth < 830 || MediaQuery.textScalerOf(context).scale(14) > 18);
      editor = Column(
        children: [
          Material(
            color: Theme.of(context).colorScheme.surface,
            child: SizedBox(
              height: 62,
              child: Row(
                children: [
                  const SizedBox(width: 6),
                  projects,
                  if (tablet)
                    tab('Screens and library', Icons.view_sidebar_outlined)
                  else ...[
                    if (!sidebar)
                      icon(
                        'Show navigation',
                        Icons.view_sidebar_outlined,
                        () => setState(() => sidebar = true),
                      ),
                    const StudioMark(),
                    const SizedBox(width: 10),
                    const Text(
                      'MPC Skin Studio',
                      style: TextStyle(fontSize: 16, fontWeight: FontWeight.w700),
                    ),
                    const Padding(
                      padding: EdgeInsets.symmetric(horizontal: 14),
                      child: Icon(Icons.chevron_right, size: 18),
                    ),
                  ],
                  Expanded(
                    child: Text(
                      doc.activeProject?['name']?.toString() ?? 'Skin editor',
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                      style: const TextStyle(fontWeight: FontWeight.w600),
                    ),
                  ),
                  if (doc.activeProject != null && (tablet || doc.needsSave))
                    save
                  else if (doc.needsSave)
                    const Tooltip(
                      message: 'Unsaved changes',
                      child: Icon(Icons.circle, size: 9, color: studioBlue),
                    ),
                  if (!doc.generic && doc.projection != null)
                    icon('Place element', Icons.add_box_outlined, place),
                  undo,
                  redo,
                  if (tablet)
                    tab('Properties', Icons.tune)
                  else if (!inspector)
                    icon('Show properties', Icons.tune, () => setState(() => inspector = true)),
                  mpcStatus(),
                  reportButton,
                  menu,
                  const SizedBox(width: 8),
                  if (compactActions) ...[
                    icon('Play screen', Icons.play_arrow, play),
                    icon('Export', Icons.ios_share, export),
                  ] else ...[
                    OutlinedButton.icon(
                      onPressed: play,
                      icon: const Icon(Icons.play_arrow, size: 18),
                      label: const Text('Play screen'),
                    ),
                    const SizedBox(width: 10),
                    FilledButton.icon(
                      onPressed: export,
                      icon: const Icon(Icons.ios_share, size: 18),
                      label: const Text('Export'),
                    ),
                  ],
                  const SizedBox(width: 14),
                ],
              ),
            ),
          ),
          const Divider(height: 1),
          Expanded(
            child: Stack(
              fit: StackFit.expand,
              children: [
                Row(
                  children: [
                    if (left) ...[
                      SizedBox(width: 264, child: NavigatorPanel(doc: doc)),
                      const VerticalDivider(width: 1),
                    ],
                    Expanded(
                      child: Column(
                        children: [
                          if (!left && doc.screens.length > 1)
                            SizedBox(
                              width: 300,
                              height: 44,
                              child: ScreenPager(
                                doc,
                                Center(
                                  child: Text(
                                    doc.screen?['name']?.toString() ?? 'Screens',
                                    maxLines: 1,
                                    overflow: TextOverflow.ellipsis,
                                  ),
                                ),
                              ),
                            ),
                          Expanded(child: canvas),
                          if (strip) SizedBox(height: 154, child: QLinkStrip(doc: doc)),
                        ],
                      ),
                    ),
                    if (right) ...[
                      const VerticalDivider(width: 1),
                      SizedBox(width: 336, child: properties),
                    ],
                  ],
                ),
                if (tablet && pane != null) ...[
                  GestureDetector(
                    behavior: HitTestBehavior.opaque,
                    onTap: () => setState(() {
                      pane = null;
                      placing = false;
                    }),
                  ),
                  Align(
                    alignment: pane == 'Properties' ? Alignment.centerRight : Alignment.centerLeft,
                    child: Material(
                      elevation: 8,
                      color: Theme.of(context).colorScheme.surface,
                      child: SizedBox(
                        width: 318,
                        height: double.infinity,
                        child: pane == 'Properties'
                            ? properties
                            : NavigatorPanel(
                                doc: doc,
                                compact: true,
                                onInspect: inspect,
                                onPicked: () => setState(() => pane = null),
                              ),
                      ),
                    ),
                  ),
                ],
              ],
            ),
          ),
        ],
      );
    }
    final retry = doc.activeProject != null && doc.needsSave && !doc.busy;
    final message = doc.error ?? (retry ? 'Changes are not saved yet.' : doc.notice);
    return Stack(
      fit: StackFit.expand,
      children: [
        editor,
        if (problems && !full)
          Positioned(
            left: 0,
            right: 0,
            bottom: 0,
            height: math.min(200, size.maxHeight * .65),
            child: Material(
              elevation: 8,
              child: Diagnostics(doc: doc, onClose: () => setState(() => problems = false)),
            ),
          ),
        if (message != null)
          Positioned(
            left: 8,
            right: 8,
            bottom: 8,
            child: Material(
              elevation: 6,
              color: doc.error == null
                  ? Theme.of(context).colorScheme.surface
                  : Theme.of(context).colorScheme.errorContainer,
              borderRadius: BorderRadius.circular(12),
              child: Row(
                children: [
                  const SizedBox(width: 16),
                  Expanded(
                    child: ConstrainedBox(
                      constraints: BoxConstraints(maxHeight: size.maxHeight * .25),
                      child: SingleChildScrollView(child: Text(message)),
                    ),
                  ),
                  if (retry)
                    TextButton(onPressed: () => _save(doc), child: const Text('Retry save')),
                  if (!retry || doc.error != null)
                    icon(
                      'Dismiss',
                      Icons.close,
                      doc.error != null ? doc.clearError : doc.clearNotice,
                    ),
                ],
              ),
            ),
          ),
        if (doc.busy)
          const Positioned(left: 0, right: 0, top: 0, child: LinearProgressIndicator(minHeight: 2)),
      ],
    );
  }
}

enum _AgentDock { hidden, voice, compact, expanded }

class StudioMark extends StatelessWidget {
  const StudioMark({super.key});
  @override
  Widget build(BuildContext context) => ClipRRect(
    borderRadius: BorderRadius.circular(8),
    child: Image.asset('assets/app_icon.png', width: 32, height: 32, fit: BoxFit.cover),
  );
}

class OpenIntent extends Intent {
  const OpenIntent();
}

class OutputNameDialog extends StatefulWidget {
  const OutputNameDialog({super.key});
  @override
  State<OutputNameDialog> createState() => _OutputNameDialogState();
}

class _OutputNameDialogState extends State<OutputNameDialog> {
  final controller = TextEditingController(text: 'Exported Skin')
    ..selection = TextSelection(baseOffset: 0, extentOffset: 'Exported Skin'.length);
  @override
  void dispose() {
    controller.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final valid =
        controller.text.trim().isNotEmpty &&
        !RegExp(r'[\\/:*?"<>|]').hasMatch(controller.text) &&
        !controller.text.endsWith('.') &&
        !controller.text.endsWith(' ');
    return AlertDialog(
      title: const Text('New output folder'),
      content: TextField(
        controller: controller,
        autofocus: true,
        onChanged: (_) => setState(() {}),
        onSubmitted: (_) {
          if (valid) Navigator.pop(context, controller.text.trim());
        },
      ),
      actions: [
        TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
        FilledButton(
          onPressed: valid ? () => Navigator.pop(context, controller.text.trim()) : null,
          child: const Text('Export'),
        ),
      ],
    );
  }
}

class Diagnostics extends StatelessWidget {
  const Diagnostics({super.key, required this.doc, required this.onClose});
  final VoidCallback onClose;
  final StudioDocument doc;
  @override
  Widget build(BuildContext context) => Column(
    crossAxisAlignment: CrossAxisAlignment.start,
    children: [
      Row(
        children: [
          const SizedBox(width: 12),
          Expanded(
            child: Text(
              doc.diagnostics.isEmpty ? 'No issues listed' : 'Issues (${doc.diagnostics.length})',
            ),
          ),
          IconButton(tooltip: 'Close issues', onPressed: onClose, icon: const Icon(Icons.close)),
        ],
      ),
      Expanded(
        child: ListView.builder(
          itemCount: doc.diagnostics.length,
          itemBuilder: (_, i) {
            final item = doc.diagnostics[i];
            return ListTile(
              dense: true,
              leading: Icon(
                item['severity'] == 'error' ? Icons.error_outline : Icons.warning_amber,
              ),
              title: Tooltip(
                message: item['path']?.toString() ?? '',
                child: Text(item['message'].toString()),
              ),
            );
          },
        ),
      ),
    ],
  );
}
