// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';

import 'package:material_ui/material_ui.dart';

import 'display_names.dart';
import 'document.dart';
import 'inspector_panel.dart';
import 'navigator_panel.dart';
import 'studio_theme.dart';

class ScreenPager extends StatelessWidget {
  const ScreenPager(this.doc, this.center, {super.key});
  final StudioDocument doc;
  final Widget center;

  @override
  Widget build(BuildContext context) {
    final pages = doc.screens;
    final index = pages.indexWhere(
      (page) => page['tab'] == doc.screen?['tab'] && page['screen'] == doc.screen?['screen'],
    );
    if (index < 0 || pages.length < 2) return center;
    Widget arrow(int target, String label, IconData icon) {
      final enabled = !doc.busy && target >= 0 && target < pages.length;
      return SizedBox(
        width: 34,
        height: 36,
        child: IconButton(
          padding: EdgeInsets.zero,
          visualDensity: VisualDensity.compact,
          tooltip: label,
          icon: Icon(icon, size: 18, color: enabled ? Colors.white70 : Colors.white24),
          onPressed: enabled ? () => doc.selectScreen(pages[target], fromUser: true) : null,
        ),
      );
    }

    return Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        arrow(index - 1, 'Previous screen', Icons.chevron_left),
        Flexible(child: center),
        arrow(index + 1, 'Next screen', Icons.chevron_right),
      ],
    );
  }
}

/// The canvas-first phone editor: a compact top bar, the screen row, the canvas, the selected element
/// and a bottom bar. Screens, layers and properties open as bottom sheets.
class MobilePanels extends StatefulWidget {
  const MobilePanels({
    super.key,
    required this.doc,
    required this.canvas,
    required this.title,
    required this.onBack,
    required this.onPlay,
    required this.onExport,
    required this.onAdd,
    required this.onQLinks,
    required this.onAssistant,
    this.canvasModes,
    this.viewOptions,
    this.syncControls,
    this.onOpenDrawer,
    this.agentVisible = false,
    this.keyboard = false,
  });
  final StudioDocument doc;
  final Widget canvas;
  final String title;

  /// A null callback shows its button disabled.
  final VoidCallback? onBack, onPlay, onExport, onAdd, onQLinks, onAssistant, onOpenDrawer;
  final Widget? canvasModes, viewOptions, syncControls;

  /// The assistant covers the lower part, so the rows below the canvas make room for it.
  final bool agentVisible;
  final bool keyboard;

  @override
  State<MobilePanels> createState() => MobilePanelsState();
}

enum SheetStop { closed, navigation, layers, quick, inspector }

class MobilePanelsState extends State<MobilePanels> {
  SheetStop stop = SheetStop.closed;
  bool _sheetOpen = false;
  BuildContext? _sheetContext;

  @override
  void didUpdateWidget(MobilePanels oldWidget) {
    super.didUpdateWidget(oldWidget);
    if ((widget.doc.livePreview || oldWidget.doc != widget.doc) && _sheetOpen) {
      collapse();
    }
  }

  bool get hasPanel => _sheetOpen || stop != SheetStop.closed;

  /// Do not auto-open a modal sheet on simple canvas selection taps.
  void peekSelection() {}

  void collapse() => snap(SheetStop.closed);

  void snap(SheetStop next) {
    if (!mounted) return;
    FocusManager.instance.primaryFocus?.unfocus();
    if (next == SheetStop.closed) {
      final ctx = _sheetContext;
      if (ctx != null && ctx.mounted) {
        Navigator.of(ctx).pop();
      } else if (_sheetOpen) {
        Navigator.of(context).maybePop();
      }
      setState(() => stop = SheetStop.closed);
      return;
    }

    if (_sheetOpen) {
      final ctx = _sheetContext;
      if (ctx != null && ctx.mounted) {
        Navigator.of(ctx).pop();
      }
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (mounted) unawaited(_openNativeSheet(next));
      });
      return;
    }

    unawaited(_openNativeSheet(next));
  }

  Future<void> _openNativeSheet(SheetStop target) async {
    if (!mounted || _sheetOpen) return;
    final tokens = context.studio;
    final isNav = target == SheetStop.navigation || target == SheetStop.layers;
    const title = 'Screens and Library';
    setState(() {
      _sheetOpen = true;
      stop = target;
    });

    try {
      await showModalBottomSheet<void>(
        context: context,
        isScrollControlled: true,
        useSafeArea: true,
        showDragHandle: true,
        backgroundColor: tokens.surface1,
        shape: const RoundedRectangleBorder(
          borderRadius: BorderRadius.vertical(top: Radius.circular(18)),
        ),
        builder: (sheetCtx) {
          _sheetContext = sheetCtx;
          return Padding(
            padding: EdgeInsets.only(bottom: MediaQuery.viewInsetsOf(sheetCtx).bottom),
            child: DraggableScrollableSheet(
              initialChildSize: 0.62,
              minChildSize: 0.32,
              maxChildSize: 0.92,
              expand: false,
              builder: (_, scrollController) => Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  if (isNav) ...[
                    Padding(
                      padding: EdgeInsets.fromLTRB(
                        tokens.spaceLg,
                        0,
                        tokens.spaceSm,
                        tokens.spaceSm,
                      ),
                      child: Row(
                        children: [
                          Expanded(child: Text(title, style: tokens.title)),
                          IconButton(
                            tooltip: 'Close',
                            visualDensity: VisualDensity.compact,
                            onPressed: () => Navigator.of(sheetCtx).pop(),
                            icon: Icon(Icons.close, size: tokens.iconMd),
                          ),
                        ],
                      ),
                    ),
                    Divider(height: 1, color: tokens.borderSubtle),
                  ],
                  Expanded(
                    child: isNav
                        ? NavigatorPanel(
                            doc: widget.doc,
                            compact: true,
                            initialTab: target == SheetStop.layers ? 1 : 0,
                            onPicked: () => Navigator.of(sheetCtx).pop(),
                            onInspect: () {
                              Navigator.of(sheetCtx).pop();
                              WidgetsBinding.instance.addPostFrameCallback((_) {
                                if (mounted) snap(SheetStop.inspector);
                              });
                            },
                            onLayerSelected: () => Navigator.of(sheetCtx).pop(),
                          )
                        : Inspector(
                            doc: widget.doc,
                            compact: true,
                            quick: false,
                            scrollController: scrollController,
                          ),
                  ),
                ],
              ),
            ),
          );
        },
      );
    } finally {
      _sheetContext = null;
      if (mounted) {
        setState(() {
          _sheetOpen = false;
          stop = SheetStop.closed;
        });
      }
    }
  }

  Widget _icon(String tip, IconData shape, VoidCallback? action) => IconButton(
    tooltip: tip,
    visualDensity: VisualDensity.compact,
    onPressed: action,
    icon: Icon(shape, size: 20),
  );

  Widget _topBar(List<Widget> middle) {
    final tokens = context.studio;
    const height = Size(44, 44);
    final doc = widget.doc;
    return Padding(
      padding: const EdgeInsets.fromLTRB(10, 6, 10, 6),
      child: Row(
        children: [
          Tooltip(
            message: 'Back to Skins',
            child: OutlinedButton(
              onPressed: widget.onBack,
              style: OutlinedButton.styleFrom(minimumSize: height, padding: EdgeInsets.zero),
              child: const Icon(Icons.arrow_back, size: 20),
            ),
          ),
          const SizedBox(width: 8),
          Expanded(
            child: Text(
              widget.title,
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
              style: tokens.title,
            ),
          ),
          ...middle,
          const SizedBox(width: 6),
          Tooltip(
            message: 'Undo',
            child: OutlinedButton(
              onPressed: doc.busy || !doc.canUndo ? null : doc.undo,
              style: OutlinedButton.styleFrom(minimumSize: height, padding: EdgeInsets.zero),
              child: const Icon(Icons.undo, size: 20),
            ),
          ),
          const SizedBox(width: 6),
          OutlinedButton(
            onPressed: widget.onPlay,
            style: OutlinedButton.styleFrom(
              minimumSize: height,
              padding: const EdgeInsets.symmetric(horizontal: 12),
            ),
            child: const Text('Play'),
          ),
          const SizedBox(width: 6),
          FilledButton(
            onPressed: widget.onExport,
            style: FilledButton.styleFrom(
              minimumSize: height,
              padding: const EdgeInsets.symmetric(horizontal: 12),
            ),
            child: const Text('Export'),
          ),
        ],
      ),
    );
  }

  Widget _screenPager() {
    final tokens = context.studio;
    final paging = widget.doc.screens.length > 1;
    final name = widget.doc.screen?['name']?.toString() ?? 'Screens and Library';
    final pill = OutlinedButton(
      onPressed: () => snap(SheetStop.navigation),
      style: OutlinedButton.styleFrom(
        minimumSize: const Size(0, 36),
        padding: const EdgeInsets.symmetric(horizontal: 8),
      ),
      child: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          Flexible(
            child: Text(
              paging ? name : 'Screens and Library',
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
            ),
          ),
          Icon(Icons.keyboard_arrow_down, size: 16, color: tokens.textSecondary),
        ],
      ),
    );
    return Center(child: paging ? ScreenPager(widget.doc, pill) : pill);
  }

  /// Menu, screen stepping, redo, sync and view options.
  List<Widget> _screenTools({required double pagerWidth}) {
    final doc = widget.doc;
    final pager = _screenPager();
    return [
      _icon('Menu', Icons.menu_rounded, widget.onOpenDrawer),
      if (pagerWidth > 0) SizedBox(width: pagerWidth, child: pager) else Expanded(child: pager),
      _icon('Redo', Icons.redo, doc.busy || !doc.canRedo ? null : doc.redo),
      if (widget.syncControls != null) widget.syncControls!,
      if (widget.viewOptions != null) widget.viewOptions!,
    ];
  }

  Widget _selectionRow() {
    final tokens = context.studio;
    final count = widget.doc.selectedIds.length;
    final node = count == 1 ? widget.doc.selected : null;
    final label = count > 1
        ? '$count selected'
        : node != null
        ? displayName(node['name'])
        : 'Nothing selected';
    return Padding(
      padding: const EdgeInsets.fromLTRB(12, 6, 10, 6),
      child: Row(
        children: [
          Expanded(
            child: Align(
              alignment: Alignment.centerLeft,
              child: Container(
                padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 6),
                decoration: BoxDecoration(
                  color: tokens.surface4,
                  borderRadius: BorderRadius.circular(tokens.radiusPill),
                ),
                child: Text(
                  label,
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  style: tokens.bodyStrong,
                ),
              ),
            ),
          ),
          if (widget.keyboard)
            _icon(
              'Hide keyboard',
              Icons.keyboard_hide,
              () => FocusManager.instance.primaryFocus?.unfocus(),
            ),
          if (widget.canvasModes != null) widget.canvasModes!,
          const SizedBox(width: 8),
          OutlinedButton(onPressed: () => snap(SheetStop.inspector), child: const Text('Inspect')),
        ],
      ),
    );
  }

  List<Widget> _barItems() {
    final tokens = context.studio;
    Widget item(String label, IconData shape, VoidCallback? action, {String? tip}) {
      final colour = action == null ? tokens.textMuted.withValues(alpha: .5) : tokens.textPrimary;
      final button = InkWell(
        borderRadius: BorderRadius.circular(tokens.radiusSm),
        onTap: action,
        child: ConstrainedBox(
          constraints: const BoxConstraints(minWidth: 56, minHeight: 48),
          child: Column(
            mainAxisAlignment: MainAxisAlignment.center,
            mainAxisSize: MainAxisSize.min,
            children: [
              Icon(shape, size: 20, color: colour),
              const SizedBox(height: 2),
              Text(
                label,
                maxLines: 1,
                overflow: TextOverflow.ellipsis,
                style: tokens.caption.copyWith(color: colour),
              ),
            ],
          ),
        ),
      );
      return tip == null ? button : Tooltip(message: tip, child: button);
    }

    return [
      item('Screens', Icons.web_asset, () => snap(SheetStop.navigation)),
      item('Add', Icons.add_box_outlined, widget.onAdd, tip: 'Place element'),
      item('Layers', Icons.layers_outlined, () => snap(SheetStop.layers)),
      item('Q-Link', Icons.link_rounded, widget.onQLinks),
      item('Assistant', Icons.auto_awesome_outlined, widget.onAssistant),
    ];
  }

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, size) {
      final tokens = context.studio;
      // A landscape phone has the width and lacks the height, so the rows are merged.
      final wide = size.maxWidth >= 640;
      final bars = !widget.doc.livePreview;
      final tall = size.maxHeight >= 260;
      final line = BorderSide(color: tokens.borderSubtle);
      return ColoredBox(
        color: tokens.surface1,
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            if (bars && size.maxHeight >= 100)
              _topBar(wide ? _screenTools(pagerWidth: 190) : const []),
            if (bars && !wide && !widget.keyboard && tall)
              Padding(
                padding: const EdgeInsets.fromLTRB(4, 0, 6, 4),
                child: Row(children: _screenTools(pagerWidth: 0)),
              ),
            Expanded(key: const ValueKey('board'), child: widget.canvas),
            if (bars && !widget.agentVisible && size.maxHeight >= 150)
              DecoratedBox(
                decoration: BoxDecoration(
                  color: tokens.sidebar,
                  border: Border(top: line),
                ),
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    if (wide && !widget.keyboard)
                      Row(
                        children: [
                          Expanded(child: _selectionRow()),
                          ..._barItems(),
                          const SizedBox(width: 8),
                        ],
                      )
                    else
                      _selectionRow(),
                    if (!wide && !widget.keyboard && tall)
                      Padding(
                        padding: const EdgeInsets.fromLTRB(4, 0, 4, 4),
                        child: Row(
                          children: [for (final item in _barItems()) Expanded(child: item)],
                        ),
                      ),
                  ],
                ),
              ),
          ],
        ),
      );
    },
  );
}
