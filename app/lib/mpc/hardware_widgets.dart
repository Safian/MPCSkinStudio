import 'dart:async';

import 'package:flutter/gestures.dart';
import 'package:material_ui/material_ui.dart';

import '../studio_theme.dart';

/// Reports the press and the release, so that held buttons and pads work as on the MPC.
class Held extends StatefulWidget {
  const Held({
    super.key,
    required this.onDown,
    required this.onUp,
    required this.builder,
    this.tooltip,
  });

  final VoidCallback onDown, onUp;
  final Widget Function(BuildContext context, bool down) builder;
  final String? tooltip;

  @override
  State<Held> createState() => _HeldState();
}

class _HeldState extends State<Held> {
  var _down = false;

  void _set(bool down) {
    if (down == _down) return;
    setState(() => _down = down);
    down ? widget.onDown() : widget.onUp();
  }

  @override
  void dispose() {
    // Never leave a button or a pad held on the MPC.
    if (_down) widget.onUp();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final child = MouseRegion(
      cursor: SystemMouseCursors.click,
      child: Listener(
        behavior: HitTestBehavior.opaque,
        onPointerDown: (_) => _set(true),
        onPointerUp: (_) => _set(false),
        onPointerCancel: (_) => _set(false),
        child: widget.builder(context, _down),
      ),
    );
    final tooltip = widget.tooltip;
    return tooltip == null ? child : Tooltip(message: tooltip, child: child);
  }
}

/// Turning by dragging up and down, or with the scroll wheel.
class Turned extends StatefulWidget {
  const Turned({
    super.key,
    required this.onTurn,
    required this.builder,
    this.onStart,
    this.onEnd,
    this.onTap,
    this.tooltip,
  });

  final void Function(int steps) onTurn;
  final VoidCallback? onStart, onEnd, onTap;
  final Widget Function(BuildContext context, bool active) builder;
  final String? tooltip;

  @override
  State<Turned> createState() => _TurnedState();
}

class _TurnedState extends State<Turned> {
  static const _pixelsPerStep = 3.0;
  var _carry = 0.0;
  var _active = false;

  void _move(double dy) {
    _carry -= dy / _pixelsPerStep;
    final steps = _carry.truncate();
    if (steps == 0) return;
    _carry -= steps;
    widget.onTurn(steps);
  }

  void _start() {
    _carry = 0;
    setState(() => _active = true);
    widget.onStart?.call();
  }

  void _end() {
    if (!_active) return;
    setState(() => _active = false);
    widget.onEnd?.call();
  }

  @override
  void dispose() {
    final scrolling = _scroll?.isActive ?? false;
    _scroll?.cancel();
    if (_active || scrolling) widget.onEnd?.call();
    super.dispose();
  }

  /// Held until the wheel rests, so that one touch covers all its notches.
  Timer? _scroll;

  void _wheel(PointerSignalEvent event) {
    if (event is! PointerScrollEvent || event.scrollDelta.dy == 0) return;
    if (!(_scroll?.isActive ?? false)) widget.onStart?.call();
    _scroll?.cancel();
    widget.onTurn(event.scrollDelta.dy < 0 ? 1 : -1);
    _scroll = Timer(const Duration(milliseconds: 400), () => widget.onEnd?.call());
  }

  @override
  Widget build(BuildContext context) {
    final child = MouseRegion(
      cursor: SystemMouseCursors.resizeUpDown,
      child: Listener(
        onPointerSignal: _wheel,
        child: GestureDetector(
          behavior: HitTestBehavior.opaque,
          onTap: widget.onTap,
          onVerticalDragStart: (_) => _start(),
          onVerticalDragUpdate: (details) => _move(details.delta.dy),
          onVerticalDragEnd: (_) => _end(),
          onVerticalDragCancel: _end,
          child: widget.builder(context, _active),
        ),
      ),
    );
    final tooltip = widget.tooltip;
    return tooltip == null ? child : Tooltip(message: tooltip, child: child);
  }
}


/// A button of the phone layout.
class DeckKey extends StatelessWidget {
  const DeckKey({
    super.key,
    required this.label,
    required this.onDown,
    required this.onUp,
    this.height = 40,
    this.icon,
    this.color,
    this.selected = false,
  });

  final String label;
  final VoidCallback onDown, onUp;
  final double height;
  final IconData? icon;
  final Color? color;
  final bool selected;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return Held(
      onDown: onDown,
      onUp: onUp,
      builder: (context, down) => Container(
        height: height,
        alignment: Alignment.center,
        decoration: BoxDecoration(
          color: down || selected ? tokens.accent : tokens.surface2,
          border: Border.all(color: down || selected ? tokens.accent : tokens.borderSubtle),
          borderRadius: BorderRadius.circular(9),
        ),
        child: icon == null
            ? FittedBox(
                fit: BoxFit.scaleDown,
                child: Text(
                  label,
                  style: tokens.body.copyWith(
                    fontSize: label.length == 1 ? 18 : 13,
                    color: down || selected ? tokens.surface0 : color,
                  ),
                ),
              )
            : Icon(
                icon,
                size: 22,
                color: down || selected ? tokens.surface0 : color,
                semanticLabel: label,
              ),
      ),
    );
  }
}

/// A knob of the phone layout.
class DeckKnob extends StatelessWidget {
  const DeckKnob({
    super.key,
    required this.label,
    required this.size,
    required this.onTurn,
    this.onStart,
    this.onEnd,
    this.onTap,
  });

  final String label;
  final double size;
  final void Function(int steps) onTurn;
  final VoidCallback? onStart, onEnd, onTap;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return Turned(
      onTurn: onTurn,
      onStart: onStart,
      onEnd: onEnd,
      onTap: onTap,
      builder: (context, active) => Container(
        width: size,
        height: size,
        alignment: Alignment.center,
        decoration: BoxDecoration(
          shape: BoxShape.circle,
          color: tokens.surface2,
          border: Border.all(color: active ? tokens.accent : tokens.borderStrong, width: 3),
        ),
        child: Text(
          label,
          maxLines: 1,
          softWrap: false,
          style: tokens.caption.copyWith(fontSize: size < 40 ? 9 : 12),
        ),
      ),
    );
  }
}
