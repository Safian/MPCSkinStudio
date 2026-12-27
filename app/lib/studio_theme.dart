// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:material_ui/material_ui.dart';

const studioBlue = Color(0xff4c82fb);

/// Smooth studio scroll behavior with thin auto-hiding overlay scrollbars.
class StudioScrollBehavior extends MaterialScrollBehavior {
  const StudioScrollBehavior();

  @override
  Widget buildScrollbar(BuildContext context, Widget child, ScrollableDetails details) {
    switch (axisDirectionToAxis(details.direction)) {
      case Axis.horizontal:
        return child;
      case Axis.vertical:
        return Scrollbar(
          controller: details.controller,
          thickness: 5,
          radius: const Radius.circular(999),
          child: child,
        );
    }
  }
}

ThemeData studioTheme(Brightness brightness) {
  final dark = brightness == Brightness.dark;
  final colours = ColorScheme.fromSeed(seedColor: studioBlue, brightness: brightness).copyWith(
    primary: dark ? const Color(0xff4c82fb) : const Color(0xff2b62d9),
    onPrimary: Colors.white,
    primaryContainer: dark ? const Color(0xff1e2e4d) : const Color(0xffe4edff),
    onPrimaryContainer: dark ? const Color(0xffcfe0ff) : const Color(0xff15326b),
    surface: dark ? const Color(0xff181b21) : const Color(0xfffafbfd),
    surfaceContainerLowest: dark ? const Color(0xff0e1014) : const Color(0xffffffff),
    surfaceContainerLow: dark ? const Color(0xff13161b) : const Color(0xfff3f5f8),
    surfaceContainer: dark ? const Color(0xff1e222a) : const Color(0xffeceff4),
    surfaceContainerHigh: dark ? const Color(0xff252a34) : const Color(0xffe3e7ee),
    surfaceContainerHighest: dark ? const Color(0xff2e3440) : const Color(0xffd8dde6),
    onSurface: dark ? const Color(0xfff1f3f7) : const Color(0xff161920),
    onSurfaceVariant: dark ? const Color(0xff949cad) : const Color(0xff5b6373),
    outline: dark ? const Color(0xff4b5364) : const Color(0xff8a93a5),
    outlineVariant: dark ? const Color(0xff2a2f3a) : const Color(0xffdce0e8),
  );
  final controlShape = RoundedRectangleBorder(borderRadius: BorderRadius.circular(7));
  final borderSide = BorderSide(color: colours.outlineVariant);

  return ThemeData(
    useMaterial3: true,
    colorScheme: colours,
    dividerColor: colours.outlineVariant,
    scaffoldBackgroundColor: colours.surfaceContainerLow,
    appBarTheme: AppBarTheme(
      elevation: 0,
      scrolledUnderElevation: 0,
      toolbarHeight: 50,
      backgroundColor: colours.surface,
      foregroundColor: colours.onSurface,
      surfaceTintColor: Colors.transparent,
      shape: Border(bottom: borderSide),
    ),
    scrollbarTheme: ScrollbarThemeData(
      thickness: const WidgetStatePropertyAll(5),
      radius: const Radius.circular(999),
      thumbVisibility: const WidgetStatePropertyAll(false),
      trackVisibility: const WidgetStatePropertyAll(false),
      thumbColor: WidgetStatePropertyAll(
        dark ? Colors.white.withValues(alpha: 0.22) : Colors.black.withValues(alpha: 0.20),
      ),
    ),
    filledButtonTheme: FilledButtonThemeData(
      style: FilledButton.styleFrom(
        shape: controlShape,
        elevation: 0,
        padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 10),
        textStyle: const TextStyle(fontSize: 13, fontWeight: FontWeight.w500),
      ),
    ),
    outlinedButtonTheme: OutlinedButtonThemeData(
      style: OutlinedButton.styleFrom(
        shape: controlShape,
        side: borderSide,
        padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 10),
        textStyle: const TextStyle(fontSize: 13, fontWeight: FontWeight.w500),
      ),
    ),
    textButtonTheme: TextButtonThemeData(
      style: TextButton.styleFrom(
        shape: controlShape,
        padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 8),
        textStyle: const TextStyle(fontSize: 13, fontWeight: FontWeight.w500),
      ),
    ),
    iconButtonTheme: IconButtonThemeData(
      style: IconButton.styleFrom(shape: controlShape),
    ),
    inputDecorationTheme: InputDecorationTheme(
      filled: true,
      fillColor: colours.surfaceContainerLowest,
      isDense: true,
      contentPadding: const EdgeInsets.symmetric(horizontal: 10, vertical: 9),
      border: OutlineInputBorder(borderRadius: BorderRadius.circular(7), borderSide: borderSide),
      enabledBorder: OutlineInputBorder(
        borderRadius: BorderRadius.circular(7),
        borderSide: borderSide,
      ),
      focusedBorder: OutlineInputBorder(
        borderRadius: BorderRadius.circular(7),
        borderSide: BorderSide(color: colours.primary, width: 1.5),
      ),
    ),
    popupMenuTheme: PopupMenuThemeData(
      color: colours.surfaceContainerHigh,
      surfaceTintColor: Colors.transparent,
      elevation: 6,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(9),
        side: borderSide,
      ),
      textStyle: TextStyle(color: colours.onSurface, fontSize: 13),
    ),
    dialogTheme: DialogThemeData(
      backgroundColor: colours.surfaceContainer,
      surfaceTintColor: Colors.transparent,
      elevation: 10,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(12),
        side: borderSide,
      ),
    ),
    tooltipTheme: TooltipThemeData(
      padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 5),
      decoration: BoxDecoration(
        color: dark ? const Color(0xff2b303b) : const Color(0xff1e222a),
        borderRadius: BorderRadius.circular(6),
        border: Border.all(color: Colors.white.withValues(alpha: 0.1)),
      ),
      textStyle: const TextStyle(
        color: Colors.white,
        fontSize: 11.5,
        fontWeight: FontWeight.w500,
      ),
    ),
    dividerTheme: DividerThemeData(color: colours.outlineVariant, thickness: 1, space: 1),
    cardTheme: CardThemeData(
      elevation: 0,
      color: colours.surfaceContainer,
      surfaceTintColor: Colors.transparent,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(10),
        side: borderSide,
      ),
    ),
  );
}

class StudioAppearance extends InheritedWidget {
  const StudioAppearance({
    super.key,
    required this.dark,
    required this.onToggle,
    required super.child,
  });
  final bool dark;
  final VoidCallback onToggle;

  static StudioAppearance? of(BuildContext context) =>
      context.dependOnInheritedWidgetOfExactType<StudioAppearance>();

  @override
  bool updateShouldNotify(StudioAppearance oldWidget) => oldWidget.dark != dark;
}

/// Shared entry point on the project screen and in the editor toolbar.
class StudioThemeButton extends StatelessWidget {
  const StudioThemeButton({super.key});

  @override
  Widget build(BuildContext context) {
    final appearance = StudioAppearance.of(context);
    if (appearance == null) return const SizedBox.shrink();
    return IconButton(
      tooltip: appearance.dark ? 'Switch to light appearance' : 'Switch to dark appearance',
      onPressed: appearance.onToggle,
      icon: Icon(appearance.dark ? Icons.light_mode_outlined : Icons.dark_mode_outlined),
    );
  }
}
