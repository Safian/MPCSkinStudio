// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later


import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import '../studio_theme.dart';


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
    final tokens = context.studio;
    final narrow = MediaQuery.sizeOf(context).width < 600;

    final body = Column(
      mainAxisSize: narrow || height != null ? MainAxisSize.max : MainAxisSize.min,
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Padding(
          padding: EdgeInsets.fromLTRB(tokens.spaceLg, tokens.spaceMd, tokens.spaceSm, 10),
          child: Row(
            children: [
              if (titleIcon != null) ...[
                Icon(titleIcon, size: 18, color: tokens.accent),
                SizedBox(width: tokens.spaceSm),
              ],
              Expanded(
                child: Text(
                  title,
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  style: tokens.heading,
                ),
              ),
              if (headerTrailing != null) ...[
                SizedBox(width: tokens.spaceSm),
                headerTrailing!,
              ],
              IconButton(
                tooltip: 'Close',
                visualDensity: VisualDensity.compact,
                onPressed: canClose ? (onClose ?? () => Navigator.of(context).pop()) : null,
                icon: Icon(Icons.close, size: tokens.iconMd),
              ),
            ],
          ),
        ),
        Divider(height: 1, color: tokens.borderSubtle),
        if (narrow || height != null)
          Expanded(
            child: Padding(
              padding: EdgeInsets.all(tokens.spaceLg),
              child: child,
            ),
          )
        else
          Flexible(
            child: Padding(
              padding: EdgeInsets.all(tokens.spaceLg),
              child: child,
            ),
          ),
        if (footer != null) ...[
          Divider(height: 1, color: tokens.borderSubtle),
          Padding(
            padding: EdgeInsets.fromLTRB(tokens.spaceLg, 10, tokens.spaceLg, tokens.spaceMd),
            child: footer!,
          ),
        ],
      ],
    );

    if (narrow) {
      return AnnotatedRegion<SystemUiOverlayStyle>(
        value: tokens.dark ? SystemUiOverlayStyle.light : SystemUiOverlayStyle.dark,
        child: Dialog.fullscreen(
          backgroundColor: tokens.surface1,
          child: SafeArea(child: body),
        ),
      );
    }

    return Dialog(
      backgroundColor: tokens.surface3,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(tokens.radiusLg),
        side: BorderSide(color: tokens.borderSubtle),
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
