// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:flutter/foundation.dart' show Brightness, debugPrint;
import 'package:flutter_bloc/flutter_bloc.dart';

import '../studio_theme.dart' show StudioThemeMode;

/// Immutable app appearance state.
class AppearanceState {
  const AppearanceState({required this.mode});
  final StudioThemeMode mode;

  /// The appearance to show while the system is in [system] brightness.
  bool darkFor(Brightness system) => switch (mode) {
    StudioThemeMode.system => system == Brightness.dark,
    StudioThemeMode.dark => true,
    StudioThemeMode.light => false,
  };
}

/// Manages the System, Dark or Light choice and serializes persistence writes cleanly.
class AppearanceCubit extends Cubit<AppearanceState> {
  AppearanceCubit({required StudioThemeMode initialMode, this.saveAppearance})
    : super(AppearanceState(mode: initialMode));

  final Future<void> Function(StudioThemeMode mode)? saveAppearance;
  Future<void> _pendingSave = Future<void>.value();

  void setMode(StudioThemeMode mode) {
    if (state.mode == mode || isClosed) return;
    emit(AppearanceState(mode: mode));
    final save = saveAppearance;
    if (save == null) return;
    _pendingSave = _pendingSave.then((_) => save(mode)).catchError((Object error) {
      debugPrint('Could not save the Studio appearance: $error');
    });
  }
}
