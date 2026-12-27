// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

import 'canvas.dart';
import 'document.dart';
import 'inspector_panel.dart';
import 'navigator_panel.dart';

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
      return SizedBox.square(
        dimension: 44,
        child: IconButton(
          tooltip: label,
          icon: Icon(icon, color: enabled ? Colors.white70 : Colors.white24),
          onPressed: enabled ? () => doc.selectScreen(pages[target], fromUser: true) : null,
        ),
      );
    }
    return Row(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        arrow(index - 1, 'Previous screen', Icons.chevron_left),
        Expanded(child: center),
        arrow(index + 1, 'Next screen', Icons.chevron_right),
      ],
    );
  }
}

/// Overlay the editor instead of resizing the artboard on every drag.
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
  static const _quickHeight = 88.0;
  static const _handleHeight = 44.0;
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
      closing = next == SheetStop.closed ? stop : SheetStop.closed;
      draggingTop = null;
      stop = next;
    });
  }

  bool get hasPanel => stop != SheetStop.closed || draggingTop != null;

  void peekSelection() {
    // Leave the entire landscape artboard reachable. In portrait a quick
    // inspector uses the space below the much shorter MPC artboard.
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
    final heights = stops.keys.toList();
    if (top) {
      final threshold = math.min(full * .5, 76.0);
      final wasOpen = stop == SheetStop.navigation;
      final distance = wasOpen ? full - dragHeight : dragHeight;
      final open = velocity.abs() > 380
          ? velocity > 0
          : distance > threshold
          ? !wasOpen
          : wasOpen;
      snap(
        open
            ? SheetStop.navigation
            : wasOpen
            ? SheetStop.closed
            : stop,
      );
      return;
    }
    final projected = dragHeight + velocity * .12;
    final target = heights.reduce((a, b) => (a - projected).abs() <= (b - projected).abs() ? a : b);
    snap(stops[target]!);
  }

  Widget _reportButton() {
    final colours = Theme.of(context).colorScheme;
    return IconButton(
      tooltip: 'Report a problem',
      onPressed: widget.onReport,
      constraints: const BoxConstraints.tightFor(width: 44, height: 44),
      padding: EdgeInsets.zero,
      color: colours.onSurface,
      style: IconButton.styleFrom(backgroundColor: colours.surface),
      icon: const Icon(Icons.bug_report_outlined, size: 23),
    );
  }

  Widget _handle(bool top, double height, double full) {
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
    final surface = Theme.of(context).colorScheme;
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
    final caption = SizedBox.expand(
      child: ColoredBox(
        color: surface.surface,
        child: Padding(
          padding: EdgeInsets.symmetric(
            horizontal: paging
                ? 12
                : top
                ? 6
                : 14,
          ),
          child: Row(
            mainAxisAlignment: MainAxisAlignment.center,
            children: [
              Flexible(
                child: Text(
                  paging ? name : title,
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  style: TextStyle(
                    color: surface.onSurface,
                    fontWeight: FontWeight.w600,
                    fontSize: 13,
                  ),
                ),
              ),
              Icon(
                top == expand ? Icons.keyboard_arrow_down : Icons.keyboard_arrow_up,
                color: surface.onSurface,
                size: 19,
              ),
            ],
          ),
        ),
      ),
    );
    final handle = Semantics(
      button: true,
      label: paging ? '$name, $label' : label,
      excludeSemantics: true,
      onTap: tap,
      child: GestureDetector(
        behavior: HitTestBehavior.opaque,
        onTap: tap,
        onVerticalDragStart: (_) => setState(() {
          closing = SheetStop.closed;
          draggingTop = top;
          dragHeight = height;
        }),
        onVerticalDragUpdate: (details) => setState(() {
          dragHeight = (dragHeight + (top ? 1 : -1) * details.delta.dy).clamp(0, full).toDouble();
        }),
        onVerticalDragEnd: (details) =>
            _release(top, (top ? 1 : -1) * (details.primaryVelocity ?? 0), full),
        onVerticalDragCancel: () => snap(stop),
        child: ClipPath(
          clipper: _PanelTabShape(top: top),
          child: caption,
        ),
      ),
    );
    return SizedBox(
      height: _handleHeight,
      child: Stack(
        fit: StackFit.expand,
        children: [
          Center(
            child: Padding(
              padding: EdgeInsets.symmetric(horizontal: top ? 88 : 8),
              child: SizedBox(
                width: paging ? 280 : 192,
                height: _handleHeight,
                child: paging ? ScreenPager(widget.doc, handle) : handle,
              ),
            ),
          ),
          if (top && widget.canvasModes != null)
            PositionedDirectional(start: 4, top: 0, child: widget.canvasModes!),
          if (top)
            PositionedDirectional(
              end: 4,
              top: 0,
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [if (widget.viewOptions != null) widget.viewOptions!, _reportButton()],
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
    final handle = _handle(top, height, full);
    final body = SizedBox(
      height: full,
      child: !active && !outgoing
          ? null
          : IgnorePointer(
              ignoring: outgoing,
              child: Material(
                color: Theme.of(context).colorScheme.surface,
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
            ),
    );
    final edge = height - full;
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
      child: Column(
        mainAxisSize: MainAxisSize.min,
        children: [if (top) body, handle, if (!top) body],
      ),
    );
  }

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (_, bounds) {
      final wide = MediaQuery.orientationOf(context) == Orientation.landscape;
      final extent = math.min(48.0, wide ? bounds.maxWidth : bounds.maxHeight);
      final colours = Theme.of(context).colorScheme;
      final rail = DecoratedBox(
        decoration: BoxDecoration(
          color: colours.surface,
          border: Border(
            right: wide ? BorderSide(color: colours.outlineVariant) : BorderSide.none,
            bottom: wide ? BorderSide.none : BorderSide(color: colours.outlineVariant),
          ),
        ),
        child: SizedBox(
          width: wide ? extent : null,
          height: wide ? null : extent,
          child: Center(
            child: SingleChildScrollView(
              scrollDirection: wide ? Axis.vertical : Axis.horizontal,
              child: widget.toolbar,
            ),
          ),
        ),
      );
      final stage = Expanded(
        child: LayoutBuilder(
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
                      vertical: size.maxHeight >= 100 ? _handleHeight : 0,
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
                    PositionedDirectional(end: 12, bottom: _handleHeight + 8, child: widget.agent!),
                ],
              ),
            );
          },
        ),
      );
      return Flex(
        direction: wide ? Axis.horizontal : Axis.vertical,
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [rail, stage],
      );
    },
  );
}

class _PanelTabShape extends CustomClipper<Path> {
  const _PanelTabShape({required this.top});
  final bool top;

  @override
  Path getClip(Size size) {
    final inset = math.min(18.0, size.width * .14);
    return Path()
      ..moveTo(top ? 0 : inset, 0)
      ..lineTo(top ? size.width : size.width - inset, 0)
      ..lineTo(top ? size.width - inset : size.width, size.height)
      ..lineTo(top ? inset : 0, size.height)
      ..close();
  }

  @override
  bool shouldReclip(_PanelTabShape oldClipper) => top != oldClipper.top;
}
