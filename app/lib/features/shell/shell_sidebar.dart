// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter/foundation.dart';
import 'package:material_ui/material_ui.dart';

import '../../studio_theme.dart';

/// Top-level destinations of the shell, in navigation order.
enum ShellTab {
  devices('Devices', Icons.speaker_group_outlined, Icons.speaker_group),
  files('Files', Icons.folder_outlined, Icons.folder),
  samples('Samples', Icons.graphic_eq, Icons.graphic_eq),
  screen('Screen', Icons.touch_app_outlined, Icons.touch_app),
  skins('Skins', Icons.palette_outlined, Icons.palette);

  const ShellTab(this.title, this.icon, this.selectedIcon);

  final String title;
  final IconData icon;
  final IconData selectedIcon;
}

/// The desktop sidebar: MPC switcher, the destinations in two groups and the
/// assistant button.
class ShellSidebar extends StatelessWidget {
  const ShellSidebar({
    super.key,
    required this.width,
    required this.selected,
    required this.onSelect,
    required this.onAssistant,
    this.onDictate,
    this.switcher,
    this.utilities = const [],
  });

  final double width;
  final ShellTab selected;
  final ValueChanged<ShellTab> onSelect;
  final VoidCallback onAssistant;
  final VoidCallback? onDictate;
  final Widget? switcher;

  /// Icon buttons for platforms without an application menu.
  final List<Widget> utilities;

  static String get assistantShortcut =>
      defaultTargetPlatform == TargetPlatform.macOS || defaultTargetPlatform == TargetPlatform.iOS
      ? '⌘K'
      : 'Ctrl+K';

  Widget _group(StudioTokens tokens, String label) => Padding(
    padding: const EdgeInsets.fromLTRB(8, 14, 8, 6),
    child: Text(label, style: tokens.sectionHeader.copyWith(color: tokens.textMuted)),
  );

  Widget _item(StudioTokens tokens, ShellTab tab) {
    final active = tab == selected;
    return Padding(
      padding: const EdgeInsets.only(bottom: 4),
      child: Semantics(
        button: true,
        selected: active,
        child: Material(
          color: active ? tokens.accentSoft : Colors.transparent,
          borderRadius: BorderRadius.circular(tokens.radiusSm),
          clipBehavior: Clip.antiAlias,
          child: InkWell(
            onTap: () => onSelect(tab),
            child: Container(
              height: 34,
              alignment: Alignment.centerLeft,
              padding: const EdgeInsets.symmetric(horizontal: 10),
              child: Text(
                tab.title,
                style: tokens.bodyStrong.copyWith(
                  color: active ? tokens.textPrimary : tokens.textSecondary,
                ),
              ),
            ),
          ),
        ),
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return Container(
      width: width,
      decoration: BoxDecoration(
        color: tokens.sidebar,
        border: Border(right: BorderSide(color: tokens.borderSubtle)),
      ),
      // Scrolls in short windows, such as a phone held sideways.
      child: LayoutBuilder(
        builder: (context, bounds) => SingleChildScrollView(
          child: ConstrainedBox(
            constraints: BoxConstraints(minHeight: bounds.maxHeight),
            child: IntrinsicHeight(
              child: Padding(
                padding: const EdgeInsets.fromLTRB(12, 14, 12, 14),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    ?switcher,
                    _group(tokens, 'THIS MPC'),
                    for (final tab in ShellTab.values)
                      if (tab != ShellTab.skins) _item(tokens, tab),
                    const SizedBox(height: 10),
                    Divider(height: 1, indent: 8, endIndent: 8, color: tokens.borderSubtle),
                    _group(tokens, 'SKIN STUDIO'),
                    _item(tokens, ShellTab.skins),
                    const Spacer(),
                    const SizedBox(height: 12),
                    if (utilities.isNotEmpty)
                      Wrap(alignment: WrapAlignment.center, children: utilities),
                    Row(
                      children: [
                        Expanded(
                          child: OutlinedButton(
                            onPressed: onAssistant,
                            style: OutlinedButton.styleFrom(
                              backgroundColor: Colors.transparent,
                              padding: const EdgeInsets.symmetric(horizontal: 12),
                              minimumSize: const Size(0, 34),
                            ),
                            child: Row(
                              children: [
                                const Expanded(
                                  child: Text('Assistant', overflow: TextOverflow.ellipsis),
                                ),
                                Text(
                                  assistantShortcut,
                                  style: tokens.mono.copyWith(color: tokens.textMuted),
                                ),
                              ],
                            ),
                          ),
                        ),
                        if (onDictate != null)
                          IconButton(
                            tooltip: 'Voice command',
                            onPressed: onDictate,
                            icon: const Icon(Icons.mic_none, size: 20),
                          ),
                      ],
                    ),
                  ],
                ),
              ),
            ),
          ),
        ),
      ),
    );
  }
}
