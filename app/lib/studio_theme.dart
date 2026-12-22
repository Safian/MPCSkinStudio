// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:material_ui/material_ui.dart';

const studioBlue = Color(0xff305be2);

ThemeData studioTheme(Brightness brightness) {
  final dark = brightness == Brightness.dark;
  final colours = ColorScheme.fromSeed(seedColor: studioBlue, brightness: brightness).copyWith(
    primary: dark ? const Color(0xffa6c4ff) : const Color(0xff2759ae),
    onPrimary: dark ? const Color(0xff102546) : Colors.white,
    primaryContainer: dark ? const Color(0xff23354d) : const Color(0xffe1eafa),
    onPrimaryContainer: dark ? const Color(0xffdce8ff) : const Color(0xff173968),
    surface: dark ? const Color(0xff202225) : const Color(0xfffcfcfb),
    surfaceContainerLowest: dark ? const Color(0xff151618) : const Color(0xffffffff),
    surfaceContainerLow: dark ? const Color(0xff191b1d) : const Color(0xfff4f4f1),
    surfaceContainer: dark ? const Color(0xff27292c) : const Color(0xffefefec),
    surfaceContainerHigh: dark ? const Color(0xff2e3033) : const Color(0xffe8e8e4),
    surfaceContainerHighest: dark ? const Color(0xff35383c) : const Color(0xffe0e1dc),
    onSurface: dark ? const Color(0xffefefee) : const Color(0xff212224),
    onSurfaceVariant: dark ? const Color(0xffb5b8bc) : const Color(0xff595c61),
    outline: dark ? const Color(0xff81868c) : const Color(0xff74787c),
    outlineVariant: dark ? const Color(0xff3d4044) : const Color(0xffd8dad7),
  );
  final controlShape = RoundedRectangleBorder(borderRadius: BorderRadius.circular(7));
  return ThemeData(
    useMaterial3: true,
    colorScheme: colours,
    dividerColor: colours.outlineVariant,
    scaffoldBackgroundColor: colours.surfaceContainerLow,
    filledButtonTheme: FilledButtonThemeData(style: FilledButton.styleFrom(shape: controlShape)),
    outlinedButtonTheme: OutlinedButtonThemeData(
      style: OutlinedButton.styleFrom(shape: controlShape),
    ),
    textButtonTheme: TextButtonThemeData(style: TextButton.styleFrom(shape: controlShape)),
    dialogTheme: DialogThemeData(
      shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(14)),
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
