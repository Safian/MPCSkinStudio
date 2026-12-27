// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
part of '../canvas.dart';

extension _SkinCanvasChrome on _SkinCanvasState {
  Widget _mode({bool floating = false, bool inRail = false}) {
    final iconOnly = floating || inRail;
    final colours = Theme.of(context).colorScheme;
    Widget button(bool edit, String name, IconData icon) {
      final active = editMode == edit;
      return Tooltip(
        message: name,
        child: Semantics(
          selected: active,
          button: true,
          child: InkWell(
            borderRadius: BorderRadius.circular(7),
            onTap: () => _update(() {
              clearGesture();
              editMode = edit;
            }),
            child: Container(
              height: inRail ? 32 : (floating ? 36 : 34),
              padding: EdgeInsets.symmetric(horizontal: iconOnly ? 9 : 9),
              decoration: BoxDecoration(
                color: active ? colours.primary : Colors.transparent,
                borderRadius: BorderRadius.circular(7),
              ),
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  Icon(
                    icon,
                    size: inRail ? 16 : 18,
                    color: active
                        ? colours.onPrimary
                        : (floating || inRail)
                        ? Colors.white70
                        : colours.onSurface,
                  ),
                  if (!iconOnly) ...[
                    const SizedBox(width: 6),
                    Text(
                      name,
                      style: TextStyle(
                        color: active ? colours.onPrimary : colours.onSurface,
                        fontSize: 13,
                        fontWeight: FontWeight.w600,
                      ),
                    ),
                  ],
                ],
              ),
            ),
          ),
        ),
      );
    }

    return Material(
      color: (floating || inRail) ? Colors.transparent : colours.surface,
      borderRadius: BorderRadius.circular(8),
      child: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          button(true, 'Edit', Icons.edit_outlined),
          button(false, 'Pan / Zoom', Icons.pan_tool_outlined),
        ],
      ),
    );
  }

  Widget _viewMenu(StudioDocument doc, Json page, {bool floating = false, bool inRail = false}) {
    final photo = doc.hasDevicePhoto(page['name'] as String);
    final fixtures = !doc.generic && (page['fixtureRegions'] as List? ?? []).isNotEmpty;
    CheckedPopupMenuItem<VoidCallback> toggle(String label, bool checked, VoidCallback action) =>
        CheckedPopupMenuItem(value: action, checked: checked, child: Text(label));

    return PopupMenuButton<VoidCallback>(
      tooltip: 'View options',
      position: PopupMenuPosition.under,
      onSelected: (action) {
        if (mounted && identical(widget.document.projection, page)) action();
      },
      itemBuilder: (_) => [
        if (!doc.livePreview) ...[
          PopupMenuItem<VoidCallback>(value: _resetZoom, child: const Text('Reset zoom')),
          const PopupMenuDivider(),
        ] else ...[
          toggle(
            'Preview controls',
            previewControls,
            () => _update(() => previewControls = !previewControls),
          ),
          toggle(
            'Show focus rings',
            doc.preview.showFocus,
            () => doc.setPreviewFocus(!doc.preview.showFocus),
          ),
          PopupMenuItem(value: doc.resetPreview, child: const Text('Reset preview')),
          const PopupMenuDivider(),
        ],
        toggle(
          'Palette preview',
          doc.previewPalette,
          () => doc.setPalettePreview(!doc.previewPalette),
        ),
        toggle('Outlines', outlines, () => _update(() => outlines = !outlines)),
        if (!doc.livePreview)
          toggle(
            'Smart guides',
            smartGuidesEnabled,
            () => _update(() {
              smartGuidesEnabled = !smartGuidesEnabled;
              if (!smartGuidesEnabled) _activeGuides = const [];
            }),
          ),
        if (!doc.livePreview)
          toggle(
            'Show all conditional layers',
            showAllLayers,
            () => _update(() {
              clearGesture();
              showAllLayers = !showAllLayers;
            }),
          ),
        if (fixtures && !doc.livePreview)
          toggle(
            'Screen graphics',
            doc.showFixtures,
            () => doc.setScreenGraphics(!doc.showFixtures),
          ),
        if (photo) ...[
          const PopupMenuDivider(),
          toggle('Device photo', doc.showPhoto, () => doc.setShowPhoto(!doc.showPhoto)),
          if (doc.showPhoto)
            PopupMenuItem<VoidCallback>(
              enabled: false,
              child: ListenableBuilder(
                listenable: doc,
                builder: (_, _) => Row(
                  children: [
                    const Text('Opacity'),
                    Expanded(
                      child: Slider(value: doc.photoOpacity, onChanged: doc.setPhotoOpacity),
                    ),
                    Text('${(doc.photoOpacity * 100).round()}%'),
                  ],
                ),
              ),
            ),
        ],
        if (isDesktop) ...[
          const PopupMenuDivider(),
          PopupMenuItem<VoidCallback>(
            enabled: !doc.busy,
            value: () => showDialog<void>(
              context: context,
              builder: (_) =>
                  doc.generic ? ForeignGpuSettings(doc: doc) : GpuPreviewDialog(document: doc),
            ),
            child: Text(doc.generic ? 'Plugin graphics…' : 'Preview graphics…'),
          ),
        ],
      ],
      child: Padding(
        padding: const EdgeInsets.all(10),
        child: floating || inRail
            ? const Icon(Icons.more_horiz, size: 20, color: Colors.white)
            : Row(
                mainAxisSize: MainAxisSize.min,
                children: [const Text('View'), const Icon(Icons.arrow_drop_down)],
              ),
      ),
    );
  }

  // Show readable names while continuing to pass the exact keys to PreviewState.
  String _previewLabel(String key) {
    final name = key
        .replaceFirst(RegExp(r'^Local/\d+/'), '')
        .replaceFirst(RegExp(r'^native(?=[A-Z])'), '')
        .replaceAllMapped(RegExp(r'([a-z0-9])([A-Z])'), (m) => '${m[1]} ${m[2]}')
        .replaceAll(RegExp(r'[_-]+'), ' ')
        .trim();
    return name.isEmpty ? key : '${name[0].toUpperCase()}${name.substring(1)}';
  }

  Json _declaredName(StudioDocument doc, Json node) => canvasDeclaredName(doc, node);

  Widget _previewControls(StudioDocument doc) {
    final index = doc.previewParameter;
    final locals = doc.previewLocalGates;
    final overlays = doc.previewOverlays.keys;
    if (index == null && locals.isEmpty && overlays.isEmpty) {
      return const Padding(
        padding: EdgeInsets.all(12),
        child: Text('Tap a control to adjust its value.'),
      );
    }
    final control = index == null
        ? null
        : doc.nodes
              .where((node) => node['previewParameter'] == index && doc.preview.visible(node))
              .firstOrNull;
    final source = _declaredName(doc, control ?? <String, dynamic>{'previewParameter': index});
    final title = previewCaption(source, doc.preview, name: true, playing: true);
    return ConstrainedBox(
      constraints: const BoxConstraints(maxHeight: 144),
      child: SingleChildScrollView(
        padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 4),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            if (index != null)
              Row(
                children: [
                  Flexible(
                    child: Text(
                      title.isEmpty ? '#$index' : title,
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                    ),
                  ),
                  Expanded(
                    flex: 2,
                    child: Slider(
                      value: doc.preview.value(index),
                      onChanged: (v) => doc.setPreviewValue(index, v),
                    ),
                  ),
                  Flexible(
                    child: Text(
                      previewCaption(source, doc.preview, playing: true),
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                    ),
                  ),
                ],
              ),
            for (final local in locals.entries)
              SizedBox(
                height: 48,
                child: Row(
                  children: [
                    Flexible(
                      child: Text(
                        _previewLabel(local.key),
                        maxLines: 1,
                        overflow: TextOverflow.ellipsis,
                      ),
                    ),
                    const SizedBox(width: 8),
                    Expanded(
                      flex: 3,
                      child: ListView.separated(
                        scrollDirection: Axis.horizontal,
                        itemCount: local.value,
                        separatorBuilder: (_, _) => const SizedBox(width: 6),
                        itemBuilder: (_, step) {
                          return ChoiceChip(
                            label: Text('$step'),
                            selected: (doc.preview.locals[local.key] ?? 0) == step,
                            onSelected: (_) => doc.setPreviewLocal(local.key, step),
                          );
                        },
                      ),
                    ),
                  ],
                ),
              ),
            if (overlays.isNotEmpty)
              Wrap(
                spacing: 8,
                crossAxisAlignment: WrapCrossAlignment.center,
                children: [
                  const Text('Overlay'),
                  ChoiceChip(
                    label: const Text('None'),
                    selected: doc.preview.overlay == null,
                    onSelected: (_) => doc.setPreviewOverlay(null),
                  ),
                  for (final name in overlays)
                    ChoiceChip(
                      label: Text(_previewLabel(name)),
                      selected: doc.preview.overlay == name,
                      onSelected: (_) => doc.setPreviewOverlay(name),
                    ),
                ],
              ),
          ],
        ),
      ),
    );
  }

  Widget _zoomPill() {
    final colours = Theme.of(context).colorScheme;
    return ValueListenableBuilder<Matrix4>(
      valueListenable: transform,
      builder: (context, matrix, _) {
        final zoom = matrix.getMaxScaleOnAxis();
        final pct = (zoom * 100).round();
        return Material(
          color: colours.surface,
          borderRadius: BorderRadius.circular(8),
          child: Container(
            height: 36,
            decoration: BoxDecoration(
              borderRadius: BorderRadius.circular(8),
              border: Border.all(color: colours.outlineVariant.withValues(alpha: 0.6)),
            ),
            child: Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                Tooltip(
                  message: 'Zoom out',
                  child: InkWell(
                    borderRadius: const BorderRadius.horizontal(left: Radius.circular(8)),
                    onTap: zoom > 0.405 ? () => _zoomBy(0.8) : null,
                    child: SizedBox(
                      width: 30,
                      height: 36,
                      child: Icon(
                        Icons.remove,
                        size: 16,
                        color: zoom > 0.405
                            ? colours.onSurface
                            : colours.onSurface.withValues(alpha: 0.38),
                      ),
                    ),
                  ),
                ),
                PopupMenuButton<double>(
                  tooltip: 'Zoom level',
                  position: PopupMenuPosition.under,
                  onSelected: (value) {
                    if (value < 0) {
                      _resetZoom();
                    } else {
                      _setZoom(value);
                    }
                  },
                  itemBuilder: (_) => const [
                    PopupMenuItem<double>(value: -1.0, child: Text('Fit')),
                    PopupMenuDivider(),
                    PopupMenuItem<double>(value: 0.5, child: Text('50%')),
                    PopupMenuItem<double>(value: 1.0, child: Text('100%')),
                    PopupMenuItem<double>(value: 1.5, child: Text('150%')),
                    PopupMenuItem<double>(value: 2.0, child: Text('200%')),
                  ],
                  child: Padding(
                    padding: const EdgeInsets.symmetric(horizontal: 8),
                    child: Text(
                      '$pct%',
                      style: TextStyle(
                        color: colours.onSurface,
                        fontSize: 12,
                        fontWeight: FontWeight.w600,
                        fontFeatures: const [FontFeature.tabularFigures()],
                      ),
                    ),
                  ),
                ),
                Tooltip(
                  message: 'Zoom in',
                  child: InkWell(
                    borderRadius: const BorderRadius.horizontal(right: Radius.circular(8)),
                    onTap: zoom < 4.995 ? () => _zoomBy(1.25) : null,
                    child: SizedBox(
                      width: 30,
                      height: 36,
                      child: Icon(
                        Icons.add,
                        size: 16,
                        color: zoom < 4.995
                            ? colours.onSurface
                            : colours.onSurface.withValues(alpha: 0.38),
                      ),
                    ),
                  ),
                ),
              ],
            ),
          ),
        );
      },
    );
  }

  Widget _header(StudioDocument doc, Json page) => Padding(
    padding: const EdgeInsets.fromLTRB(16, 10, 16, 0),
    child: Row(
      children: [
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(
                page['name'].toString(),
                maxLines: 1,
                overflow: TextOverflow.ellipsis,
                style: const TextStyle(fontSize: 20, fontWeight: FontWeight.w700),
              ),
            ],
          ),
        ),
        _zoomPill(),
        const SizedBox(width: 8),
        _mode(),
        _viewMenu(doc, page),
        if (widget.onFocus != null)
          OutlinedButton.icon(
            style: OutlinedButton.styleFrom(
              backgroundColor: Theme.of(context).colorScheme.surface,
              foregroundColor: Theme.of(context).colorScheme.onSurface,
              padding: const EdgeInsets.symmetric(horizontal: 12),
              side: BorderSide(color: Theme.of(context).colorScheme.outlineVariant),
              shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(8)),
            ),
            onPressed: widget.onFocus,
            icon: const Icon(Icons.fit_screen, size: 18),
            label: const Text('Focus'),
          ),
      ],
    ),
  );

  Widget _swapMarker(Json target, List<double> art, double scale) {
    final r = nodeRect(target, local: false).shift(Offset(-art[0], -art[1]));
    return Positioned(
      left: r.left * scale,
      top: r.top * scale,
      width: r.width * scale,
      height: r.height * scale,
      child: IgnorePointer(
        child: DecoratedBox(
          decoration: BoxDecoration(
            color: const Color(0x33456cfa),
            border: Border.all(color: const Color(0xff8bb7ff), width: 3),
          ),
          child: const Center(
            child: FittedBox(child: Icon(Icons.swap_horiz, color: Colors.white, size: 32)),
          ),
        ),
      ),
    );
  }

  Widget _productGpu(Json view, double scale, StudioDocument doc) {
    final rect = (view['rect'] as List).cast<int>();
    return Positioned(
      key: ValueKey('fixture-${view['id']}'),
      left: rect[0] * scale,
      top: rect[1] * scale,
      width: rect[2] * scale,
      height: rect[3] * scale,
      child: ForeignGpuLayer(
        bridge: doc.bridge,
        request: {
          'source': doc.source,
          'revision': doc.inspection?['revision'],
          'view': view['id'],
          'kind': view['kind'],
          'width': rect[2].clamp(120, 1280),
          'height': rect[3].clamp(100, 800),
          'value': 0.5,
          'screen': doc.projection?['name'],
        },
      ),
    );
  }

  Widget _foreignGpu(Json view, double scale, StudioDocument doc) {
    final rect = gpuGesture?['id'] == view['id'] && gpuDraft != null ? gpuDraft! : nodeRect(view);
    final selected =
        editMode && !doc.livePreview && doc.selectedIds.isEmpty && selectedGpu == view['id'];
    final editable = editMode && !doc.livePreview && view['placement'] is Json;
    return Positioned(
      key: ValueKey('gpu-${view['id']}'),
      left: rect.left * scale,
      top: rect.top * scale,
      width: rect.width * scale,
      height: rect.height * scale,
      child: Stack(
        fit: StackFit.expand,
        children: [
          ForeignGpuLayer(
            bridge: doc.bridge,
            request: {
              'adapter': 'generic',
              'source': doc.source,
              'revision': doc.inspection?['revision'],
              'view': view['id'],
              'screen': view['screen'],
              'refresh': doc.gpuRefresh,
              'values': {
                for (final id in view['parameters'] as List)
                  id.toString(): doc.preview.value(id as int),
              },
              if (doc.gpuEndpoint.isNotEmpty) 'endpoint': doc.gpuEndpoint,
            },
          ),
          if (editable)
            IgnorePointer(
              child: DecoratedBox(
                decoration: BoxDecoration(
                  border: Border.all(color: selected ? Colors.lightBlueAccent : Colors.blueGrey),
                ),
              ),
            ),
          if (selected && view['placement']['resize'] == true)
            const Align(
              alignment: Alignment.bottomRight,
              child: IgnorePointer(
                child: ColoredBox(
                  color: Colors.lightBlueAccent,
                  child: SizedBox(width: 10, height: 10),
                ),
              ),
            ),
        ],
      ),
    );
  }

  Widget _position(Json node, List<double> art, double scale, String root) {
    final base = nodeRect(node, local: false);
    final owner = 'root/${node['topIndex']}';
    final edited = draft[owner], old = original[owner];
    final box = edited == null || old == null
        ? base
        : node['id'] == owner && node['type'] == 'Label'
        ? Rect.fromLTWH(edited.left + art[0], edited.top + art[1], edited.width, edited.height)
        : base.shift(edited.topLeft - old.topLeft);
    final rect = [box.left, box.top, box.width, box.height];
    if (rect[2] <= 0 || rect[3] <= 0) return const SizedBox.shrink();
    final content = buildCanvasNodeFace(widget.document, node, rect, scale, root);
    return Positioned(
      left: (rect[0] - art[0]) * scale,
      top: (rect[1] - art[1]) * scale,
      width: rect[2] * scale,
      height: rect[3] * scale,
      child: IgnorePointer(
        child: DecoratedBox(
          decoration: BoxDecoration(
            border: outlines ? Border.all(color: Colors.white24, width: 0.5) : null,
          ),
          child: ClipRect(child: content),
        ),
      ),
    );
  }

  Widget _selection(Json node, List<double> art, double scale) {
    final edited = draft[node['id']];
    final base = nodeRect(node, local: false).shift(Offset(-art[0], -art[1]));
    final bounds = edited ?? base;
    final r = Rect.fromLTWH(
      bounds.left * scale,
      bounds.top * scale,
      bounds.width * scale,
      bounds.height * scale,
    );
    final doc = widget.document;
    final slots = doc.qLinkSlotsFor(node);
    final colours = Theme.of(context).colorScheme;
    final label = node['type'] == 'Label';
    final editable = node['editable'] == true && !_locked(node['id'] as String);
    final handle =
        editMode && editable && widget.document.selectedIds.length == 1 && swapDestination == null;
    // Keep the frame and resize grip out of the text's content area.
    return Positioned.fromRect(
      rect: r,
      child: IgnorePointer(
        child: Stack(
          fit: StackFit.expand,
          clipBehavior: Clip.none,
          children: [
            DecoratedBox(
              decoration: BoxDecoration(
                border: Border.all(
                  color: slots.isNotEmpty
                      ? colours.primary
                      : editable
                      ? Colors.lightBlueAccent
                      : Colors.orangeAccent,
                  width: 2,
                  strokeAlign: label ? BorderSide.strokeAlignOutside : BorderSide.strokeAlignInside,
                ),
              ),
            ),
            if (slots.isNotEmpty)
              Positioned(
                top: 0,
                right: 0,
                child: DecoratedBox(
                  decoration: BoxDecoration(
                    color: colours.primary,
                    borderRadius: BorderRadius.circular(4),
                  ),
                  child: Padding(
                    padding: const EdgeInsets.symmetric(horizontal: 4, vertical: 1),
                    child: Text(
                      slots.map((slot) => 'Q$slot').join(' · '),
                      style: TextStyle(
                        color: colours.onPrimary,
                        fontSize: 10,
                        fontWeight: FontWeight.w700,
                      ),
                    ),
                  ),
                ),
              ),
            if (handle)
              Positioned(
                right: label ? -5 : 0,
                bottom: label ? -5 : 0,
                width: 9,
                height: 9,
                child: const ColoredBox(color: Colors.lightBlueAccent),
              ),
          ],
        ),
      ),
    );
  }
}
