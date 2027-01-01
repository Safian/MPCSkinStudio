// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/gestures.dart';
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import 'agent_team.dart' show reviewBoard;
import 'canvas/canvas_face.dart';
import 'canvas/smart_guides.dart';
import 'core/skin_document.dart' show directParameter;
import 'core/studio_log.dart';
import 'document.dart';
import 'foreign_gpu.dart';
import 'geometry.dart';
import 'gpu_preview.dart';
import 'label_layout.dart';
import 'label_text_dialog.dart';
import 'mpc/live_skin_control_stub.dart' if (dart.library.io) 'mpc/live_skin_control.dart';
import 'parameter_editor.dart' show editParameter;
import 'platform/platform_info.dart';
import 'play_display.dart';
import 'qlink_selection.dart';
import 'studio_theme.dart';
import 'tool_bridge.dart';
import 'widgets/dropdown_list_panel.dart';

export 'canvas/canvas_face.dart' show assetImage, canvasPreviewColour, nodeFace;
export 'canvas/host_widget_painter.dart' show HostWidgetPainter, MeterClip, SpanClip, skinColor;

part 'canvas/canvas_controls.dart';
part 'canvas/canvas_gestures.dart';

/// Each radio button occupies its own slot, separated by the SDK's 8 px gap.
Size catalogueFootprint(Json item) {
  final size = (item['size'] as List).cast<num>();
  final count = (item['radio'] as num?)?.toInt() ?? 1;
  return Size(size[0].toDouble() * count + 8.0 * (count - 1), size[1].toDouble());
}

class CatalogueDrag {
  const CatalogueDrag(this.item, this.projection);
  final Json item;
  final Json projection;
}

class SkinCanvas extends StatefulWidget {
  const SkinCanvas({
    super.key,
    required this.document,
    this.compact = false,
    this.focused = false,
    this.reviewable = false,
    this.onFocus,
    this.onInspect,
    this.onSelection,
    this.onAddAt,
    this.phoneChrome,
  });
  static const compactBackground = Color(0xff0a0b0d);
  final Widget Function(Widget board, Widget? modes, Widget? viewOptions)? phoneChrome;
  final bool reviewable;
  final bool compact;
  final bool focused;
  final VoidCallback? onFocus, onInspect, onSelection;
  final ValueChanged<Offset>? onAddAt;
  final StudioDocument document;
  @override
  State<SkinCanvas> createState() => _SkinCanvasState();
}

enum _LayerAction { add, copy, paste, modify, delete, backward }

class _SkinCanvasState extends State<SkinCanvas> {
  final transform = TransformationController();
  bool showAllLayers = false;
  bool outlines = false;
  bool smartGuidesEnabled = true;
  bool editMode = true;
  bool _spacePanning = false;
  bool previewControls = false;
  List<SmartGuideLine> _activeGuides = const [];
  bool wasPlaying = false;
  int? playing;
  double initialValue = 0;
  double? _lastMoveY;
  final LiveSkinControl _liveControl = LiveSkinControl();
  Json? swapSource;
  Json? swapDestination;
  Offset? press;
  bool moved = false;
  bool _editing = false;
  Json? _pressedNode;
  Offset? _pressedArtPoint;
  int? _tapPointer;
  (Json, Offset, Duration, PointerDeviceKind)? _previousTap;

  final boardKey = GlobalKey();
  final _viewerKey = GlobalKey();
  final focus = FocusNode();
  int? pointer;
  bool resizing = false;
  Json? gestureProjection;
  Map<String, Rect> original = {};
  Map<String, Rect> draft = {};
  String? selectedGpu;
  Json? gpuGesture;
  Rect? gpuDraft;

  Json? _setupPage;
  String? _setupRoot;
  Json? _lastControl;
  Json? _lastControlPage;
  Offset? _lastControlPosition;
  Duration? _lastControlTime;

  @override
  void initState() {
    super.initState();
    wasPlaying = widget.document.livePreview;
    editMode = !widget.compact;
  }

  void _update(VoidCallback fn) {
    if (mounted) setState(fn);
  }

  void _resetZoom() => transform.value = Matrix4.identity();

  void _zoomBy(double factor) => _setZoom(transform.value.getMaxScaleOnAxis() * factor);

  void _setZoom(double targetScale) {
    final current = transform.value;
    final currentScale = current.getMaxScaleOnAxis();
    final nextScale = targetScale.clamp(0.4, 5.0).toDouble();
    if ((nextScale - currentScale).abs() < 1e-6) return;
    final box = _viewerKey.currentContext?.findRenderObject();
    final center = box is RenderBox && box.hasSize ? box.size.center(Offset.zero) : Offset.zero;
    final factor = nextScale / currentScale;
    final zoom = Matrix4.translationValues(center.dx * (1 - factor), center.dy * (1 - factor), 0)
      ..multiply(Matrix4.diagonal3Values(factor, factor, 1));
    transform.value = zoom..multiply(current);
  }

  @override
  void didUpdateWidget(covariant SkinCanvas oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (wasPlaying != widget.document.livePreview ||
        oldWidget.focused != widget.focused ||
        oldWidget.compact != widget.compact ||
        oldWidget.document != widget.document) {
      _setupRoot = null;
      _setupPage = null;
      _lastControl = null;
      wasPlaying = widget.document.livePreview;
      _previousTap = null;
      _spacePanning = false;
      clearGesture();
      previewControls = false;
      editMode = !widget.compact;
      transform.value = Matrix4.identity();
    } else if (pointer != null && !identical(gestureProjection, widget.document.projection)) {
      clearGesture();
    }
  }

  @override
  void dispose() {
    _liveControl.dispose();
    transform.dispose();
    focus.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final colours = Theme.of(context).colorScheme;
    final doc = widget.document;
    final projection = doc.projection;
    final phoneChrome = widget.phoneChrome;
    if (projection == null) {
      const placeholder = Center(child: Text('Open a skin to get started.'));
      return phoneChrome?.call(placeholder, null, null) ?? placeholder;
    }
    final art = (projection['rect'] as List).map((v) => (v as num).toDouble()).toList();
    final width = art[2].toDouble(), height = art[3].toDouble();
    if (width <= 0 || height <= 0) return const Center(child: Text('Invalid artboard.'));
    bool canPlace(CatalogueDrag drag) {
      final footprint = catalogueLabelSize(drag.item, doc.preview) ?? catalogueFootprint(drag.item);
      return editMode &&
          !doc.livePreview &&
          !doc.busy &&
          projection['editablePage'] == true &&
          identical(drag.projection, doc.projection) &&
          footprint.width <= width &&
          footprint.height <= height;
    }

    final root = projection['assetRoot'] as String;
    final background = (projection['background'] as Json?)?['unfocussed'] as Json?;
    final full = widget.compact || widget.focused || doc.livePreview;
    return ValueListenableBuilder<int>(
      valueListenable: doc.previewTick,
      builder: (context, _, __) {
        final setupOpen =
            doc.livePreview && _setupRoot != null && identical(_setupPage, projection);
        final visible = setupOpen
            ? _detailRows(doc, _setupRoot!)
            : doc.nodes.where(_visible).toList();
        return _buildBoard(
          context,
          doc,
          projection,
          art,
          root,
          background,
          full,
          setupOpen,
          visible,
          width,
          height,
          colours,
          canPlace,
          phoneChrome,
        );
      },
    );
  }

  Widget _buildBoard(
    BuildContext context,
    StudioDocument doc,
    Json projection,
    List<double> art,
    String root,
    Json? background,
    bool full,
    bool setupOpen,
    List<Json> visible,
    double width,
    double height,
    ColorScheme colours,
    bool Function(CatalogueDrag drag) canPlace,
    Widget Function(Widget board, Widget? modes, Widget? viewOptions)? phoneChrome,
  ) {
    final darkCanvas = full || Theme.of(context).brightness == Brightness.dark;
    final board = ColoredBox(
      // Graphite beside the side columns, black around a skin that fills the window.
      color: full ? StudioTokens.darkTokens.canvasBg : context.studio.sidebar,
      child: Column(
        children: [
          if (!full) _header(doc, projection),
          Expanded(
            child: Stack(
              fit: StackFit.expand,
              children: [
                LayoutBuilder(
                  builder: (context, bounds) {
                    // Keep the entire MPC surface reachable even when its aspect ratio
                    // matches the window and there is no natural margin for the tools.
                    final sideGap = (bounds.maxWidth - bounds.maxHeight * width / height) / 2;
                    final topGap = (bounds.maxHeight - bounds.maxWidth * height / width) / 2;
                    final landscapePlay =
                        doc.livePreview &&
                        MediaQuery.orientationOf(context) == Orientation.landscape;
                    final crowded =
                        !landscapePlay &&
                        full &&
                        sideGap < (doc.livePreview ? 110 : 150) &&
                        topGap < 56;
                    return Padding(
                      padding: EdgeInsets.only(top: crowded && bounds.maxHeight > 120 ? 56 : 0),
                      child: LayoutBuilder(
                        builder: (context, constraints) {
                          final inset = full ? 0.0 : 32.0;
                          final scale = math.min(
                            math.max(1.0, constraints.maxWidth - inset) / width,
                            math.max(1.0, constraints.maxHeight - inset) / height,
                          );
                          return InteractiveViewer(
                            key: _viewerKey,
                            transformationController: transform,
                            minScale: 0.4,
                            maxScale: 5,
                            panEnabled: (!editMode || _spacePanning) && !doc.livePreview,
                            scaleEnabled: (!editMode || _spacePanning) && !doc.livePreview,
                            boundaryMargin: const EdgeInsets.all(300),
                            child: Center(
                              child: Container(
                                width: width * scale,
                                height: height * scale,
                                decoration: BoxDecoration(
                                  color: StudioTokens.darkTokens.surface2,
                                  border: Border.all(
                                    color: darkCanvas
                                        ? Colors.white.withValues(alpha: 0.12)
                                        : colours.outlineVariant,
                                  ),
                                  boxShadow: [
                                    BoxShadow(
                                      color: Colors.black.withValues(alpha: darkCanvas ? 0.55 : 0.16),
                                      blurRadius: 28,
                                      offset: const Offset(0, 10),
                                    ),
                                  ],
                                ),
                                child: Focus(
                                  focusNode: focus,
                                  onKeyEvent: keyEvent,
                                  child: DragTarget<CatalogueDrag>(
                                    onWillAcceptWithDetails: (details) => canPlace(details.data),
                                    onAcceptWithDetails: (details) {
                                      final point = boardPoint(details.offset, scale);
                                      final data = details.data;
                                      // The document or editing mode may have changed since the drag entered.
                                      if (point == null || !canPlace(data)) return;
                                      final footprint =
                                          catalogueLabelSize(data.item, doc.preview) ??
                                          catalogueFootprint(data.item);
                                      doc.insertCatalogue(
                                        data.item,
                                        at: Offset(
                                          point.dx.clamp(0.0, width - footprint.width).toDouble(),
                                          point.dy.clamp(0.0, height - footprint.height).toDouble(),
                                        ),
                                      );
                                    },
                                    builder: (context, candidates, rejected) => GestureDetector(
                                      behavior: HitTestBehavior.opaque,
                                      onLongPressStart: (details) =>
                                          _layerMenu(details.globalPosition, scale, visible),
                                      onSecondaryTapUp: (details) =>
                                          _layerMenu(details.globalPosition, scale, visible),
                                      child: Listener(
                                        key: boardKey,
                                        behavior: HitTestBehavior.opaque,
                                        onPointerDown: (event) => begin(event, scale, visible),
                                        onPointerMove: (event) => update(event, scale),
                                        onPointerUp: (event) => finish(event),
                                        onPointerCancel: (event) => finish(event, cancel: true),
                                        child: ClipRect(
                                          child: Stack(
                                            clipBehavior: Clip.hardEdge,
                                            children: [
                                              Positioned.fill(
                                                child: RepaintBoundary(
                                                  key: widget.reviewable ? reviewBoard(doc) : null,
                                                  child: Stack(
                                                    fit: StackFit.expand,
                                                    children: [
                                                      Positioned.fill(
                                                        child: ColoredBox(
                                                          color: canvasPreviewColour(
                                                            doc,
                                                            background?['colour'],
                                                            const Color(0xff090d19),
                                                          ),
                                                          child: assetImage(
                                                            root,
                                                            background?['image'],
                                                          ),
                                                        ),
                                                      ),
                                                      for (final node in visible)
                                                        if (!draft.containsKey(
                                                          "root/${node['topIndex']}",
                                                        ))
                                                          _position(node, art, scale, root),
                                                      if (draft.isNotEmpty)
                                                        for (final node in visible)
                                                          if (draft.containsKey(
                                                            "root/${node['topIndex']}",
                                                          ))
                                                            _position(node, art, scale, root),
                                                      if (!setupOpen)
                                                        if (playDisplay(projection, doc.preview)
                                                            case final display?)
                                                          Positioned.fill(
                                                            child: IgnorePointer(
                                                              child: FittedBox(
                                                                fit: BoxFit.fill,
                                                                child: display,
                                                              ),
                                                            ),
                                                          ),
                                                      if (doc.livePreview &&
                                                          doc.preview.overlay != null)
                                                        for (final node
                                                            in (doc.previewOverlays[doc
                                                                        .preview
                                                                        .overlay] ??
                                                                    const <Json>[])
                                                                .where(doc.preview.visible))
                                                          _position(node, art, scale, root),
                                                      if (!setupOpen &&
                                                          (doc.showFixtures || doc.livePreview) &&
                                                          !doc.generic)
                                                        for (final view
                                                            in (projection['fixtureRegions']
                                                                        as List? ??
                                                                    [])
                                                                .cast<Json>())
                                                          _productGpu(view, scale, doc),
                                                      for (final view in doc.gpuViews.where(
                                                        (v) => v['screen'] == projection['name'],
                                                      ))
                                                        _foreignGpu(view, scale, doc),
                                                    ],
                                                  ),
                                                ),
                                              ),
                                              if (!doc.livePreview)
                                                for (final node in visible)
                                                  if (doc.selectedIds.contains(node['id']))
                                                    _selection(node, art, scale),
                                              if (!doc.livePreview && _activeGuides.isNotEmpty)
                                                Positioned.fill(
                                                  child: IgnorePointer(
                                                    child: CustomPaint(
                                                      painter: SmartGuidesPainter(
                                                        guides: _activeGuides,
                                                        scale: scale,
                                                      ),
                                                    ),
                                                  ),
                                                ),
                                              if (doc.showPhoto &&
                                                  doc.hasDevicePhoto(projection['name'] as String))
                                                Positioned.fill(
                                                  child: IgnorePointer(
                                                    child: FutureBuilder<Uint8List?>(
                                                      future: doc.devicePhoto(
                                                        projection['name'] as String,
                                                      ),
                                                      builder: (context, snapshot) =>
                                                          snapshot.data == null
                                                          ? const SizedBox.shrink()
                                                          : Opacity(
                                                              opacity: doc.photoOpacity,
                                                              child: Image.memory(
                                                                snapshot.data!,
                                                                fit: BoxFit.fill,
                                                                gaplessPlayback: true,
                                                              ),
                                                            ),
                                                    ),
                                                  ),
                                                ),
                                              if (!doc.livePreview && !widget.focused)
                                                const Positioned.fill(
                                                  child: IgnorePointer(
                                                    child: DecoratedBox(
                                                      decoration: BoxDecoration(
                                                        border: Border.fromBorderSide(
                                                          BorderSide(color: Color(0x66ffffff)),
                                                        ),
                                                      ),
                                                    ),
                                                  ),
                                                ),
                                              if (swapDestination case final target?)
                                                _swapMarker(target, art, scale),
                                              if (candidates.isNotEmpty)
                                                Positioned.fill(
                                                  child: IgnorePointer(
                                                    child: DecoratedBox(
                                                      decoration: BoxDecoration(
                                                        border: Border.all(
                                                          color: Colors.greenAccent,
                                                          width: 2,
                                                        ),
                                                      ),
                                                    ),
                                                  ),
                                                ),
                                            ],
                                          ),
                                        ),
                                      ),
                                    ),
                                  ),
                                ),
                              ),
                            ),
                          );
                        },
                      ),
                    );
                  },
                ),
                if (full && phoneChrome == null)
                  Positioned(
                    right: 6,
                    top: 6,
                    child: Material(
                      color: const Color(0xb3192132),
                      borderRadius: BorderRadius.circular(10),
                      child: Row(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          if (!doc.livePreview) _mode(floating: true),
                          _viewMenu(doc, projection, floating: true),
                        ],
                      ),
                    ),
                  ),
                if (!doc.livePreview &&
                    doc.selected != null &&
                    doc.selected!['type'] == 'ComboBox' &&
                    !doc.showListPanel)
                  Positioned(
                    left: 10,
                    bottom: 10,
                    child: FilledButton.tonalIcon(
                      onPressed: () => doc.setShowListPanel(true),
                      icon: const Icon(Icons.list_alt, size: 18),
                      label: const Text('Show list items'),
                    ),
                  ),
                if (!doc.livePreview &&
                    doc.showListPanel &&
                    doc.selected != null &&
                    doc.selected!['type'] == 'ComboBox')
                  Positioned(
                    left: 10,
                    top: 10,
                    child: DropdownListPanel(
                      doc: doc,
                      node: doc.selected!,
                      onClose: () => doc.setShowListPanel(false),
                    ),
                  ),
                if (doc.livePreview && (setupOpen || doc.preview.overlay != null))
                  Positioned(
                    right: 56,
                    top: 6,
                    child: IconButton.filled(
                      onPressed: _closeDetail,
                      icon: const Icon(Icons.arrow_back),
                      tooltip: 'Back',
                    ),
                  ),
                if (doc.livePreview && previewControls)
                  Positioned(
                    left: 8,
                    right: 8,
                    bottom: 8,
                    child: Material(
                      borderRadius: BorderRadius.circular(12),
                      child: Row(
                        children: [
                          Expanded(child: _previewControls(doc)),
                          IconButton(
                            tooltip: 'Hide preview controls',
                            onPressed: () => _update(() => previewControls = false),
                            icon: const Icon(Icons.close),
                          ),
                        ],
                      ),
                    ),
                  ),
              ],
            ),
          ),
        ],
      ),
    );
    return phoneChrome?.call(
          board,
          _mode(inRail: true),
          _viewMenu(doc, projection, inRail: true),
        ) ??
        board;
  }
}
