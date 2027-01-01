// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async' show unawaited;
import 'dart:convert';
import 'dart:math' as math;

import 'app_name.dart';
import 'features/skin_studio/new_skin_screen.dart';
import 'features/skin_studio/open_scene.dart';
import 'last_skin.dart';
import 'project_thumbnail.dart';
import 'mpc/lan_stub.dart' if (dart.library.io) 'mpc/lan_dialog.dart' as lan;
import 'mpc/mpc_picker_stub.dart' if (dart.library.io) 'mpc/mpc_picker_dialog.dart' as mpc_picker;
import 'mpc/project_link.dart';
import 'mpc/lan_backup.dart';
import 'core/plugin_export_layout.dart' show PluginFiles;
import 'issue_report.dart';
import 'github_accounts.dart' show savedGitHubRepoCount;
import 'github_picker_dialog.dart' show showAddGitHubRepoFlow, showGitHubImportPicker;
import 'project_export_dialog.dart';
import 'widgets/add_project_dialog.dart';
import 'widgets/app_menu.dart';
import 'widgets/onboarding_dialog.dart';
import 'widgets/page_header.dart';
import 'widgets/studio_chrome.dart';
import 'widgets/studio_settings_dialog.dart';

import 'package:file_picker/file_picker.dart';
import 'package:flutter/foundation.dart'
    as platform
    show kIsWeb, defaultTargetPlatform, TargetPlatform;
import 'package:flutter/services.dart' show LogicalKeyboardKey, MethodChannel;
import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import 'state/project_library_cubit.dart';

import 'core/parameter_catalogue.dart';
import 'document.dart';
import 'core/skin_document.dart' as native;
import 'core/lossless_json.dart' show get;
import 'core/skin_projects.dart' show composeScreen, duplicateProject;
import 'platform/store_image.dart' show ThumbnailImages;
import 'main.dart';
import 'studio_theme.dart';
import 'platform/platform_info.dart';
import 'platform/skin_store_default.dart';
import 'tool_bridge.dart';

String projectStore() => p.posix.join(storeRoot(), 'projects');

/// Opens a saved or newly imported skin in the editor and returns when the
/// editor closes. False when it did not open; the library then holds the reason.
Future<bool> openSkinRecord(BuildContext context, WidgetRef ref, Json record) async {
  final library = context.read<ProjectLibraryCubit>();
  final doc = ref.read(documentProvider);
  final project = {...record};
  final incoming = project.remove('mpcIncoming');
  final link = project.remove('mpcLink');
  // A skin made from a scene opens in the scene editor. An incoming MPC copy goes to the classic one.
  if (incoming == null) {
    var shown = false;
    try {
      shown = await openSceneProject(context, project);
    } catch (e) {
      if (!library.isClosed) library.setError('Could not open the scene of this skin. $e');
    }
    if (!context.mounted) return false;
    if (shown) {
      await rememberSkin(project);
      if (!library.isClosed) await library.refresh();
      return true;
    }
  }
  final opened = await library.runGuarded(
    'open this skin',
    () async {
      await doc.openSkinProject(project);
      // Opening reports failures on the document; the editor must not open on the old skin.
      if (!identical(doc.activeProject, project)) {
        throw BridgeException(doc.error ?? 'The project did not open.');
      }
      if (incoming is PluginFiles && link is MpcProjectLink) {
        await doc.takeMpcSkin(incoming, expectedRevision: doc.inspection!['revision'] as String);
        await saveMpcLink(project['path'] as String, link);
      }
      return project;
    },
    blocking: true,
    reportBusy: true,
    label: 'Opening skin…',
  );
  if (opened == null || !context.mounted) return false;
  await rememberSkin(project);
  if (!context.mounted) return false;
  await Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => const Workspace()));
  if (project['path'] case final String path) {
    invalidateProjectThumbnail(path);
  }
  if (!library.isClosed) await library.refresh();
  return true;
}

const _projectFolderChannel = MethodChannel('org.synthyboy.skin_studio/project_folder');
bool get _iosFolderPicker =>
    !platform.kIsWeb && platform.defaultTargetPlatform == platform.TargetPlatform.iOS;

/// Start a blank skin, import an existing one, or return to an earlier project.
class ProjectsScreen extends ConsumerStatefulWidget {
  const ProjectsScreen({super.key, this.embedded = false, this.headerActions = const []});

  final bool embedded;

  /// Actions of the application shell, shown after the page's own.
  final List<Widget> headerActions;

  @override
  ConsumerState<ProjectsScreen> createState() => _ProjectsScreenState();
}

class _ProjectsScreenState extends ConsumerState<ProjectsScreen> {
  ProjectLibraryCubit get _library => context.read<ProjectLibraryCubit>();
  List<Json> get projects => _library.state.projects;
  bool get working => _library.state.working;
  bool get loaded => _library.state.loaded;
  String? get error => _library.state.error;

  final _search = TextEditingController();

  @override
  void dispose() {
    _search.dispose();
    super.dispose();
  }

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (!mounted) return;
      _library.refresh();
    });
  }

  Future<void> _guard(
    String operation,
    Future<Json?> Function() action, {
    bool blocking = false,
    bool reportBusy = false,
    String? label,
  }) async {
    if (working || !mounted) return;
    final record = await _library.runGuarded(
      operation,
      action,
      blocking: blocking,
      reportBusy: reportBusy,
      label: label,
    );
    if (record != null && mounted) {
      await openSkinRecord(context, ref, record);
    }
  }


  Future<void> _openOnboarding({required bool auto}) {
    final onAddMpc = lan.lanAvailable
        ? () async {
            await mpc_picker.showAddMpcFlow(context);
          }
        : null;
    final onAddGitHub = !platform.kIsWeb
        ? () async {
            await showAddGitHubRepoFlow(context);
          }
        : null;
    return auto
        ? maybeShowOnboarding(
            context,
            onAddMpc: onAddMpc,
            onAddGitHub: onAddGitHub,
            savedMpcCount: mpc_picker.savedMpcCount,
            savedGitHubCount: savedGitHubRepoCount,
            showMpc: lan.lanAvailable,
            showGitHub: !platform.kIsWeb,
            showFolder: isDesktop || _iosFolderPicker,
            onImport: _runChoice,
          )
        : showOnboarding(
            context,
            onAddMpc: onAddMpc,
            onAddGitHub: onAddGitHub,
            savedMpcCount: mpc_picker.savedMpcCount,
            savedGitHubCount: savedGitHubRepoCount,
            showMpc: lan.lanAvailable,
            showGitHub: !platform.kIsWeb,
            showFolder: isDesktop || _iosFolderPicker,
            onImport: _runChoice,
          );
  }

  Future<void> _newSkin() async {
    final name = await showDialog<String>(context: context, builder: (_) => const _NameDialog());
    if (name == null || !mounted) return;
    await _guard(
      'create this skin',
      () async => await ref.read(documentProvider).bridge.call('projectNew', {
        'store': projectStore(),
        'name': name,
      }) as Json,
    );
  }

  /// The described skin: questions, variants, then the created project in its editor.
  Future<void> _designSkin() async {
    final result = await Navigator.of(context).push(
      MaterialPageRoute<NewSkinResult>(
        builder: (_) => NewSkinScreen(projects: projects, store: projectStore()),
      ),
    );
    if (result == null || !mounted) return;
    if (result.startEmpty) return _newSkin();
    await _library.refresh();
    if (mounted) await openSkinRecord(context, ref, result.record!);
  }

  Future<void> _add() async {
    var backups = <LanBackup>[];
    if (lan.lanAvailable) {
      try {
        backups = await listLanBackups();
      } catch (e) {
        if (mounted) _library.setError('Could not list MPC backups. $e');
      }
      if (!mounted || working) return;
    }
    final choice = await showAddProjectDialog(
      context,
      showFolder: isDesktop || _iosFolderPicker,
      showGitHub: !platform.kIsWeb,
      showMpc: lan.lanAvailable,
      showCompose: isDesktop,
      hasBackups: backups.isNotEmpty,
    );
    if (choice == null || !mounted) return;
    await _runChoice(choice, backups: backups);
  }

  Future<void> _runChoice(
    AddProjectChoice choice, {
    List<LanBackup> backups = const <LanBackup>[],
  }) async {
    if (!mounted) return;
    if (choice == AddProjectChoice.backups) {
      await _guard('open this MPC backup', () async {
        final backup = await showDialog<LanBackup>(
          context: context,
          builder: (c) {
            final tokens = c.studio;
            return StudioModal(
              title: 'MPC backups',
              titleIcon: Icons.backup_outlined,
              width: 420,
              child: SingleChildScrollView(
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    for (final item in backups)
                      ListTile(
                        dense: true,
                        shape: RoundedRectangleBorder(
                          borderRadius: BorderRadius.circular(tokens.radiusSm),
                        ),
                        onTap: () => Navigator.pop(c, item),
                        title: Text(item.label, style: tokens.bodyStrong),
                        subtitle: Text(item.timestamp, style: tokens.caption),
                      ),
                  ],
                ),
              ),
            );
          },
        );
        if (backup == null || !mounted) return null;
        return backup.open(projectStore());
      });
      return;
    }
    if (choice == AddProjectChoice.mpc) {
      await _guard('connect to MPC', () => mpc_picker.showMpcImportPicker(context));
      return;
    }
    if (choice == AddProjectChoice.newSkin) {
      await _newSkin();
      return;
    }
    if (choice == AddProjectChoice.github) {
      await _guard(
        'import this skin from GitHub',
        () => showGitHubImportPicker(context, projectStore()),
      );
      return;
    }
    await _guard('import this skin', () async {
      final bridge = ref.read(documentProvider).bridge;
      final args = <String, dynamic>{'store': projectStore()};
      if (choice == AddProjectChoice.compose) {
        final root = await FilePicker.platform.getDirectoryPath(
          dialogTitle: 'Choose the skin folder containing TUI.json',
        );
        if (root == null || !mounted) return null;
        final screens = await native.screenDocuments(appStore, root);
        if (!mounted) return null;
        final position = await showDialog<int>(
          context: context,
          builder: (c) {
            final tokens = c.studio;
            return StudioModal(
              title: 'Source screen',
              titleIcon: Icons.layers_outlined,
              width: 420,
              child: SingleChildScrollView(
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    for (var i = 0; i < screens.length; i++)
                      ListTile(
                        dense: true,
                        autofocus: i == 0,
                        shape: RoundedRectangleBorder(
                          borderRadius: BorderRadius.circular(tokens.radiusSm),
                        ),
                        title: Text("${get(screens[i].$3, 'tabName')}", style: tokens.bodyStrong),
                        trailing: Text(
                          '${screens[i].$1 + 1} · ${screens[i].$2 + 1}',
                          style: tokens.caption,
                        ),
                        onTap: () => Navigator.pop(c, i),
                      ),
                  ],
                ),
              ),
            );
          },
        );
        if (position == null || !mounted) return null;
        final (tab, screen, data) = screens[position];
        final entries = get(get(data, 'componentDefinition'), 'componentsData') as List;
        final page = await native.project(appStore, root, tab, screen);
        if (!mounted) return null;
        final selection = await showDialog<(Set<int>, bool, bool)>(
          context: context,
          builder: (c) => _Composer(root, page, [
            for (final item in entries) get(get(item, 'componentData'), 'name') as String,
          ]),
        );
        if (selection == null) return null;
        return composeScreen(
          appStore,
          projectStore(),
          root,
          page,
          selection.$1,
          selection.$2,
          selection.$3,
        );
      }
      if (choice == AddProjectChoice.folder) {
        if (_iosFolderPicker) {
          final selection = await _projectFolderChannel.invokeMapMethod<String, String>('pick');
          if (selection == null) return null;
          final id = selection['id'];
          try {
            final path = selection['path'];
            if (path == null || id == null) {
              throw const BridgeException('The folder could not be opened.');
            }
            if (!mounted) return null;
            return await bridge.call('projectImport', {...args, 'source': path}) as Json;
          } finally {
            if (id != null) await _projectFolderChannel.invokeMethod<void>('release', id);
          }
        }
        final path = await FilePicker.platform.getDirectoryPath(
          dialogTitle: 'Choose a project, skin or plugin folder',
        );
        if (path == null || !mounted) return null;
        args['source'] = path;
      } else {
        final tui = choice == AddProjectChoice.tui;
        final picked = await FilePicker.platform.pickFiles(
          dialogTitle: tui ? 'Choose TUI.json' : 'Choose a ZIP file',
          type: FileType.custom,
          allowedExtensions: tui ? const ['json'] : const ['zip'],
          withData: platform.kIsWeb,
        );
        final file = picked?.files.single;
        if (file == null || !mounted) return null;
        final name = file.name.toLowerCase();
        if (tui ? name != 'tui.json' : p.extension(name) != '.zip') {
          throw BridgeException(tui ? 'Choose TUI.json.' : 'Choose a ZIP file.');
        }
        if (isDesktop) {
          if (file.path == null) throw const BridgeException('Choose a file on this computer.');
          args['source'] = file.path;
        } else {
          if (file.size > 256 * 1024 * 1024) throw const BridgeException('The file is too large.');
          final bytes = file.bytes ?? (file.path == null ? null : await appStore.read(file.path!));
          if (bytes == null) throw const BridgeException('The file could not be read.');
          args['bytes'] = bytes;
          args['fileName'] = file.name;
        }
      }
      return await bridge.call('projectImport', args) as Json;
    });
  }

  int _created(Json record) {
    final seconds = record['created'];
    return seconds is int && seconds > 0 && seconds < 8640000000000 ? seconds : 0;
  }

  String _title(Json record) {
    final name = record['name']?.toString().trim() ?? '';
    return name.isEmpty ? 'Untitled skin' : name;
  }

  String _details(Json record, bool duplicate) {
    // Tab and screen counts in project.json describe the original import.
    // They can be out of date as soon as the user edits the layout.
    final parts = <String>[];
    if (record['format'] == 'native' && record['parameterCatalogue'] != null) {
      try {
        parts.add(ParameterCatalogue.parse(record['parameterCatalogue']).name);
      } on BridgeException {
        parts.add('Check plugin settings');
      }
    }
    final source = record['source'];
    if (duplicate && source is String && source.isNotEmpty) {
      parts.add(p.posix.basename(source.replaceAll('\\', '/')));
    }
    final seconds = _created(record);
    if (seconds > 0) {
      final created = DateTime.fromMillisecondsSinceEpoch(seconds * 1000);
      final locale = MaterialLocalizations.of(context);
      final time = duplicate ? ' ${locale.formatTimeOfDay(TimeOfDay.fromDateTime(created))}' : '';
      parts.add('Created ${locale.formatShortDate(created)}$time');
    }
    return parts.join(' · ');
  }

  Future<void> _chooseCatalogue(Json record, String title) async {
    final choice = await showDialog<String>(
      context: context,
      builder: (c) {
        final tokens = c.studio;
        return StudioModal(
          title: 'Plugin for $title',
          titleIcon: Icons.extension_outlined,
          width: 420,
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              ListTile(
                shape: RoundedRectangleBorder(
                  borderRadius: BorderRadius.circular(tokens.radiusSm),
                ),
                onTap: () => Navigator.pop(c, 'plain'),
                title: Text('No plugin', style: tokens.bodyStrong),
                subtitle: Text('Use numbered parameters', style: tokens.caption),
              ),
              ListTile(
                shape: RoundedRectangleBorder(
                  borderRadius: BorderRadius.circular(tokens.radiusSm),
                ),
                onTap: () => Navigator.pop(c, 'import'),
                title: Text('Import plugin catalogue', style: tokens.bodyStrong),
                subtitle: Text('Choose the plugin’s JSON parameter list', style: tokens.caption),
              ),
            ],
          ),
        );
      },
    );
    if (choice == null || !mounted) return;
    await _guard('update the plugin settings', () async {
      var binding = ParameterCatalogue.none;
      if (choice == 'import') {
        final file = (await FilePicker.platform.pickFiles(
          type: FileType.custom,
          allowedExtensions: ['json'],
          withData: true,
        ))?.files.single;
        if (file == null) return null;
        final bytes = file.bytes;
        if (bytes == null || bytes.length > 4 * 1024 * 1024) {
          throw const BridgeException('Choose a readable JSON catalogue up to 4 MiB.');
        }
        binding = ParameterCatalogue.fromHost(
          jsonDecode(utf8.decode(bytes)),
          fallback: p.basenameWithoutExtension(file.name),
        );
      }
      await binding.save(appStore, record);
      if (record['path'] case final String path) {
        invalidateProjectThumbnail(path);
      }
      return null;
    });
  }

  Future<void> _delete(Json record, String title) async {
    final ok = await showDialog<bool>(
      context: context,
      builder: (c) {
        final tokens = c.studio;
        return StudioModal(
          title: 'Delete “$title”?',
          titleIcon: Icons.delete_outline,
          width: 420,
          footer: Row(
            mainAxisAlignment: MainAxisAlignment.end,
            children: [
              TextButton(
                autofocus: true,
                onPressed: () => Navigator.pop(c, false),
                child: const Text('Cancel'),
              ),
              SizedBox(width: tokens.spaceSm),
              FilledButton(
                onPressed: () => Navigator.pop(c, true),
                child: const Text('Delete'),
              ),
            ],
          ),
          child: Text(
            'This removes the project and its edits. Any original files stay where they are.',
            style: tokens.body,
          ),
        );
      },
    );
    if (ok != true || !mounted) return;
    await _guard('delete this project', () async {
      await ref.read(documentProvider).bridge.call('projectDelete', {
        'store': projectStore(),
        'id': record['id'],
      });
      if (record['path'] case final String path) {
        invalidateProjectThumbnail(path);
      }
      return null;
    });
  }

  Future<void> _rename(Json record) async {
    final name = await showDialog<String>(
      context: context,
      builder: (_) => _NameDialog(initial: _title(record)),
    );
    if (!mounted || name == null || name == record['name']) return;
    await _guard('rename this project', () async {
      await ref.read(bridgeProvider).call('projectRename', {
        'store': projectStore(),
        'id': record['id'],
        'expectedName': record['name'] ?? '',
        'name': name,
      });
      if (record['path'] case final String path) {
        invalidateProjectThumbnail(path);
      }
      return null;
    });
  }

  Widget _options(Json record, String title) => PopupMenuButton<String>(
    tooltip: 'Options for $title',
    enabled: !working,
    padding: EdgeInsets.zero,
    iconSize: 18,
    icon: Icon(
      Icons.more_horiz,
      size: 18,
      color: Theme.of(context).colorScheme.onSurfaceVariant,
    ),
    onSelected: (choice) async {
      if (choice == 'duplicate') {
        await _guard(
          'duplicate this project',
          () => duplicateProject(appStore, projectStore(), record['id'] as String),
        );
      }
      if (choice == 'rename') await _rename(record);
      if (choice == 'export') {
        await _guard('export this project', () async {
          await showSavedProjectExportDialog(context, record);
          return null;
        });
      }
      if (choice == 'plugin') await _chooseCatalogue(record, title);
      if (choice == 'delete') await _delete(record, title);
    },
    itemBuilder: (_) => [
      const PopupMenuItem(value: 'duplicate', child: Text('Duplicate')),
      const PopupMenuItem(value: 'rename', child: Text('Rename')),
      const PopupMenuItem(value: 'export', child: Text('Export…')),
      if (record['format'] == 'native')
        const PopupMenuItem(value: 'plugin', child: Text('Plugin settings')),
      const PopupMenuDivider(),
      PopupMenuItem(
        value: 'delete',
        child: Text('Delete project', style: TextStyle(color: Theme.of(context).colorScheme.error)),
      ),
    ],
  );

  Widget _list() {
    if (!loaded) return const Center(child: CircularProgressIndicator());
    final titles = projects.map(_title).toList();
    final reserved = <String>{};
    final duplicates = <String>{};
    for (final key in titles.map((name) => name.toLowerCase())) {
      if (!reserved.add(key)) duplicates.add(key);
    }
    // Leave actual names such as "Bass (1)" available to their owners.
    final next = <String, int>{};
    for (var index = titles.length - 1; index >= 0; index--) {
      final key = titles[index].toLowerCase();
      if (!duplicates.contains(key)) continue;
      var number = next[key] ?? 1;
      while (!reserved.add('$key ($number)')) {
        number++;
      }
      next[key] = number + 1;
      titles[index] = '${titles[index]} ($number)';
    }
    final query = _search.text.trim().toLowerCase();
    final shown = [
      for (var index = 0; index < projects.length; index++)
        if (query.isEmpty ||
            '${titles[index]} ${_details(projects[index], false)}'.toLowerCase().contains(query))
          index,
    ];
    return LayoutBuilder(
      builder: (context, bounds) {
        final narrow = bounds.maxWidth < 600;
        final hPad = narrow ? 16.0 : 32.0;
        final gap = narrow ? 12.0 : 20.0;
        final usableWidth = math.max(120.0, bounds.maxWidth - hPad * 2);
        final columns = math.max(1, ((usableWidth + gap) / (narrow ? 164 : 264)).floor());
        final tileWidth = (usableWidth - gap * (columns - 1)) / columns;
        // Match the native MPC artboard. The caption sits outside the preview.
        const previewAspect = 1280 / 628;
        final previewHeight = tileWidth / previewAspect;
        final corners = BorderRadius.circular(narrow ? 8 : 10);
        final caption = narrow ? 54.0 : 58.0;
        if (projects.isEmpty) {
          final colours = Theme.of(context).colorScheme;
          return Center(
            child: Padding(
              padding: const EdgeInsets.all(24),
              child: Column(
                mainAxisSize: MainAxisSize.min,
                children: [
                  Icon(Icons.layers_outlined, size: 40, color: colours.onSurfaceVariant),
                  const SizedBox(height: 12),
                  Text(
                    'No projects yet',
                    style: TextStyle(
                      fontSize: 15,
                      fontWeight: FontWeight.w600,
                      color: colours.onSurface,
                    ),
                  ),
                  const SizedBox(height: 4),
                  Text(
                    'Use New skin or Import ZIP above.',
                    style: TextStyle(fontSize: 12.5, color: colours.onSurfaceVariant),
                  ),
                ],
              ),
            ),
          );
        }
        if (shown.isEmpty) {
          return Center(
            child: Text('No skins match “${_search.text.trim()}”.', style: context.studio.body),
          );
        }
        return GridView.builder(
          padding: EdgeInsets.fromLTRB(hPad, 4, hPad, 28),
          gridDelegate: SliverGridDelegateWithFixedCrossAxisCount(
            crossAxisCount: columns,
            crossAxisSpacing: gap,
            mainAxisSpacing: gap,
            mainAxisExtent: previewHeight + caption,
          ),
          itemCount: shown.length,
          itemBuilder: (context, position) {
            final index = shown[position];
            final record = projects[index];
            final title = titles[index];
            final details = _details(record, title != _title(record));

            return _ProjectCard(
              key: ValueKey("project-${record['id']}"),
              title: title,
              details: details,
              corners: corners,
              captionHeight: caption,
              enabled: !working,
              onTap: () => _guard('open this project', () async => record),
              preview: ProjectThumbnail(record: record),
              trailing: _options(record, title),
            );
          },
        );
      },
    );
  }

  Widget _searchField() => TextField(
    controller: _search,
    onChanged: (_) => setState(() {}),
    decoration: InputDecoration(
      hintText: 'Search',
      suffixIcon: _search.text.isEmpty
          ? null
          : IconButton(
              tooltip: 'Clear search',
              iconSize: 16,
              onPressed: () => setState(_search.clear),
              icon: const Icon(Icons.close),
            ),
    ),
  );

  void _import(AddProjectChoice choice) => unawaited(_runChoice(choice));

  /// The page's own actions: everything in a row on wide windows, New skin and a menu otherwise.
  List<Widget> _actions(bool compact) {
    final newSkin = FilledButton(
      onPressed: working ? null : () => unawaited(_designSkin()),
      child: const Text('New skin'),
    );
    if (compact) {
      return [
        newSkin,
        PopupMenuButton<VoidCallback>(
          tooltip: 'More import sources',
          enabled: !working,
          onSelected: (action) => action(),
          itemBuilder: (_) => [
            PopupMenuItem(
              value: () => _import(AddProjectChoice.zip),
              child: const Text('Import ZIP'),
            ),
            if (isDesktop)
              PopupMenuItem(
                value: () => _import(AddProjectChoice.compose),
                child: const Text('Build from MPC screen'),
              ),
            PopupMenuItem(value: () => unawaited(_add()), child: const Text('Other sources…')),
          ],
        ),
      ];
    }
    return [
      SizedBox(width: 200, child: _searchField()),
      OutlinedButton(
        onPressed: working ? null : () => _import(AddProjectChoice.zip),
        child: const Text('Import ZIP'),
      ),
      if (isDesktop)
        OutlinedButton(
          onPressed: working ? null : () => _import(AddProjectChoice.compose),
          child: const Text('Build from MPC screen'),
        ),
      IconButton(
        tooltip: 'More import sources',
        onPressed: working ? null : () => unawaited(_add()),
        icon: const Icon(Icons.more_horiz),
      ),
      newSkin,
    ];
  }

  @override
  Widget build(BuildContext context) {
    final colours = Theme.of(context).colorScheme;
    final narrow = MediaQuery.sizeOf(context).width < 600;
    final compact = MediaQuery.sizeOf(context).width < 1100;
    final hPad = narrow ? 16.0 : 32.0;

    final body = BlocBuilder<ProjectLibraryCubit, ProjectLibraryState>(
      builder: (context, libraryState) => Center(
        child: ConstrainedBox(
          constraints: const BoxConstraints(maxWidth: 1384),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              PageHeader(
                title: 'Skins',
                chip: !loaded || narrow
                    ? null
                    : '${projects.length} ${projects.length == 1 ? 'project' : 'projects'}',
                actions: [..._actions(compact), ...widget.headerActions],
              ),
              SizedBox(height: narrow ? 8 : 16),
              if (compact && libraryState.projects.isNotEmpty)
                Padding(
                  padding: EdgeInsets.fromLTRB(hPad, 0, hPad, 12),
                  child: _searchField(),
                ),
              if (libraryState.working)
                Padding(
                  padding: EdgeInsets.symmetric(horizontal: hPad),
                  child: const LinearProgressIndicator(minHeight: 2),
                ),
              if (libraryState.error != null)
                Padding(
                  padding: EdgeInsets.fromLTRB(hPad, 0, hPad, 12),
                  child: Row(
                    children: [
                      Expanded(
                        child: ConstrainedBox(
                          constraints: BoxConstraints(
                            maxHeight: MediaQuery.sizeOf(context).height * .2,
                          ),
                          child: SingleChildScrollView(
                            child: Text(
                              libraryState.error!,
                              style: TextStyle(color: colours.error, fontSize: 13),
                            ),
                          ),
                        ),
                      ),
                      if (!libraryState.loaded || libraryState.projects.isEmpty)
                        IconButton(
                          tooltip: 'Reload projects',
                          onPressed: libraryState.working
                              ? null
                              : () {
                                  _library.setError(null);
                                  _library.refresh(showLoader: true);
                                },
                          icon: const Icon(Icons.refresh),
                        ),
                      IconButton(
                        tooltip: 'Dismiss',
                        onPressed: () => _library.setError(null),
                        icon: const Icon(Icons.close),
                      ),
                    ],
                  ),
                ),
              Expanded(child: _list()),
            ],
          ),
        ),
      ),
    );

    if (widget.embedded) return body;

    final scaffold = Scaffold(
      backgroundColor: colours.surfaceContainerLow,
      appBar: AppBar(
        centerTitle: false,
        titleSpacing: hPad,
        title: const Text(
          'Skin Editor',
          overflow: TextOverflow.ellipsis,
          style: TextStyle(fontWeight: FontWeight.w700, fontSize: 16),
        ),
        actions: [
          if (!narrow && !isMacOs)
            IconButton(
              tooltip: 'Setup guide',
              onPressed: () => unawaited(_openOnboarding(auto: false)),
              icon: const Icon(Icons.help_outline, size: 20),
            ),
          if (!isMacOs)
          IconButton(
            tooltip: 'Settings',
            onPressed: () => showStudioSettings(
              context,
              onOpenOnboarding: () => unawaited(_openOnboarding(auto: false)),
            ),
            icon: const Icon(Icons.settings_outlined, size: 20),
          ),
          if (!narrow && !isMacOs)
            IconButton(
              tooltip: 'Report a problem',
              onPressed: () => showIssueReporter(context),
              icon: const Icon(Icons.bug_report_outlined, size: 20),
            ),
          if (!isMacOs) const StudioThemeButton(),
          SizedBox(width: narrow ? 8 : 20),
        ],
      ),
      body: SafeArea(child: body),
    );
    if (!isMacOs) return scaffold;
    final appearance = StudioAppearance.of(context);
    return ScreenMenus(
      menus: [
        PlatformMenu(
          label: appName,
          menus: [
            if (PlatformProvidedMenuItem.hasMenu(PlatformProvidedMenuItemType.about))
              const PlatformProvidedMenuItem(type: PlatformProvidedMenuItemType.about),
            PlatformMenuItem(
              label: 'Settings…',
              shortcut: const SingleActivator(LogicalKeyboardKey.comma, meta: true),
              onSelected: () => showStudioSettings(
                context,
                onOpenOnboarding: () => unawaited(_openOnboarding(auto: false)),
              ),
            ),
            if (PlatformProvidedMenuItem.hasMenu(PlatformProvidedMenuItemType.quit))
              const PlatformProvidedMenuItem(type: PlatformProvidedMenuItemType.quit),
          ],
        ),
        PlatformMenu(
          label: 'File',
          menus: [
            PlatformMenuItem(
              label: 'Add / Import Project…',
              shortcut: const SingleActivator(LogicalKeyboardKey.keyN, meta: true),
              onSelected: working ? null : _add,
            ),
          ],
        ),
        if (appearance != null)
          PlatformMenu(
            label: 'View',
            menus: [
              PlatformMenuItem(
                label: appearance.dark ? 'Switch to Light Mode' : 'Switch to Dark Mode',
                onSelected: appearance.onToggle,
              ),
            ],
          ),
        PlatformMenu(
          label: 'Help',
          menus: [
            PlatformMenuItem(
              label: 'Setup Guide',
              onSelected: () => unawaited(_openOnboarding(auto: false)),
            ),
            PlatformMenuItem(
              label: 'Report a Problem…',
              onSelected: () => showIssueReporter(context),
            ),
          ],
        ),
      ],
      child: scaffold,
    );
  }
}

class _ProjectCard extends StatefulWidget {
  const _ProjectCard({
    super.key,
    required this.title,
    required this.details,
    required this.corners,
    required this.captionHeight,
    required this.enabled,
    required this.onTap,
    required this.preview,
    required this.trailing,
  });

  final String title;
  final String details;
  final BorderRadius corners;
  final double captionHeight;
  final bool enabled;
  final VoidCallback onTap;
  final Widget preview;
  final Widget trailing;

  @override
  State<_ProjectCard> createState() => _ProjectCardState();
}

class _ProjectCardState extends State<_ProjectCard> {
  bool _hovered = false;

  @override
  Widget build(BuildContext context) {
    final colours = Theme.of(context).colorScheme;
    final borderColor = _hovered
        ? colours.primary.withValues(alpha: 0.65)
        : colours.outlineVariant;

    return MouseRegion(
      onEnter: (_) => setState(() => _hovered = true),
      onExit: (_) => setState(() => _hovered = false),
      child: Material(
        color: _hovered ? colours.surfaceContainerHigh : colours.surfaceContainer,
        shape: RoundedRectangleBorder(
          borderRadius: widget.corners,
          side: BorderSide(color: borderColor),
        ),
        clipBehavior: Clip.antiAlias,
        child: InkWell(
          onTap: widget.enabled ? widget.onTap : null,
          hoverColor: Colors.transparent,
          child: Semantics(
            label: 'Open ${widget.title}',
            button: true,
            child: Column(
              children: [
                Expanded(
                  child: ColoredBox(
                    color: context.studio.canvasBg,
                    child: SizedBox.expand(child: widget.preview),
                  ),
                ),
                Divider(height: 1, thickness: 1, color: colours.outlineVariant),
                SizedBox(
                  height: widget.captionHeight,
                  child: Row(
                    children: [
                      Expanded(
                        child: Tooltip(
                          message: widget.details.isEmpty
                              ? widget.title
                              : '${widget.title}\n${widget.details}',
                          child: Padding(
                            padding: const EdgeInsets.fromLTRB(12, 6, 4, 6),
                            child: Column(
                              mainAxisAlignment: MainAxisAlignment.center,
                              crossAxisAlignment: CrossAxisAlignment.start,
                              children: [
                                Text(
                                  widget.title,
                                  maxLines: 1,
                                  overflow: TextOverflow.ellipsis,
                                  style: TextStyle(
                                    fontWeight: FontWeight.w600,
                                    fontSize: 13.5,
                                    color: colours.onSurface,
                                  ),
                                ),
                                if (widget.details.isNotEmpty) ...[
                                  const SizedBox(height: 1),
                                  Text(
                                    widget.details,
                                    maxLines: 1,
                                    overflow: TextOverflow.ellipsis,
                                    style: TextStyle(
                                      fontSize: 11,
                                      color: colours.onSurfaceVariant,
                                    ),
                                  ),
                                ],
                              ],
                            ),
                          ),
                        ),
                      ),
                      Padding(
                        padding: const EdgeInsets.only(right: 4),
                        child: widget.trailing,
                      ),
                    ],
                  ),
                ),
              ],
            ),
          ),
        ),
      ),
    );
  }
}

class _NameDialog extends StatefulWidget {
  const _NameDialog({this.initial});
  final String? initial;
  @override
  State<_NameDialog> createState() => _NameDialogState();
}

class _NameDialogState extends State<_NameDialog> {
  late final controller = TextEditingController(text: widget.initial)
    ..selection = TextSelection(baseOffset: 0, extentOffset: widget.initial?.length ?? 0);
  void _create() {
    if (widget.initial != null && controller.text.trim().isEmpty) return;
    Navigator.pop(context, controller.text.trim());
  }

  @override
  void dispose() {
    controller.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return StudioModal(
      title: widget.initial == null ? 'New skin' : 'Rename project',
      titleIcon: widget.initial == null ? Icons.add_box_outlined : Icons.edit_outlined,
      width: 420,
      footer: Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
          SizedBox(width: tokens.spaceSm),
          ValueListenableBuilder<TextEditingValue>(
            valueListenable: controller,
            builder: (_, value, _) => FilledButton(
              onPressed: widget.initial != null && value.text.trim().isEmpty ? null : _create,
              child: Text(widget.initial == null ? 'Create' : 'Rename'),
            ),
          ),
        ],
      ),
      child: SingleChildScrollView(
        child: TextField(
          controller: controller,
          autofocus: true,
          onSubmitted: (_) => _create(),
          decoration: const InputDecoration(labelText: 'Project name', hintText: 'New skin'),
        ),
      ),
    );
  }
}

class _Composer extends ConsumerStatefulWidget {
  const _Composer(this.root, this.page, this.names);
  final String root;
  final Json page;
  final List<String> names;
  @override
  ConsumerState<_Composer> createState() => _ComposerState();
}

class _ComposerState extends ConsumerState<_Composer> {
  late final renderer = StudioDocument(ref.read(documentProvider).bridge);
  final layers = <int>{};
  bool background = false, links = false;
  @override
  void dispose() {
    renderer.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final page = widget.page;
    final names = widget.names;
    final colour = page['background']?['unfocussed']?['colour'];

    renderer.preview.defaults = {
      for (final e in (page['defaults'] as Map).entries) int.parse(e.key): e.value,
    };
    final preview = renderScreen(renderer, {
      ...page,
      if (!background)
        'background': {
          'unfocussed': {'colour': 'ff151921'},
        },
      'nodes': [
        for (final node in page['nodes'] as List)
          if (layers.contains(node['topIndex'])) node,
      ],
    }, widget.root);
    return Dialog(
      child: Padding(
        padding: const EdgeInsets.all(20),
        child: Column(
          children: [
            Row(
              children: [
                Expanded(
                  child: Text(
                    "${page['name']}  ·  ${layers.length} of ${names.length} layers",
                    style: Theme.of(context).textTheme.titleLarge,
                  ),
                ),
                TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
                FilledButton(
                  onPressed: layers.isEmpty
                      ? null
                      : () => Navigator.pop(context, (layers, background, links)),
                  child: const Text('Create project'),
                ),
              ],
            ),
            const Divider(),
            Expanded(
              child: LayoutBuilder(
                builder: (_, bounds) {
                  final wide = bounds.maxWidth >= 1000;
                  final grid = GridView.builder(
                    gridDelegate: SliverGridDelegateWithFixedCrossAxisCount(
                      crossAxisCount: bounds.maxWidth > 1300 ? 2 : 1,
                      mainAxisExtent: 39,
                    ),
                    itemCount: names.length,
                    itemBuilder: (_, i) => Tooltip(
                      message: names[i],
                      child: TextButton(
                        style: TextButton.styleFrom(alignment: Alignment.centerLeft),
                        onPressed: () => setState(() {
                          if (!layers.add(i)) layers.remove(i);
                        }),
                        child: Row(
                          children: [
                            Icon(
                              layers.contains(i) ? Icons.check_circle : Icons.add_circle_outline,
                              size: 18,
                            ),
                            const SizedBox(width: 6),
                            Expanded(
                              child: Text(
                                '${i + 1}. ${names[i]}',
                                maxLines: 1,
                                overflow: TextOverflow.ellipsis,
                              ),
                            ),
                          ],
                        ),
                      ),
                    ),
                  );
                  final art = Column(
                    mainAxisAlignment: MainAxisAlignment.center,
                    children: [
                      Flexible(
                        child: IgnorePointer(
                          child: ExcludeSemantics(child: ThumbnailImages(child: preview)),
                        ),
                      ),
                      Wrap(
                        children: [
                          FilterChip(
                            label: Text('Background  #$colour'),
                            selected: background,
                            onSelected: (b) => setState(() => background = b),
                          ),
                          const SizedBox(width: 12),
                          FilterChip(
                            label: const Text('Q-Link assignments'),
                            selected: links,
                            onSelected: (b) => setState(() => links = b),
                          ),
                        ],
                      ),
                    ],
                  );
                  return Flex(
                    direction: wide ? Axis.horizontal : Axis.vertical,
                    children: [
                      Expanded(child: art),
                      const SizedBox(width: 16, height: 12),
                      Expanded(child: grid),
                    ],
                  );
                },
              ),
            ),
          ],
        ),
      ),
    );
  }
}
