// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

import 'canvas.dart';
import 'document.dart';
import 'inspector_panel.dart';
import 'navigator_panel.dart';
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
/// Procreate/Figma Tool Island, and clean rounded drawer sheets.
class MobilePanels extends StatefulWidget {
  const MobilePanels({
    super.key,
    required this.doc,
    required this.canvas,
    required this.toolbar,
    required this.onReport,
    this.canvasModes,
    this.viewOptions,
    this.agent,
    this.keyboard = false,
  });
  final StudioDocument doc;
  final Widget canvas, toolbar;
  final Widget? canvasModes, viewOptions, agent;
  final VoidCallback onReport;
  final bool keyboard;

  @override
  State<MobilePanels> createState() => MobilePanelsState();
}

enum SheetStop { closed, navigation, quick, inspector }

class MobilePanelsState extends State<MobilePanels> {
  static const _quickHeight = 96.0;
  static const _handleHeight = 46.0;
  SheetStop stop = SheetStop.closed;
  SheetStop closing = SheetStop.closed;
  bool? draggingTop;
  double dragHeight = 0;

  @override
  void didUpdateWidget(MobilePanels oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (widget.doc.livePreview || oldWidget.doc != widget.doc) {
      stop = SheetStop.closed;
      closing = SheetStop.closed;
      draggingTop = null;
    }
  }

  void snap(SheetStop next) {
    if (!mounted) return;
    FocusManager.instance.primaryFocus?.unfocus();
    setState(() {
      final alreadyAtZero = draggingTop != null && dragHeight <= 0.5;
      closing = (next == SheetStop.closed && !alreadyAtZero && stop != SheetStop.closed)
          ? stop
          : SheetStop.closed;
      draggingTop = null;
      stop = next;
    });
  }

  bool get hasPanel => stop != SheetStop.closed || draggingTop != null;

  void peekSelection() {
    if (!mounted ||
        hasPanel ||
        widget.keyboard ||
        widget.doc.selected == null ||
        ModalRoute.of(context)?.isCurrent != true) {
      return;
    }
    final size = context.size;
    if (size == null || size.height < size.width || size.height < 460) return;
    snap(SheetStop.quick);
  }

  void collapse() => snap(SheetStop.closed);

  void _release(bool top, double velocity, double full) {
    final stops = <double, SheetStop>{
      0: SheetStop.closed,
      if (!top && full > _quickHeight + 20) _quickHeight: SheetStop.quick,
      full: top ? SheetStop.navigation : SheetStop.inspector,
    };
    if (velocity.abs() > 320) {
      final list = stops.entries.toList()..sort((a, b) => a.key.compareTo(b.key));
      final next = velocity > 0
          ? list.firstWhere((e) => e.key >= dragHeight, orElse: () => list.last).value
          : list.lastWhere((e) => e.key <= dragHeight, orElse: () => list.first).value;
      snap(next);
      return;
    }
    final nearest = stops.entries.reduce(
      (a, b) => (a.key - dragHeight).abs() < (b.key - dragHeight).abs() ? a : b,
    );
    snap(nearest.value);
  }

  Widget _reportButton() => IconButton(
    tooltip: 'Report a problem',
    visualDensity: VisualDensity.compact,
    padding: const EdgeInsets.all(6),
    constraints: const BoxConstraints(minWidth: 34, minHeight: 34),
    onPressed: widget.onReport,
    icon: const Icon(Icons.bug_report_outlined, size: 18, color: Colors.white70),
  );

  Widget _handle(bool top, double height, double full, {bool insideSheet = false}) {
    final open = top
        ? stop == SheetStop.navigation
        : stop == SheetStop.quick || stop == SheetStop.inspector;
    final expand = !open || stop == SheetStop.quick;
    final title = top
        ? 'Screens and Library'
        : stop == SheetStop.quick
        ? 'More properties'
        : 'Inspector';
    final label = expand ? 'Open $title' : 'Close $title';
    final colours = Theme.of(context).colorScheme;

    void tap() => snap(
      !expand
          ? SheetStop.closed
          : top
          ? SheetStop.navigation
          : open || full <= _quickHeight + 20
          ? SheetStop.inspector
          : SheetStop.quick,
    );

    final paging = top && !open && widget.doc.screens.length > 1;
    final name = widget.doc.screen?['name']?.toString() ?? title;

    final pill = InkWell(
      borderRadius: BorderRadius.circular(10),
      onTap: tap,
      child: Container(
        height: 34,
        padding: const EdgeInsets.symmetric(horizontal: 12),
        decoration: BoxDecoration(
          color: insideSheet
              ? colours.surfaceContainerHigh
              : Colors.white.withValues(alpha: 0.08),
          borderRadius: BorderRadius.circular(10),
          border: Border.all(
            color: insideSheet
                ? colours.outlineVariant
                : Colors.white.withValues(alpha: 0.12),
          ),
        ),
        child: Row(
          mainAxisSize: MainAxisSize.min,
          mainAxisAlignment: MainAxisAlignment.center,
          children: [
            Flexible(
              child: Text(
                paging ? name : title,
                maxLines: 1,
                overflow: TextOverflow.ellipsis,
                style: TextStyle(
                  color: insideSheet ? colours.onSurface : Colors.white,
                  fontWeight: FontWeight.w600,
                  fontSize: 12.5,
                ),
              ),
            ),
            const SizedBox(width: 4),
            Icon(
              top == expand ? Icons.keyboard_arrow_down : Icons.keyboard_arrow_up,
              color: insideSheet ? colours.onSurfaceVariant : Colors.white70,
              size: 17,
            ),
          ],
        ),
      ),
    );

    final draggablePill = Semantics(
      button: true,
      label: paging ? '$name, $label' : label,
      excludeSemantics: true,
      onTap: tap,
      child: GestureDetector(
        behavior: HitTestBehavior.opaque,
        onVerticalDragStart: (_) => setState(() {
          draggingTop = top;
          dragHeight = height;
        }),
        onVerticalDragUpdate: (details) => setState(() {
          dragHeight = (dragHeight + (top ? 1 : -1) * details.delta.dy).clamp(0, full).toDouble();
        }),
        onVerticalDragEnd: (details) =>
            _release(top, (top ? 1 : -1) * (details.primaryVelocity ?? 0), full),
        onVerticalDragCancel: () => snap(stop),
        child: pill,
      ),
    );

    if (insideSheet) {
      return SizedBox(
        height: _handleHeight,
        child: Center(
          child: paging ? ScreenPager(widget.doc, draggablePill) : draggablePill,
        ),
      );
    }

    if (top) {
      return Padding(
        padding: const EdgeInsets.fromLTRB(10, 6, 10, 0),
        child: StudioGlassCapsule(
          borderRadius: 14,
          padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 4),
          child: SizedBox(
            height: 38,
            child: Row(
              children: [
                if (widget.canvasModes != null) ...[
                  widget.canvasModes!,
                  const SizedBox(width: 6),
                ],
                Expanded(
                  child: Center(
                    child: paging ? ScreenPager(widget.doc, draggablePill) : draggablePill,
                  ),
                ),
                if (widget.viewOptions != null) widget.viewOptions!,
                _reportButton(),
              ],
            ),
          ),
        ),
      );
    }

    // Bottom closed Tool Island
    return Padding(
      padding: const EdgeInsets.fromLTRB(8, 0, 8, 10),
      child: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          StudioGlassCapsule(
            borderRadius: 16,
            padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 4),
            child: FittedBox(
              fit: BoxFit.scaleDown,
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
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
                  draggablePill,
                ],
              ),
            ),
          ),
        ],
      ),
    );
  }

  Widget _sheet(bool top, double full) {
    final active =
        draggingTop == top ||
        (top
            ? stop == SheetStop.navigation
            : stop == SheetStop.quick || stop == SheetStop.inspector);
    final height = draggingTop == top
        ? math.min(dragHeight, full)
        : !active
        ? 0.0
        : stop == SheetStop.quick
        ? math.min(full, _quickHeight)
        : full;
    final outgoing = top
        ? closing == SheetStop.navigation
        : closing == SheetStop.quick || closing == SheetStop.inspector;
    final quick =
        !top &&
        full > _quickHeight + 20 &&
        (draggingTop == false
            ? height <= _quickHeight
            : stop == SheetStop.quick || closing == SheetStop.quick);

    final showSheetChrome = active || outgoing || draggingTop == top;
    final handle = _handle(top, height, full, insideSheet: showSheetChrome);

    final body = SizedBox(
      height: full,
      child: !active && !outgoing
          ? null
          : IgnorePointer(
              ignoring: outgoing,
              child: top
                  ? SingleChildScrollView(
                      child: SizedBox(
                        height: math.max(full, 252.0),
                        child: NavigatorPanel(
                          doc: widget.doc,
                          compact: true,
                          onPicked: collapse,
                          onInspect: () => snap(SheetStop.inspector),
                          onLayerSelected: () => snap(
                            MediaQuery.orientationOf(context) == Orientation.portrait &&
                                    full > _quickHeight + 20
                                ? SheetStop.quick
                                : SheetStop.inspector,
                          ),
                        ),
                      ),
                    )
                  : Align(
                      alignment: Alignment.topCenter,
                      child: SizedBox(
                        height: quick ? _quickHeight : full,
                        child: Inspector(
                          doc: widget.doc,
                          compact: true,
                          quick: quick,
                          onExpand: () => snap(SheetStop.inspector),
                        ),
                      ),
                    ),
            ),
    );

    final edge = showSheetChrome ? height - full : 0.0;
    return AnimatedPositioned(
      key: ValueKey(top),
      duration: draggingTop != null ? Duration.zero : const Duration(milliseconds: 185),
      curve: Curves.easeOutCubic,
      onEnd: () {
        if (mounted && outgoing && stop == SheetStop.closed && draggingTop == null) {
          setState(() => closing = SheetStop.closed);
        }
      },
      left: 0,
      right: 0,
      top: top ? edge : null,
      bottom: top ? null : edge,
      child: showSheetChrome
          ? StudioSheetChrome(top: top, handle: handle, child: body)
          : handle,
    );
  }

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (_, bounds) {
      final wide = MediaQuery.orientationOf(context) == Orientation.landscape;
      return LayoutBuilder(
        builder: (_, size) {
          final full = math.max(
            1.0,
            math.min(
              size.maxHeight - _handleHeight,
              size.maxHeight * (widget.keyboard ? 1.0 : .74),
            ),
          );
          final top =
              draggingTop ?? (stop == SheetStop.closed ? null : stop == SheetStop.navigation);
          return ColoredBox(
            color: SkinCanvas.compactBackground,
            child: Stack(
              fit: StackFit.expand,
              children: [
                Padding(
                  padding: EdgeInsets.symmetric(
                    vertical: wide || size.maxHeight < 120 ? 0 : 58,
                  ),
                  child: widget.canvas,
                ),
                if (draggingTop == null &&
                    (stop == SheetStop.navigation || stop == SheetStop.inspector))
                  GestureDetector(
                    behavior: HitTestBehavior.opaque,
                    excludeFromSemantics: true,
                    onTap: widget.keyboard
                        ? () => FocusManager.instance.primaryFocus?.unfocus()
                        : collapse,
                  ),
                if (!widget.doc.livePreview && size.maxHeight >= _handleHeight) ...[
                  if (top != false)
                    _sheet(true, full)
                  else
                    Positioned(top: 0, left: 0, right: 0, child: _handle(true, 0, full)),
                  if (top != true) _sheet(false, full),
                ],
                if (size.maxHeight < _handleHeight)
                  PositionedDirectional(end: 4, top: 0, child: _reportButton()),
                if (widget.agent != null &&
                    !widget.keyboard &&
                    !hasPanel &&
                    closing == SheetStop.closed &&
                    size.maxHeight >= 130)
                  PositionedDirectional(
                    end: 12,
                    bottom: _handleHeight + 22,
                    child: widget.agent!,
                  ),
              ],
            ),
          );
        },
      );
    },
  );
}
