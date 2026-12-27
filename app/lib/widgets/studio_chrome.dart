// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:ui';

import 'package:material_ui/material_ui.dart';

/// Subtle dot-grid backdrop for the infinite studio canvas.
class StudioDotGrid extends StatelessWidget {
  const StudioDotGrid({
    super.key,
    required this.dark,
    this.child,
  });

  final bool dark;
  final Widget? child;

  @override
  Widget build(BuildContext context) {
    return ColoredBox(
      color: dark ? const Color(0xff0a0c10) : const Color(0xffeceff4),
      child: CustomPaint(
        painter: _DotGridPainter(dark: dark),
        child: child,
      ),
    );
  }
}

class _DotGridPainter extends CustomPainter {
  const _DotGridPainter({required this.dark});

  final bool dark;

  @override
  void paint(Canvas canvas, Size size) {
    const step = 18.0;
    final paint = Paint()
      ..color = dark
          ? Colors.white.withValues(alpha: 0.065)
          : Colors.black.withValues(alpha: 0.08)
      ..style = PaintingStyle.fill;

    for (double y = step / 2; y < size.height; y += step) {
      for (double x = step / 2; x < size.width; x += step) {
        canvas.drawCircle(Offset(x, y), 1.0, paint);
      }
    }
  }

  @override
  bool shouldRepaint(_DotGridPainter oldDelegate) => oldDelegate.dark != dark;
}

/// Procreate / Figma-inspired frosted dark-glass floating HUD capsule.
class StudioGlassCapsule extends StatelessWidget {
  const StudioGlassCapsule({
    super.key,
    required this.child,
    this.borderRadius = 14,
    this.padding = const EdgeInsets.symmetric(horizontal: 8, vertical: 4),
    this.dark = true,
  });

  final Widget child;
  final double borderRadius;
  final EdgeInsetsGeometry padding;
  final bool dark;

  @override
  Widget build(BuildContext context) {
    final radius = BorderRadius.circular(borderRadius);
    return DecoratedBox(
      decoration: BoxDecoration(
        borderRadius: radius,
        boxShadow: [
          BoxShadow(
            color: Colors.black.withValues(alpha: dark ? 0.45 : 0.14),
            blurRadius: 18,
            offset: const Offset(0, 6),
          ),
        ],
      ),
      child: ClipRRect(
        borderRadius: radius,
        child: BackdropFilter(
          filter: ImageFilter.blur(sigmaX: 16, sigmaY: 16),
          child: Container(
            padding: padding,
            decoration: BoxDecoration(
              color: dark
                  ? const Color(0xff161a22).withValues(alpha: 0.86)
                  : Colors.white.withValues(alpha: 0.90),
              borderRadius: radius,
              border: Border.all(
                color: dark
                    ? Colors.white.withValues(alpha: 0.10)
                    : Colors.black.withValues(alpha: 0.08),
              ),
            ),
            child: child,
          ),
        ),
      ),
    );
  }
}

/// Clean rounded sheet chrome with a subtle drag-pill handle, replacing stock
/// trapezoid tabs on mobile.
class StudioSheetChrome extends StatelessWidget {
  const StudioSheetChrome({
    super.key,
    required this.top,
    required this.child,
    this.handle,
  });

  final bool top;
  final Widget child;
  final Widget? handle;

  @override
  Widget build(BuildContext context) {
    final colours = Theme.of(context).colorScheme;
    final radius = top
        ? const BorderRadius.vertical(bottom: Radius.circular(18))
        : const BorderRadius.vertical(top: Radius.circular(18));

    final pill = Center(
      child: Container(
        width: 34,
        height: 3.5,
        margin: const EdgeInsets.symmetric(vertical: 6),
        decoration: BoxDecoration(
          color: colours.onSurfaceVariant.withValues(alpha: 0.42),
          borderRadius: BorderRadius.circular(999),
        ),
      ),
    );

    return DecoratedBox(
      decoration: BoxDecoration(
        color: colours.surface,
        borderRadius: radius,
        border: Border.all(color: colours.outlineVariant),
        boxShadow: [
          BoxShadow(
            color: Colors.black.withValues(alpha: 0.4),
            blurRadius: 24,
            offset: Offset(0, top ? 8 : -8),
          ),
        ],
      ),
      child: ClipRRect(
        borderRadius: radius,
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            if (top) ...[
              child,
              ?handle,
              pill,
            ] else ...[
              pill,
              ?handle,
              child,
            ],
          ],
        ),
      ),
    );
  }
}

/// Unified studio modal frame: full-screen sheet on phones (<600px) and
/// hairline-bordered dark/light studio dialog on tablets/desktops.
class StudioModal extends StatelessWidget {
  const StudioModal({
    super.key,
    required this.title,
    required this.child,
    this.titleIcon,
    this.headerTrailing,
    this.footer,
    this.width = 540,
    this.height,
    this.onClose,
    this.canClose = true,
  });

  final String title;
  final IconData? titleIcon;
  final Widget? headerTrailing;
  final Widget child;
  final Widget? footer;
  final double width;
  final double? height;
  final VoidCallback? onClose;
  final bool canClose;

  @override
  Widget build(BuildContext context) {
    final colours = Theme.of(context).colorScheme;
    final narrow = MediaQuery.sizeOf(context).width < 600;

    final body = Column(
      mainAxisSize: narrow || height != null ? MainAxisSize.max : MainAxisSize.min,
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 12, 8, 10),
          child: Row(
            children: [
              if (titleIcon != null) ...[
                Icon(titleIcon, size: 18, color: colours.primary),
                const SizedBox(width: 8),
              ],
              Expanded(
                child: Text(
                  title,
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  style: TextStyle(
                    fontSize: 15.5,
                    fontWeight: FontWeight.w700,
                    color: colours.onSurface,
                  ),
                ),
              ),
              if (headerTrailing != null) ...[
                const SizedBox(width: 8),
                headerTrailing!,
              ],
              IconButton(
                tooltip: 'Close',
                visualDensity: VisualDensity.compact,
                onPressed: canClose ? (onClose ?? () => Navigator.of(context).pop()) : null,
                icon: const Icon(Icons.close, size: 19),
              ),
            ],
          ),
        ),
        Divider(height: 1, color: colours.outlineVariant),
        if (narrow || height != null)
          Expanded(
            child: Padding(
              padding: const EdgeInsets.all(16),
              child: child,
            ),
          )
        else
          Flexible(
            child: Padding(
              padding: const EdgeInsets.all(16),
              child: child,
            ),
          ),
        if (footer != null) ...[
          Divider(height: 1, color: colours.outlineVariant),
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 10, 16, 12),
            child: footer!,
          ),
        ],
      ],
    );

    if (narrow) {
      return Dialog.fullscreen(
        backgroundColor: colours.surfaceContainerLow,
        child: SafeArea(child: body),
      );
    }

    return Dialog(
      backgroundColor: colours.surfaceContainer,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(12),
        side: BorderSide(color: colours.outlineVariant),
      ),
      clipBehavior: Clip.antiAlias,
      child: SizedBox(
        width: width,
        height: height,
        child: body,
      ),
    );
  }
}
