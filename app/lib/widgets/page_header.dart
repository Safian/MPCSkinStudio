// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

import '../studio_theme.dart';

/// Title row of a workspace page: the page title, an optional count chip and the
/// page's actions. On phones it replaces the app bar.
class PageHeader extends StatelessWidget {
  const PageHeader({
    super.key,
    required this.title,
    this.chip,
    this.chipColor,
    this.actions = const [],
  });

  final String title;
  final String? chip;
  final Color? chipColor;
  final List<Widget> actions;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final size = MediaQuery.sizeOf(context);
    final narrow = size.width < 720;
    final short = size.height < 500;
    return Container(
      height: short ? 44 : 56,
      padding: EdgeInsets.only(left: narrow ? 16 : 20, right: narrow ? 8 : 20),
      decoration: narrow
          ? null
          : BoxDecoration(border: Border(bottom: BorderSide(color: tokens.borderSubtle))),
      child: LayoutBuilder(
        builder: (context, bounds) => Row(
          children: [
            Expanded(
              child: Row(
                children: [
                  Flexible(
                    child: Text(
                      title,
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                      style: tokens.heading.copyWith(fontSize: short ? 17 : 22),
                    ),
                  ),
                  if (chip != null) ...[
                    const SizedBox(width: 10),
                    Flexible(child: StatusChip(label: chip!, color: chipColor)),
                  ],
                ],
              ),
            ),
            // The actions shrink together on very narrow phones; the title keeps its room.
            ConstrainedBox(
              constraints: BoxConstraints(maxWidth: math.max(0, bounds.maxWidth - 88)),
              child: FittedBox(
                fit: BoxFit.scaleDown,
                child: Row(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    for (final action in actions) ...[SizedBox(width: narrow ? 2 : 8), action],
                  ],
                ),
              ),
            ),
          ],
        ),
      ),
    );
  }
}

/// Small rounded label for a count or a state.
class StatusChip extends StatelessWidget {
  const StatusChip({super.key, required this.label, this.color});

  final String label;
  final Color? color;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return Container(
      padding: const EdgeInsets.symmetric(horizontal: 9, vertical: 4),
      decoration: BoxDecoration(
        color: tokens.surface4,
        borderRadius: BorderRadius.circular(tokens.radiusPill),
      ),
      child: Text(
        label,
        maxLines: 1,
        overflow: TextOverflow.ellipsis,
        style: tokens.caption.copyWith(
          color: color ?? tokens.textSecondary,
          fontWeight: FontWeight.w600,
        ),
      ),
    );
  }
}
