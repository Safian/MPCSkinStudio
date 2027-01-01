// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:material_ui/material_ui.dart';

/// Monospace family for addresses and values. `monospace` alone is not a font on
/// Apple platforms, so name the system faces first.
const studioMonoFamily = 'Menlo';
const studioMonoFallback = ['Consolas', 'Roboto Mono', 'DejaVu Sans Mono', 'monospace'];

/// Centralized design tokens (palette, spacing, radii, sizes, typography) for
/// both dark and light studio appearances. Access via `context.studio`.
@immutable
class StudioTokens extends ThemeExtension<StudioTokens> {
  const StudioTokens({
    required this.dark,
    required this.canvasBg,
    required this.canvasDot,
    required this.glassSurface,
    required this.glassBorder,
    required this.surface0,
    required this.surface1,
    required this.surface2,
    required this.surface3,
    required this.surface4,
    required this.borderSubtle,
    required this.borderStrong,
    required this.sidebar,
    required this.accent,
    required this.accentSoft,
    required this.onAccent,
    required this.textPrimary,
    required this.textSecondary,
    required this.textMuted,
    required this.danger,
    required this.warning,
    required this.success,
    required this.heading,
    required this.title,
    required this.sectionHeader,
    required this.body,
    required this.bodyStrong,
    required this.caption,
    required this.mono,
  });

  final bool dark;
  final Color canvasBg;
  final Color canvasDot;
  final Color glassSurface;
  final Color glassBorder;
  final Color surface0;
  final Color surface1;
  final Color surface2;
  final Color surface3;
  final Color surface4;
  final Color borderSubtle;
  final Color borderStrong;
  final Color sidebar;
  final Color accent;
  final Color accentSoft;
  final Color onAccent;
  final Color textPrimary;
  final Color textSecondary;
  final Color textMuted;
  final Color danger;
  final Color warning;
  final Color success;

  // Spacing scale
  final double spaceXs = 4;
  final double spaceSm = 8;
  final double spaceMd = 12;
  final double spaceLg = 16;
  final double spaceXl = 24;

  // Radius scale
  final double radiusSm = 8;
  final double radiusMd = 10;
  final double radiusLg = 14;
  final double radiusSheet = 18;
  final double radiusPill = 999;

  // Component sizes
  final double toolbarHeightDesktop = 46;
  final double toolbarHeightMobile = 44;
  final double controlHeightDesktop = 30;
  final double controlHeightMobile = 40;
  final double iconSm = 16;
  final double iconMd = 19;

  // Typography
  final TextStyle heading;
  final TextStyle title;
  final TextStyle sectionHeader;
  final TextStyle body;
  final TextStyle bodyStrong;
  final TextStyle caption;
  final TextStyle mono;

  static const darkTokens = StudioTokens(
    dark: true,
    canvasBg: Color(0xff0a0b0d),
    canvasDot: Color(0x11ffffff),
    glassSurface: Color(0xdb1b1e23),
    glassBorder: Color(0x1affffff),
    surface0: Color(0xff101114),
    surface1: Color(0xff101114),
    surface2: Color(0xff1b1e23),
    surface3: Color(0xff1f2228),
    surface4: Color(0xff23272e),
    borderSubtle: Color(0xff2d323b),
    borderStrong: Color(0xff4a515e),
    sidebar: Color(0xff16181c),
    accent: Color(0xffff8a3d),
    accentSoft: Color(0xff3a2616),
    onAccent: Color(0xff1a0d03),
    textPrimary: Color(0xfff3f4f6),
    textSecondary: Color(0xffa8afbc),
    textMuted: Color(0xff8a92a1),
    danger: Color(0xffff8077),
    warning: Color(0xffffd27a),
    success: Color(0xff4fd69c),
    heading: TextStyle(
      fontSize: 16,
      fontWeight: FontWeight.w700,
      letterSpacing: -0.2,
      color: Color(0xfff3f4f6),
    ),
    title: TextStyle(
      fontSize: 15,
      fontWeight: FontWeight.w700,
      letterSpacing: -0.15,
      color: Color(0xfff3f4f6),
    ),
    sectionHeader: TextStyle(
      fontSize: 10.5,
      fontWeight: FontWeight.w700,
      letterSpacing: 0.85,
      color: Color(0xff8a92a1),
    ),
    body: TextStyle(fontSize: 13, fontWeight: FontWeight.w400, color: Color(0xfff3f4f6)),
    bodyStrong: TextStyle(fontSize: 13.5, fontWeight: FontWeight.w600, color: Color(0xfff3f4f6)),
    caption: TextStyle(fontSize: 11.5, fontWeight: FontWeight.w400, color: Color(0xffa8afbc)),
    mono: TextStyle(
      fontFamily: studioMonoFamily,
      fontFamilyFallback: studioMonoFallback,
      fontSize: 11.5,
      height: 1.35,
      color: Color(0xfff3f4f6),
    ),
  );

  static const lightTokens = StudioTokens(
    dark: false,
    canvasBg: Color(0xffe9e7e3),
    canvasDot: Color(0x14000000),
    glassSurface: Color(0xe6ffffff),
    glassBorder: Color(0x14000000),
    surface0: Color(0xfff4f3f1),
    surface1: Color(0xfff4f3f1),
    surface2: Color(0xffffffff),
    surface3: Color(0xfff8f7f5),
    surface4: Color(0xfff1efec),
    borderSubtle: Color(0xffdcd8d2),
    borderStrong: Color(0xff8f8a82),
    sidebar: Color(0xffeceae6),
    accent: Color(0xffb4500c),
    accentSoft: Color(0xfffbe6d6),
    onAccent: Color(0xffffffff),
    textPrimary: Color(0xff17181b),
    textSecondary: Color(0xff4c515c),
    textMuted: Color(0xff646a76),
    danger: Color(0xffb3271d),
    warning: Color(0xff855800),
    success: Color(0xff0f7a4f),
    heading: TextStyle(
      fontSize: 16,
      fontWeight: FontWeight.w700,
      letterSpacing: -0.2,
      color: Color(0xff17181b),
    ),
    title: TextStyle(
      fontSize: 15,
      fontWeight: FontWeight.w700,
      letterSpacing: -0.15,
      color: Color(0xff17181b),
    ),
    sectionHeader: TextStyle(
      fontSize: 10.5,
      fontWeight: FontWeight.w700,
      letterSpacing: 0.85,
      color: Color(0xff646a76),
    ),
    body: TextStyle(fontSize: 13, fontWeight: FontWeight.w400, color: Color(0xff17181b)),
    bodyStrong: TextStyle(fontSize: 13.5, fontWeight: FontWeight.w600, color: Color(0xff17181b)),
    caption: TextStyle(fontSize: 11.5, fontWeight: FontWeight.w400, color: Color(0xff4c515c)),
    mono: TextStyle(
      fontFamily: studioMonoFamily,
      fontFamilyFallback: studioMonoFallback,
      fontSize: 11.5,
      height: 1.35,
      color: Color(0xff17181b),
    ),
  );

  @override
  StudioTokens copyWith({
    bool? dark,
    Color? canvasBg,
    Color? canvasDot,
    Color? glassSurface,
    Color? glassBorder,
    Color? surface0,
    Color? surface1,
    Color? surface2,
    Color? surface3,
    Color? surface4,
    Color? borderSubtle,
    Color? borderStrong,
    Color? sidebar,
    Color? accent,
    Color? accentSoft,
    Color? onAccent,
    Color? textPrimary,
    Color? textSecondary,
    Color? textMuted,
    Color? danger,
    Color? warning,
    Color? success,
    TextStyle? heading,
    TextStyle? title,
    TextStyle? sectionHeader,
    TextStyle? body,
    TextStyle? bodyStrong,
    TextStyle? caption,
    TextStyle? mono,
  }) => StudioTokens(
    dark: dark ?? this.dark,
    canvasBg: canvasBg ?? this.canvasBg,
    canvasDot: canvasDot ?? this.canvasDot,
    glassSurface: glassSurface ?? this.glassSurface,
    glassBorder: glassBorder ?? this.glassBorder,
    surface0: surface0 ?? this.surface0,
    surface1: surface1 ?? this.surface1,
    surface2: surface2 ?? this.surface2,
    surface3: surface3 ?? this.surface3,
    surface4: surface4 ?? this.surface4,
    borderSubtle: borderSubtle ?? this.borderSubtle,
    borderStrong: borderStrong ?? this.borderStrong,
    sidebar: sidebar ?? this.sidebar,
    accent: accent ?? this.accent,
    accentSoft: accentSoft ?? this.accentSoft,
    onAccent: onAccent ?? this.onAccent,
    textPrimary: textPrimary ?? this.textPrimary,
    textSecondary: textSecondary ?? this.textSecondary,
    textMuted: textMuted ?? this.textMuted,
    danger: danger ?? this.danger,
    warning: warning ?? this.warning,
    success: success ?? this.success,
    heading: heading ?? this.heading,
    title: title ?? this.title,
    sectionHeader: sectionHeader ?? this.sectionHeader,
    body: body ?? this.body,
    bodyStrong: bodyStrong ?? this.bodyStrong,
    caption: caption ?? this.caption,
    mono: mono ?? this.mono,
  );

  @override
  StudioTokens lerp(covariant ThemeExtension<StudioTokens>? other, double t) {
    if (other is! StudioTokens) return this;
    return t < 0.5 ? this : other;
  }
}

extension StudioThemeContext on BuildContext {
  StudioTokens get studio => Theme.of(this).extension<StudioTokens>() ?? StudioTokens.darkTokens;
}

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
  final tokens = dark ? StudioTokens.darkTokens : StudioTokens.lightTokens;
  final colours = ColorScheme.fromSeed(seedColor: tokens.accent, brightness: brightness).copyWith(
    primary: tokens.accent,
    onPrimary: tokens.onAccent,
    primaryContainer: tokens.accentSoft,
    onPrimaryContainer: tokens.textPrimary,
    secondaryContainer: tokens.accentSoft,
    onSecondaryContainer: tokens.textPrimary,
    surface: tokens.surface2,
    surfaceContainerLowest: tokens.surface0,
    surfaceContainerLow: tokens.surface1,
    surfaceContainer: tokens.surface3,
    surfaceContainerHigh: tokens.surface4,
    surfaceContainerHighest: dark ? const Color(0xff2d323b) : const Color(0xffe6e3de),
    onSurface: tokens.textPrimary,
    onSurfaceVariant: tokens.textSecondary,
    outline: tokens.borderStrong,
    outlineVariant: tokens.borderSubtle,
    error: tokens.danger,
    onError: dark ? tokens.onAccent : Colors.white,
  );
  final controlShape = RoundedRectangleBorder(borderRadius: BorderRadius.circular(tokens.radiusSm));
  final borderSide = BorderSide(color: tokens.borderSubtle);

  return ThemeData(
    useMaterial3: true,
    colorScheme: colours,
    extensions: [tokens],
    dividerColor: tokens.borderSubtle,
    scaffoldBackgroundColor: tokens.surface1,
    appBarTheme: AppBarTheme(
      elevation: 0,
      scrolledUnderElevation: 0,
      toolbarHeight: 50,
      backgroundColor: tokens.surface1,
      foregroundColor: tokens.textPrimary,
      surfaceTintColor: Colors.transparent,
      titleTextStyle: tokens.heading,
    ),
    scrollbarTheme: ScrollbarThemeData(
      thickness: const WidgetStatePropertyAll(5),
      radius: Radius.circular(tokens.radiusPill),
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
        textStyle: const TextStyle(fontSize: 13, fontWeight: FontWeight.w600),
      ),
    ),
    outlinedButtonTheme: OutlinedButtonThemeData(
      style: OutlinedButton.styleFrom(
        shape: controlShape,
        side: borderSide,
        backgroundColor: tokens.surface4,
        foregroundColor: tokens.textPrimary,
        padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 10),
        textStyle: const TextStyle(fontSize: 13, fontWeight: FontWeight.w600),
      ),
    ),
    textButtonTheme: TextButtonThemeData(
      style: TextButton.styleFrom(
        shape: controlShape,
        padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 8),
        textStyle: const TextStyle(fontSize: 13, fontWeight: FontWeight.w500),
      ),
    ),
    iconButtonTheme: IconButtonThemeData(style: IconButton.styleFrom(shape: controlShape)),
    inputDecorationTheme: InputDecorationTheme(
      filled: true,
      fillColor: tokens.surface0,
      isDense: true,
      contentPadding: const EdgeInsets.symmetric(horizontal: 10, vertical: 9),
      border: OutlineInputBorder(
        borderRadius: BorderRadius.circular(tokens.radiusSm),
        borderSide: borderSide,
      ),
      enabledBorder: OutlineInputBorder(
        borderRadius: BorderRadius.circular(tokens.radiusSm),
        borderSide: borderSide,
      ),
      focusedBorder: OutlineInputBorder(
        borderRadius: BorderRadius.circular(tokens.radiusSm),
        borderSide: BorderSide(color: tokens.accent, width: 1.5),
      ),
    ),
    popupMenuTheme: PopupMenuThemeData(
      color: tokens.surface4,
      surfaceTintColor: Colors.transparent,
      elevation: 6,
      shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(9), side: borderSide),
      textStyle: tokens.body,
    ),
    dialogTheme: DialogThemeData(
      backgroundColor: tokens.surface3,
      surfaceTintColor: Colors.transparent,
      elevation: 10,
      titleTextStyle: tokens.heading,
      contentTextStyle: tokens.body,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(tokens.radiusLg),
        side: borderSide,
      ),
    ),
    bottomSheetTheme: BottomSheetThemeData(
      backgroundColor: tokens.surface2,
      surfaceTintColor: Colors.transparent,
      dragHandleColor: tokens.textMuted,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.vertical(top: Radius.circular(tokens.radiusSheet)),
        side: borderSide,
      ),
    ),
    listTileTheme: ListTileThemeData(
      dense: true,
      contentPadding: const EdgeInsets.symmetric(horizontal: 12, vertical: 2),
      titleTextStyle: tokens.bodyStrong,
      subtitleTextStyle: tokens.caption,
      iconColor: tokens.textSecondary,
      shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(tokens.radiusSm)),
    ),
    segmentedButtonTheme: SegmentedButtonThemeData(
      style: SegmentedButton.styleFrom(
        shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(tokens.radiusSm)),
        side: borderSide,
        selectedBackgroundColor: tokens.surface4,
        selectedForegroundColor: tokens.textPrimary,
        foregroundColor: tokens.textSecondary,
        textStyle: const TextStyle(fontSize: 12.5, fontWeight: FontWeight.w500),
      ),
    ),
    chipTheme: ChipThemeData(
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(tokens.radiusSm),
        side: borderSide,
      ),
      backgroundColor: tokens.surface2,
      selectedColor: colours.primaryContainer,
      labelStyle: tokens.caption.copyWith(color: tokens.textPrimary),
      side: borderSide,
    ),
    tooltipTheme: TooltipThemeData(
      padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 5),
      decoration: BoxDecoration(
        color: dark ? const Color(0xff2b303b) : const Color(0xff1e222a),
        borderRadius: BorderRadius.circular(6),
        border: Border.all(color: Colors.white.withValues(alpha: 0.1)),
      ),
      textStyle: const TextStyle(color: Colors.white, fontSize: 11.5, fontWeight: FontWeight.w500),
    ),
    dividerTheme: DividerThemeData(color: tokens.borderSubtle, thickness: 1, space: 1),
    cardTheme: CardThemeData(
      elevation: 0,
      color: tokens.surface2,
      surfaceTintColor: Colors.transparent,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(tokens.radiusLg),
        side: borderSide,
      ),
    ),
    navigationBarTheme: NavigationBarThemeData(
      backgroundColor: tokens.sidebar,
      surfaceTintColor: Colors.transparent,
      indicatorColor: tokens.accentSoft,
      iconTheme: WidgetStateProperty.resolveWith(
        (states) => IconThemeData(
          size: 22,
          color: states.contains(WidgetState.selected) ? tokens.accent : tokens.textSecondary,
        ),
      ),
      labelTextStyle: WidgetStateProperty.resolveWith(
        (states) => TextStyle(
          fontSize: 11.5,
          fontWeight: FontWeight.w600,
          color: states.contains(WidgetState.selected) ? tokens.accent : tokens.textSecondary,
        ),
      ),
    ),
  );
}

/// The appearance the user chose; [system] follows the operating system.
enum StudioThemeMode { system, dark, light }

class StudioAppearance extends InheritedWidget {
  const StudioAppearance({
    super.key,
    required this.dark,
    required this.mode,
    required this.onMode,
    required super.child,
  });

  /// What is shown now.
  final bool dark;
  final StudioThemeMode mode;
  final ValueChanged<StudioThemeMode> onMode;

  /// Switches to the other appearance than the one shown.
  void onToggle() => onMode(dark ? StudioThemeMode.light : StudioThemeMode.dark);

  static StudioAppearance? of(BuildContext context) =>
      context.dependOnInheritedWidgetOfExactType<StudioAppearance>();

  @override
  bool updateShouldNotify(StudioAppearance oldWidget) =>
      oldWidget.dark != dark || oldWidget.mode != mode;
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
