// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:material_ui/material_ui.dart';

/// Flutter allows one [PlatformMenuBar] in the whole app. Screens do not build their own: they
/// declare their menus with [ScreenMenus] and [AppMenuHost] shows them in that one bar.
final AppMenuRegistry appMenus = AppMenuRegistry();

class AppMenuRegistry extends ChangeNotifier {
  /// In order of appearance, so the last entry belongs to the screen opened most recently.
  final Map<Object, ({bool base, List<PlatformMenuItem> menus})> _entries = {};
  bool _scheduled = false;

  void put(Object owner, List<PlatformMenuItem> menus, {required bool base}) {
    _entries[owner] = (base: base, menus: menus);
    _changed();
  }

  void remove(Object owner) {
    if (_entries.remove(owner) != null) _changed();
  }

  /// The menus of the most recent screen, plus those of the base entry it does not replace, so
  /// navigation and settings stay reachable everywhere.
  List<PlatformMenuItem> get menus {
    final base = _entries.values.where((entry) => entry.base).lastOrNull?.menus;
    final screen = _entries.values.where((entry) => !entry.base).lastOrNull?.menus;
    if (screen == null) return base ?? const [];
    if (base == null) return screen;
    final own = <String, PlatformMenuItem>{
      for (final menu in screen) (menu as PlatformMenu).label: menu,
    };
    final result = [for (final menu in base) own.remove((menu as PlatformMenu).label) ?? menu];
    // The application menu comes from the base, which has Settings.
    if (base.isNotEmpty) result[0] = base.first;
    return [...result, ...own.values];
  }

  // Screens declare their menus while they build, when the host cannot be rebuilt.
  void _changed() {
    if (_scheduled) return;
    _scheduled = true;
    scheduleMicrotask(() {
      _scheduled = false;
      notifyListeners();
    });
  }
}

/// The single menu bar of the app. Place it above the navigator.
class AppMenuHost extends StatelessWidget {
  const AppMenuHost({super.key, required this.child});

  final Widget child;

  @override
  Widget build(BuildContext context) {
    if (defaultTargetPlatform != TargetPlatform.macOS || kIsWeb) return child;
    return ListenableBuilder(
      listenable: appMenus,
      child: child,
      builder: (context, child) => PlatformMenuBar(menus: appMenus.menus, child: child),
    );
  }
}

/// Declares the menus of a screen while it is in the tree.
class ScreenMenus extends StatefulWidget {
  const ScreenMenus({
    super.key,
    required this.menus,
    required this.child,
    this.base = false,
    this.active = true,
  });

  final List<PlatformMenuItem> menus;
  final Widget child;

  /// The application shell: its menus stay under those of any other screen.
  final bool base;

  /// False while the screen is mounted but not shown, such as a hidden tab.
  final bool active;

  @override
  State<ScreenMenus> createState() => _ScreenMenusState();
}

class _ScreenMenusState extends State<ScreenMenus> {
  void _declare() {
    // A screen that another route covers gives up its menus.
    final current = widget.base || (ModalRoute.of(context)?.isCurrent ?? true);
    if (widget.active && current) {
      appMenus.put(this, widget.menus, base: widget.base);
    } else {
      appMenus.remove(this);
    }
  }

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    _declare();
  }

  @override
  void didUpdateWidget(covariant ScreenMenus oldWidget) {
    super.didUpdateWidget(oldWidget);
    _declare();
  }

  @override
  void dispose() {
    appMenus.remove(this);
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => widget.child;
}
