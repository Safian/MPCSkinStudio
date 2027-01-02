// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async' show Timer, unawaited;
import 'dart:convert' show utf8;
import 'dart:math' as math;

import 'package:flutter/services.dart';
import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import 'agent_dictation.dart';
import 'ai_connection.dart';
import 'app_name.dart';
import 'canvas.dart';
import 'core/skin_core.dart' show SdkKit;
import 'core/studio_log_sink_stub.dart' if (dart.library.io) 'core/studio_log_sink_io.dart';
import 'document.dart';
import 'features/shell/app_shell.dart';
import 'inspector_panel.dart';
import 'widgets/app_menu.dart';
import 'issue_report.dart';
import 'mobile_panels.dart';
import 'mpc/lan_stub.dart' if (dart.library.io) 'mpc/lan_dialog.dart' as lan;
import 'navigator_panel.dart';
import 'place_panel.dart';
import 'platform/apple_agent.dart';
import 'platform/bridge_factory.dart';
import 'platform/platform_info.dart';
import 'platform/skin_store_default.dart';
import 'project_export_dialog.dart';
import 'qlink_panel.dart';
import 'state/appearance_cubit.dart';
import 'state/busy_cubit.dart';
import 'state/document_providers.dart';
import 'state/mpc_session_cubit.dart';
import 'state/project_library_cubit.dart';
import 'state/start_preferences.dart';
import 'state/ui_effect_cubit.dart';
import 'state/workspace_layout_cubit.dart';
import 'studio_theme.dart';
import 'studio_vault.dart';
import 'widgets/connections_dialog.dart';
import 'widgets/studio_loader_overlay.dart';
import 'widgets/studio_settings_dialog.dart';
import 'widgets/workspace_agent_dock.dart';
import 'mpc/mpc_device_assets.dart';
import 'widgets/workspace_desktop_bar.dart';
import 'widgets/workspace_dialogs.dart';
import 'widgets/workspace_file_actions.dart';
import 'widgets/workspace_menu.dart';
import 'widgets/workspace_play_hud.dart';
import 'widgets/workspace_status_banner.dart';
import 'widgets/workspace_sync_controls.dart';

export 'widgets/workspace_dialogs.dart';

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();
  unawaited(initStudioLogFile());
  final store = await openDefaultStore();

  final kit = SdkKit.parse(await rootBundle.loadString('assets/sdk_widgets.json'));
  const appearanceVaultKey = 'studio.appearance.v1';
  final appearancePath = p.posix.join(storeRoot(), 'studio-appearance.txt');
  var mode = StudioThemeMode.dark;
  try {
    final vaultSaved = await StudioVault.read(appearanceVaultKey);
    if (vaultSaved != null) {
      mode =
          StudioThemeMode.values.where((m) => m.name == vaultSaved.trim()).firstOrNull ??
          StudioThemeMode.light;
    } else {
      final saved = await store.read(appearancePath);
      if (saved != null) {
        mode = utf8.decode(saved).trim() == 'dark' ? StudioThemeMode.dark : StudioThemeMode.light;
        await StudioVault.write(appearanceVaultKey, mode.name);
      }
    }
  } catch (error) {
    debugPrint('Could not read the Studio appearance: $error');
  }
  await loadStartPreferences();
  await loadMpcDevicePhotos();
  runApp(
    ProviderScope(
      overrides: [bridgeProvider.overrideWithValue(createBridge(store, kit))],
      child: StudioApp(
        mode: mode,
        saveAppearance: (mode) => StudioVault.write(appearanceVaultKey, mode.name),
      ),
    ),
  );
}

class StudioApp extends ConsumerStatefulWidget {
  const StudioApp({super.key, this.mode = StudioThemeMode.dark, this.saveAppearance});
  final StudioThemeMode mode;
  final Future<void> Function(StudioThemeMode)? saveAppearance;
  @override
  ConsumerState<StudioApp> createState() => _StudioAppState();
}

class _StudioAppState extends ConsumerState<StudioApp> with WidgetsBindingObserver {
  late final AppearanceCubit _appearanceCubit = AppearanceCubit(
    initialMode: widget.mode,
    saveAppearance: widget.saveAppearance,
  );

  void _reconnect() {
    if (startPreferences.value.connectLastMpc) unawaited(lan.reconnectLastMpc());
  }

  @override
  void didChangePlatformBrightness() => setState(() {});

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addObserver(this);
    _reconnect();
    unawaited(ref.read(documentProvider).loadLiveControlConfigOnce());
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    if (state == AppLifecycleState.resumed) {
      unawaited(refreshAppleAgent());
      _reconnect();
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
    final libraryCubit = ref.watch(projectLibraryCubitProvider);

    return MultiBlocProvider(
      providers: [
        BlocProvider<BusyCubit>.value(value: busyCubit),
        BlocProvider<UiEffectCubit>.value(value: effectCubit),
        BlocProvider<AppearanceCubit>.value(value: _appearanceCubit),
        BlocProvider<WorkspaceLayoutCubit>.value(value: layoutCubit),
        BlocProvider<MpcSessionCubit>.value(value: mpcCubit),
        BlocProvider<ProjectLibraryCubit>.value(value: libraryCubit),
      ],
      child: BlocBuilder<AppearanceCubit, AppearanceState>(
        builder: (context, appearance) {
          final dark = appearance.darkFor(
            WidgetsBinding.instance.platformDispatcher.platformBrightness,
          );
          return StudioAppearance(
            dark: dark,
            mode: appearance.mode,
            onMode: _appearanceCubit.setMode,
            child: MaterialApp(
              title: appName,
              debugShowCheckedModeBanner: false,
              theme: studioTheme(Brightness.light),
              darkTheme: studioTheme(Brightness.dark),
              themeMode: dark ? ThemeMode.dark : ThemeMode.light,
              scrollBehavior: const StudioScrollBehavior(),
              builder: (_, child) => UiEffectListener(
                child: StudioLoaderOverlay(
                  child: AppMenuHost(
                    child: RepaintBoundary(key: issueScreenshotKey, child: child),
                  ),
                ),
              ),
              home: AppShell(initialTab: startPreferences.value.openOn),
            ),
          );
        },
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
  Timer? _landscapeHudTimer;
  VoidCallback? _stopVoiceLabels;
  String? _lastMpcEndpoint;
  VoidCallback? _restorePlay;
  final _scaffoldKey = GlobalKey<ScaffoldState>();
  final _mobileKey = GlobalKey<MobilePanelsState>();
  final _canvasKey = GlobalKey();
  final _fileActions = WorkspaceFileActions();

  WorkspaceLayoutCubit get _layout => context.read<WorkspaceLayoutCubit>();

  void _toggleLandscapeHud([bool? show]) {
    _landscapeHudTimer?.cancel();
    final next = show ?? !_layout.state.landscapeHud;
    _layout.setLandscapeHud(next);
    if (next) {
      _landscapeHudTimer = Timer(const Duration(seconds: 4), () {
        if (mounted && _layout.state.landscapeHud) {
          _layout.setLandscapeHud(false);
        }
      });
    }
  }

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addObserver(this);
    lan.lanStatus.addListener(_checkMpcLink);
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (!mounted) return;
      _layout.reset();
      _checkMpcLink();
    });
    if (supportsAppleAgent) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (mounted) {
          _stopVoiceLabels = listenForVoiceLabel(
            (text) => _fileActions.reviewVoiceLabel(
              context,
              ref.read(documentProvider),
              text,
              isClosing: () => _closing,
            ),
          );
        }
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

  void _minimizeAgent() {
    FocusManager.instance.primaryFocus?.unfocus();
    _layout.minimizeAgent();
  }

  void _openAgent({bool voice = false}) {
    _mobileKey.currentState?.collapse();
    _layout.openAgent(voice: voice);
  }

  void _play(StudioDocument doc) {
    if (doc.livePreview) {
      _restorePlay?.call();
      _restorePlay = null;
      doc.setLivePreview(false);
      return;
    }
    final preview = doc.preview;
    final page = doc.projection;
    final values = {...preview.values}, locals = {...preview.locals};
    final overlay = preview.overlay, focus = preview.showFocus;
    final parameter = doc.previewParameter, palette = doc.previewPalette;
    _restorePlay = () {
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

  @override
  Widget build(BuildContext context) {
    final doc = ref.read(documentProvider);
    final shell = ref.watch(documentWorkspaceShellProvider);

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
          await doc.forgetUnsaved();
        }
        await doc.closeSkinProject();
        if (context.mounted) Navigator.of(context).pop();
      } finally {
        _closing = false;
      }
    }

    void back() {
      final layout = _layout.state;
      if (doc.livePreview) {
        _play(doc);
      } else if (MediaQuery.viewInsetsOf(context).bottom > 0) {
        FocusManager.instance.primaryFocus?.unfocus();
      } else if (!layout.focused &&
          !layout.problemsVisible &&
          layout.agentDock != AgentDock.hidden) {
        _minimizeAgent();
      } else if (_mobileKey.currentState?.hasPanel == true && !layout.problemsVisible) {
        _mobileKey.currentState!.collapse();
      } else if (layout.focused || layout.pane != null || layout.problemsVisible) {
        _layout.dismissOverlay();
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
                if (isDesktop && !doc.busy && !doc.livePreview) {
                  _fileActions.openSkinFolder(context, doc);
                }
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
                unawaited(_fileActions.saveProjectChanges(context, doc));
                return KeyEventResult.handled;
              }
              final layout = _layout.state;
              if (event is KeyDownEvent &&
                  event.logicalKey == LogicalKeyboardKey.escape &&
                  (doc.livePreview ||
                      layout.focused ||
                      layout.pane != null ||
                      layout.problemsVisible ||
                      layout.agentDock != AgentDock.hidden ||
                      _mobileKey.currentState?.hasPanel == true)) {
                back();
                return KeyEventResult.handled;
              }
              return KeyEventResult.ignored;
            },
            child: BlocBuilder<WorkspaceLayoutCubit, WorkspaceLayoutState>(
              builder: (context, layout) {
                final isLandscape = MediaQuery.orientationOf(context) == Orientation.landscape;
                final landscapePlay = shell.livePreview && isLandscape;
                final fullDark = layout.focused || shell.livePreview;
                final phoneViewport = MediaQuery.sizeOf(context).width < 670;
                // A phone held sideways gets the phone editor too, which opens this drawer.
                final shortViewport = MediaQuery.sizeOf(context).height < 560;
                return Scaffold(
                  key: _scaffoldKey,
                  backgroundColor: fullDark ? SkinCanvas.compactBackground : null,
                  drawer: (phoneViewport || shortViewport) && !fullDark
                      ? _buildMobileDrawer(context, doc, shell, closeEditor)
                      : null,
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
                            color: phoneViewport
                                ? context.studio.sidebar
                                : Theme.of(context).colorScheme.surface,
                          ),
                        ),
                      SafeArea(
                        top: !landscapePlay,
                        bottom: !landscapePlay,
                        child: LayoutBuilder(
                          builder: (context, bounds) => WorkspaceAgentDock(
                            viewport: bounds,
                            onOpenAgent: _openAgent,
                            onMinimizeAgent: _minimizeAgent,
                            // The panels and the canvas read the document directly, so they
                            // follow every change of it, selection included. The shell above
                            // rebuilds only for the few values it selects.
                            contentBuilder: (content, agentVisible) => ListenableBuilder(
                              listenable: doc,
                              builder: (context, _) => _workspaceContent(
                                doc,
                                shell,
                                layout,
                                content,
                                bounds,
                                closeEditor,
                                back,
                                agentVisible: agentVisible,
                              ),
                            ),
                          ),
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

  Widget _workspaceContent(
    StudioDocument doc,
    WorkspaceShellState shell,
    WorkspaceLayoutState layout,
    BoxConstraints size,
    BoxConstraints viewport,
    VoidCallback closeEditor,
    VoidCallback back, {
    bool agentVisible = false,
  }) {
    // The IME shrinks the Scaffold body. Keep the same inspector subtree
    // while typing, even when the remaining height crosses a breakpoint.
    final keyboard = MediaQuery.viewInsetsOf(context).bottom;
    final phone = viewport.maxHeight + keyboard < 530 || viewport.maxWidth < 670;
    final tablet = !phone && size.maxWidth < 1160;
    final full = layout.focused || shell.livePreview;
    final links = shell.hasQLinkStrip;
    final play = shell.busy || !shell.hasProjection ? null : () => _play(doc);

    final menu = WorkspaceMenu(
      onToggleFullscreen: _layout.toggleFocus,
      onOpen: ({genericMode = false}) =>
          _fileActions.openSkinFolder(context, doc, genericMode: genericMode),
      onExport: ({native = false}) => _fileActions.exportSkin(context, doc, native: native),
      onInspectGeneric: () => _fileActions.inspectGenericFolder(context, doc),
      onOpenSkinZip: () => _fileActions.openSkinZip(context, doc),
      onWorkspaceFile: (action) => _fileActions.workspaceFileAction(context, doc, action),
      onSave: () => _fileActions.saveProjectChanges(context, doc),
      onConfirmArchiveOpen: () => _fileActions.confirmArchiveOpen(context, doc),
      onStartXlFilterTouch: () => _fileActions.startXlFilterTouch(context, doc),
    );

    void inspect() {
      if (!mounted) return;
      _layout.openInspector(tablet: tablet);
      if (phone) {
        WidgetsBinding.instance.addPostFrameCallback(
          (_) => _mobileKey.currentState?.snap(SheetStop.inspector),
        );
      }
    }

    void openPlaceSheet({Offset? origin}) {
      if (!mounted || doc.busy || doc.generic || doc.projection?['editablePage'] != true) return;
      showModalBottomSheet<void>(
        context: context,
        isScrollControlled: true,
        useSafeArea: true,
        showDragHandle: true,
        backgroundColor: context.studio.surface1,
        shape: const RoundedRectangleBorder(
          borderRadius: BorderRadius.vertical(top: Radius.circular(18)),
        ),
        builder: (sheet) => Padding(
          padding: EdgeInsets.only(bottom: MediaQuery.viewInsetsOf(sheet).bottom),
          child: DraggableScrollableSheet(
            initialChildSize: 0.72,
            minChildSize: 0.35,
            maxChildSize: 0.92,
            expand: false,
            builder: (ctx, sc) => SafeArea(
              top: false,
              child: PlacePanel(
                doc: doc,
                origin: origin,
                scrollController: sc,
                onInserted: origin == null ? null : () => Navigator.pop(sheet),
                done: () {
                  Navigator.pop(sheet);
                  inspect();
                },
              ),
            ),
          ),
        ),
      );
    }

    void point() => aiConnection.value != null || appleAgentSelected.value
        ? _openAgent()
        : unawaited(showStudioSettings(context, initialTab: SettingsTab.assistant));

    final properties = layout.placing ? PlacePanel(doc: doc, done: inspect) : Inspector(doc: doc);
    final syncControls = WorkspaceSyncControls(
      doc: doc,
      compact: phone || tablet,
      onOpenZip: () => unawaited(_fileActions.openSkinZip(context, doc)),
      onExportZip: () => showProjectExportDialog(context, doc),
      onOpenFolder: isDesktop ? () => unawaited(_fileActions.openSkinFolder(context, doc)) : null,
      onExportFolder: isDesktop ? () => unawaited(_fileActions.exportSkin(context, doc)) : null,
    );

    final canvas = SkinCanvas(
      key: _canvasKey,
      reviewable: true,
      document: doc,
      compact: phone,
      focused: layout.focused,
      onFocus: _layout.toggleFocus,
      onInspect: inspect,
      onAddAt: (point) => openPlaceSheet(origin: point),
      onSelection: full
          ? null
          : phone
          ? () => _mobileKey.currentState?.peekSelection()
          : (layout.placing || !layout.inspectorVisible || (tablet && layout.pane == null))
          ? inspect
          : null,
      phoneChrome: !phone || full
          ? null
          : (board, modes, viewOptions) => MobilePanels(
              key: _mobileKey,
              doc: doc,
              canvas: board,
              title: shell.activeProjectName,
              keyboard: keyboard > 0,
              canvasModes: modes,
              viewOptions: viewOptions,
              syncControls: syncControls,
              agentVisible: agentVisible,
              onOpenDrawer: () => _scaffoldKey.currentState?.openDrawer(),
              onBack: shell.busy ? null : closeEditor,
              onPlay: play,
              onExport: shell.busy || shell.source == null
                  ? null
                  : () => showProjectExportDialog(context, doc),
              onAdd: shell.busy || shell.generic || !shell.hasProjection ? null : openPlaceSheet,
              onQLinks: shell.busy || !shell.hasQLinks
                  ? null
                  : () => showDialog<void>(
                      context: context,
                      builder: (_) => QLinkEditor(doc: doc),
                    ),
              onAssistant: shell.busy ? null : point,
            ),
    );

    final Widget editor;
    if (full) {
      editor = WorkspacePlayHud(
        canvas: canvas,
        phone: phone,
        onBack: back,
        onToggleLandscapeHud: _toggleLandscapeHud,
      );
    } else if (phone) {
      editor = canvas;
    } else {
      final left = !tablet && layout.sidebarVisible;
      final right = !tablet && layout.inspectorVisible;
      final strip = links && size.maxHeight >= 670;
      final compactActions =
          tablet && (size.maxWidth < 830 || MediaQuery.textScalerOf(context).scale(14) > 18);
      editor = Column(
        children: [
          WorkspaceDesktopBar(
            tablet: tablet,
            compactActions: compactActions,
            onCloseEditor: closeEditor,
            onSave: () => _fileActions.saveProjectChanges(context, doc),
            onPoint: point,
            onAdjust: _minimizeAgent,
            onPlay: () => _play(doc),
            onExport: () => showProjectExportDialog(context, doc),
            syncControls: syncControls,
            menu: menu,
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
                          if (!left && shell.hasMultipleScreens)
                            SizedBox(
                              width: 300,
                              height: 44,
                              child: ScreenPager(
                                doc,
                                Center(
                                  child: Text(
                                    shell.screenName ?? 'Screens',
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
                      SizedBox(width: 336, height: double.infinity, child: properties),
                    ],
                  ],
                ),
                if (tablet && layout.pane != null) ...[
                  GestureDetector(behavior: HitTestBehavior.opaque, onTap: _layout.closePane),
                  Align(
                    alignment: layout.pane == 'Properties'
                        ? Alignment.centerRight
                        : Alignment.centerLeft,
                    child: Material(
                      elevation: 8,
                      color: Theme.of(context).colorScheme.surface,
                      child: SizedBox(
                        width: 318,
                        height: double.infinity,
                        child: layout.pane == 'Properties'
                            ? properties
                            : NavigatorPanel(
                                doc: doc,
                                compact: true,
                                onInspect: inspect,
                                onPicked: _layout.closePane,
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

    return Stack(
      fit: StackFit.expand,
      children: [
        editor,
        if (layout.problemsVisible && !full)
          Positioned(
            left: 0,
            right: 0,
            bottom: phone ? 112 : 0,
            height: math.min(200, size.maxHeight * .65),
            child: Material(
              elevation: 8,
              child: Diagnostics(doc: doc, onClose: () => _layout.setProblemsVisible(false)),
            ),
          ),
        WorkspaceStatusBanner(
          maxHeight: size.maxHeight,
          bottomOffset: phone && !full ? 112 : 12,
          onRetrySave: () => _fileActions.saveProjectChanges(context, doc),
        ),
        const WorkspaceBusyBar(),
      ],
    );
  }

  Widget _buildMobileDrawer(
    BuildContext context,
    StudioDocument doc,
    WorkspaceShellState shell,
    VoidCallback onCloseEditor,
  ) {
    final tokens = context.studio;
    final projectName = shell.activeProjectName;
    final busy = shell.busy;

    void closeAndRun(VoidCallback action) {
      Navigator.of(context).pop();
      action();
    }

    return Drawer(
      backgroundColor: tokens.surface1,
      child: SafeArea(
        child: ListView(
          padding: const EdgeInsets.symmetric(vertical: 8),
          children: [
            Padding(
              padding: EdgeInsets.fromLTRB(
                tokens.spaceLg,
                tokens.spaceSm,
                tokens.spaceLg,
                tokens.spaceMd,
              ),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(
                    projectName,
                    maxLines: 1,
                    overflow: TextOverflow.ellipsis,
                    style: tokens.heading,
                  ),
                ],
              ),
            ),
            ListTile(
              leading: Icon(Icons.arrow_back, color: tokens.textPrimary),
              title: Text('Back to Skins', style: tokens.bodyStrong),
              enabled: !busy,
              onTap: () => closeAndRun(onCloseEditor),
            ),
            Divider(height: 16, color: tokens.borderSubtle),
            ListTile(
              leading: Icon(Icons.fullscreen, color: tokens.textSecondary),
              title: Text('Fullscreen', style: tokens.body),
              onTap: () => closeAndRun(_layout.toggleFocus),
            ),
            ListTile(
              leading: Icon(Icons.ios_share_outlined, color: tokens.textSecondary),
              title: Text('Export skin…', style: tokens.body),
              enabled: !busy,
              onTap: () => closeAndRun(() => showProjectExportDialog(context, doc)),
            ),
            ListTile(
              leading: Icon(Icons.sync_alt_rounded, color: tokens.textSecondary),
              title: Text('Connections & Sync…', style: tokens.body),
              enabled: !busy && shell.source != null,
              onTap: () => closeAndRun(() => showConnectionsDialog(context, doc)),
            ),
            if (supportsAgentDictation && (aiConnection.value != null || appleAgentSelected.value))
              ListTile(
                leading: Icon(Icons.mic_outlined, color: tokens.textSecondary),
                title: Text('Dictate to Agent', style: tokens.body),
                enabled: !busy && shell.hasProjection,
                onTap: () => closeAndRun(() => _openAgent(voice: true)),
              ),
            if (shell.hasQLinks)
              ListTile(
                leading: Icon(Icons.link_rounded, color: tokens.textSecondary),
                title: Text('Q-Link assignments…', style: tokens.body),
                enabled: !busy,
                onTap: () => closeAndRun(
                  () => showDialog<void>(
                    context: context,
                    builder: (_) => QLinkEditor(doc: doc),
                  ),
                ),
              ),
            Divider(height: 16, color: tokens.borderSubtle),
            ListTile(
              leading: Icon(Icons.settings_outlined, color: tokens.textSecondary),
              title: Text('Settings…', style: tokens.body),
              onTap: () => closeAndRun(() => showStudioSettings(context)),
            ),
          ],
        ),
      ),
    );
  }
}
