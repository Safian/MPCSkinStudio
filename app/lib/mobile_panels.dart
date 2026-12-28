// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';

import 'package:material_ui/material_ui.dart';

import 'canvas.dart';
import 'display_names.dart';
import 'document.dart';
import 'inspector_panel.dart';
import 'navigator_panel.dart';
import 'studio_theme.dart';
import 'widgets/studio_chrome.dart';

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

/// Canvas-first mobile studio shell with floating frosted-glass HUD,
/// Tool Island, and Flutter's built-in modal bottom sheets for Inspector and
/// Screens & Library.
class MobilePanels extends StatefulWidget {
  const MobilePanels({
    super.key,
    required this.doc,
    required this.canvas,
    required this.toolbar,
    required this.onReport,
    this.canvasModes,
    this.viewOptions,
    this.syncControls,
    this.onOpenDrawer,
    this.agent,
    this.keyboard = false,
  });
  final StudioDocument doc;
  final Widget canvas, toolbar;
  final Widget? canvasModes, viewOptions, syncControls, agent;
  final VoidCallback onReport;
  final VoidCallback? onOpenDrawer;
  final bool keyboard;

  @override
  State<MobilePanels> createState() => MobilePanelsState();
}

enum SheetStop { closed, navigation, quick, inspector }

class MobilePanelsState extends State<MobilePanels> {
  static const _hudInset = 58.0;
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
    final isNav = target == SheetStop.navigation;
    final title = isNav ? 'Screens and Library' : 'Inspector';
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
                      padding: EdgeInsets.fromLTRB(tokens.spaceLg, 0, tokens.spaceSm, tokens.spaceSm),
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

  Widget _reportButton() => IconButton(
    tooltip: 'Report a problem',
    visualDensity: VisualDensity.compact,
    padding: const EdgeInsets.all(6),
    constraints: const BoxConstraints(minWidth: 34, minHeight: 34),
    onPressed: widget.onReport,
    icon: const Icon(Icons.bug_report_outlined, size: 18, color: Colors.white70),
  );

  Widget _pill({
    required String label,
    required IconData icon,
    required VoidCallback onTap,
    bool highlighted = false,
  }) => InkWell(
    borderRadius: BorderRadius.circular(10),
    onTap: onTap,
    child: Container(
      height: 34,
      constraints: const BoxConstraints(maxWidth: 132),
      padding: const EdgeInsets.symmetric(horizontal: 11),
      decoration: BoxDecoration(
        color: highlighted
            ? context.studio.accent.withValues(alpha: 0.22)
            : Colors.white.withValues(alpha: 0.08),
        borderRadius: BorderRadius.circular(10),
        border: Border.all(
          color: highlighted
              ? context.studio.accent.withValues(alpha: 0.55)
              : Colors.white.withValues(alpha: 0.12),
        ),
      ),
      child: Row(
        mainAxisSize: MainAxisSize.min,
        mainAxisAlignment: MainAxisAlignment.center,
        children: [
          Flexible(
            child: Text(
              label,
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
              style: const TextStyle(
                color: Colors.white,
                fontWeight: FontWeight.w600,
                fontSize: 12.5,
              ),
            ),
          ),
          const SizedBox(width: 4),
          Icon(icon, color: Colors.white70, size: 17),
        ],
      ),
    ),
  );

  Widget _topHud() {
    final paging = widget.doc.screens.length > 1;
    final screenName = widget.doc.screen?['name']?.toString() ?? 'Screens and Library';
    final screenPill = _pill(
      label: paging ? screenName : 'Screens and Library',
      icon: Icons.keyboard_arrow_down,
      onTap: () => snap(SheetStop.navigation),
    );

    return Padding(
      padding: const EdgeInsets.fromLTRB(10, 6, 10, 0),
      child: StudioGlassCapsule(
        borderRadius: 14,
        padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 4),
        child: SizedBox(
          height: 38,
          child: Row(
            children: [
              IconButton(
                tooltip: 'Menu',
                visualDensity: VisualDensity.compact,
                padding: const EdgeInsets.all(6),
                constraints: const BoxConstraints(minWidth: 34, minHeight: 34),
                onPressed: widget.onOpenDrawer,
                icon: const Icon(Icons.menu_rounded, size: 20, color: Colors.white),
              ),
              Expanded(
                child: Center(
                  child: paging ? ScreenPager(widget.doc, screenPill) : screenPill,
                ),
              ),
              if (widget.syncControls != null) widget.syncControls!,
            ],
          ),
        ),
      ),
    );
  }

  Widget _bottomHud() {
    final selectedCount = widget.doc.selectedIds.length;
    final selectedNode = selectedCount == 1 ? widget.doc.selected : null;
    final hasSelection = selectedCount > 1 || selectedNode != null;
    final inspectorLabel = selectedCount > 1
        ? '$selectedCount selected'
        : selectedNode != null
        ? displayName(selectedNode['name'])
        : 'Inspector';

    return Padding(
      padding: const EdgeInsets.fromLTRB(8, 0, 8, 10),
      child: StudioGlassCapsule(
        borderRadius: 16,
        padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 4),
        child: FittedBox(
          fit: BoxFit.scaleDown,
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              if (widget.canvasModes != null) ...[
                widget.canvasModes!,
                const SizedBox(width: 2),
              ],
              IconTheme(
                data: const IconThemeData(color: Colors.white, size: 18),
                child: widget.toolbar,
              ),
              Container(
                width: 1,
                height: 20,
                margin: const EdgeInsets.symmetric(horizontal: 6),
                color: Colors.white.withValues(alpha: 0.14),
              ),
              _pill(
                label: inspectorLabel,
                icon: Icons.keyboard_arrow_up,
                highlighted: hasSelection,
                onTap: () => snap(SheetStop.inspector),
              ),
            ],
          ),
        ),
      ),
    );
  }

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (_, size) {
      final wide = MediaQuery.orientationOf(context) == Orientation.landscape;
      return ColoredBox(
        color: SkinCanvas.compactBackground,
        child: Stack(
          fit: StackFit.expand,
          children: [
            Padding(
              padding: EdgeInsets.symmetric(
                vertical: wide || size.maxHeight < 120 ? 0 : _hudInset,
              ),
              child: widget.canvas,
            ),
            if (!widget.doc.livePreview && size.maxHeight >= 52) ...[
              Positioned(top: 0, left: 0, right: 0, child: _topHud()),
              Positioned(bottom: 0, left: 0, right: 0, child: _bottomHud()),
            ],
            if (size.maxHeight < 52)
              PositionedDirectional(end: 4, top: 0, child: _reportButton()),
            if (widget.agent != null &&
                !widget.keyboard &&
                !_sheetOpen &&
                size.maxHeight >= 130)
              PositionedDirectional(end: 12, bottom: 68, child: widget.agent!),
          ],
        ),
      );
    },
  );
}
