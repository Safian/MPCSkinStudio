// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async' show unawaited;
import 'dart:typed_data';

import 'package:material_ui/material_ui.dart';

import 'canvas.dart';
import 'catalogue_preview.dart';
import 'core/parameter_catalogue.dart';
import 'core/skin_document.dart' as native;
import 'core/skin_store.dart';
import 'core/studio_log.dart';
import 'document.dart';
import 'parameter_settings.dart';
import 'platform/skin_store_default.dart';
import 'platform/store_image.dart' show ThumbnailImages;
import 'play_display.dart';
import 'runtime/lru_cache.dart';
import 'runtime/resource_orchestrator.dart';
import 'tool_bridge.dart';

/// Bounded LRU cache of parsed first-screen projections for project thumbnails,
/// avoiding repeated isolate JSON parsing while scrolling the project library.
final LruCache<String, Json> _thumbnailPageCache = LruCache<String, Json>(maxEntries: 64);

/// Evicts any cached thumbnail projection for [projectPath] after edits/imports.
void invalidateProjectThumbnail(String projectPath) {
  _thumbnailPageCache.remove(storePath(projectPath));
}

/// The first available screen of a saved project. The editor's selection,
/// preview state, history, bridge and current asset revision are never changed.
class ProjectThumbnail extends StatefulWidget {
  const ProjectThumbnail({super.key, required this.record});
  final Json record;

  @override
  State<ProjectThumbnail> createState() => _ProjectThumbnailState();
}

// The face renderer only reads preview state. Give it a private document with
// no access to the editor's bridge, even if its implementation changes later.
class _NoCommands implements ToolBridge {
  @override
  Future<dynamic> call(String method, [Json args = const {}]) =>
      throw UnsupportedError('Project thumbnails are read-only');
}

// Run parsing and definition expansion off the UI isolate on native platforms.
// Only the layout participates in this temporary projection. Artwork is loaded
// on demand by the same StoreImage widgets used for the full-size canvas.
Future<Json?> _firstScreen((String, Map<String, Uint8List>) input) async {
  final (root, files) = input;
  final source = MemorySkinStore();
  source.files.addAll(files);
  // The thumbnail depends only on the visual layout. An imported skin
  // without hardware assignments can still have a valid touchscreen.
  final screens = await native.screenDocuments(source, root)
    ..sort((a, b) => a.$1 == b.$1 ? a.$2.compareTo(b.$2) : a.$1.compareTo(b.$1));
  for (final (tab, screen, _) in screens) {
    try {
      final result = await native.project(source, root, tab, screen);
      final rect = result['rect'] as List<double>;
      if (rect.length == 4 && rect.every((v) => v.isFinite) && rect[2] > 0 && rect[3] > 0) {
        return result;
      }
    } catch (error) {
      // An incomplete screen need not hide a different, usable one.
      StudioLog.warn('thumbnail', 'Skipping screen ($tab, $screen) in $root: $error');
    }
  }
  return null;
}

class _ProjectThumbnailState extends State<ProjectThumbnail> {
  final _renderer = StudioDocument(_NoCommands());
  CancelToken? _cancel;
  Widget? _picture;
  bool _loading = true;

  @override
  void initState() {
    super.initState();
    _schedule();
  }

  @override
  void didUpdateWidget(ProjectThumbnail oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (!identical(widget.record, oldWidget.record)) {
      if (widget.record['path'] != oldWidget.record['path']) _picture = null;
      _schedule();
    }
  }

  void _schedule() {
    _cancel?.cancel();
    final cancel = CancelToken();
    _cancel = cancel;
    _loading = true;
    final record = widget.record;

    unawaited(_loadThumbnail(record, cancel));
  }

  Future<void> _loadThumbnail(Json record, CancelToken cancel) async {
    bool current() => mounted && !cancel.isCancelled && identical(widget.record, record);
    Widget? picture;
    try {
      final root = storePath(record['path'] as String);
      if (root == '.' || root == '/') return;

      final cacheKey = '$root|${record['updated'] ?? record['created'] ?? ''}';
      var page = _thumbnailPageCache.get(cacheKey);
      if (page == null) {
        page = await studioOrchestrator.run<Json?>(
          'Project thumbnail',
          (ctx) async {
            ctx.throwIfCancelled();
            final files = <String, Uint8List>{};
            for (final path in await appStore.list(root)) {
              ctx.throwIfCancelled();
              final relative = storeRelative(root, path);
              if (relative.contains('/') ||
                  relative == 'Q-Links.json' ||
                  !relative.toLowerCase().endsWith('.json')) {
                continue;
              }
              final bytes = await appStore.read(path);
              if (bytes != null) files[path] = bytes;
            }
            ctx.throwIfCancelled();
            return studioOrchestrator.runCompute<(String, Map<String, Uint8List>), Json?>(
              'Project thumbnail parse',
              _firstScreen,
              (root, files),
              lane: TaskLane.compute,
              reportBusy: false,
              cancelToken: cancel,
            );
          },
          lane: TaskLane.background,
          reportBusy: false,
          cancelToken: cancel,
        );
        if (page != null) {
          _thumbnailPageCache.put(cacheKey, page);
        }
      }

      if (current() && page != null) {
        final catalogue = ParameterCatalogue.parse(record['parameterCatalogue']);
        applyCataloguePreview(page, catalogue);
        _renderer.preview.settings = ParameterSettings.decode(record['parameterSettings']);
        _renderer.preview.defaults = {
          for (final e in (page['defaults'] as Map).entries) int.parse(e.key): e.value,
        };
        _renderer.preview.configureEditPageGates(
          (page['nodes'] as List? ?? const []).whereType<Json>(),
        );
        picture = ThumbnailImages(child: renderScreen(_renderer, page, root));
      }
    } on TaskCancelledException {
      return;
    } catch (error) {
      // A missing file, deleted project or unsupported layout only affects this tile.
      StudioLog.warn('thumbnail', 'Failed to load thumbnail for ${record['path']}: $error');
    } finally {
      if (current()) {
        setState(() {
          _picture = picture;
          _loading = false;
        });
      }
    }
  }

  @override
  Widget build(BuildContext context) => RepaintBoundary(
    child: IgnorePointer(
      child: ExcludeSemantics(
        child: ColoredBox(
          color: const Color(0xff151921),
          child: SizedBox.expand(
            child: AnimatedSwitcher(
              duration: const Duration(milliseconds: 150),
              child:
                  _picture ??
                  Center(
                    child: _loading
                        ? const SizedBox.square(
                            dimension: 18,
                            child: CircularProgressIndicator(strokeWidth: 2),
                          )
                        : const Icon(Icons.image_not_supported_outlined, color: Colors.white54),
                  ),
            ),
          ),
        ),
      ),
    ),
  );

  @override
  void dispose() {
    _cancel?.cancel();
    _renderer.dispose();
    super.dispose();
  }
}

Widget renderScreen(StudioDocument renderer, Json page, String root) {
  final art = page['rect'] as List<double>;
  final background = (page['background'] as Json?)?['unfocussed'] as Json?;
  final layers = <Widget>[
    Positioned.fill(
      child: ColoredBox(
        color: skinColor(background?['colour']),
        child: assetImage(root, background?['image']),
      ),
    ),
  ];
  for (final node in (page['nodes'] as List).cast<Json>()) {
    if (!renderer.preview.visible(node)) continue;
    final rect = node['rect'] as List<double>;
    if (rect[2] <= 0 || rect[3] <= 0) continue;
    layers.add(
      Positioned(
        left: rect[0] - art[0],
        top: rect[1] - art[1],
        width: rect[2],
        height: rect[3],
        child: ClipRect(child: nodeFace(renderer, node, rect, 1, root, sample: false)),
      ),
    );
  }
  final display = playDisplay(page, renderer.preview);
  if (display != null) layers.add(display);
  return FittedBox(
    fit: BoxFit.contain,
    child: SizedBox(
      width: art[2],
      height: art[3],
      child: ClipRect(child: Stack(children: layers)),
    ),
  );
}
