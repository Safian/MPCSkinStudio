// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:flutter/foundation.dart' show debugPrint;
import 'package:flutter_bloc/flutter_bloc.dart';

/// Immutable app appearance state.
class AppearanceState {
  const AppearanceState({required this.dark});
  final bool dark;
}

/// Manages light/dark appearance and serializes persistence writes cleanly.
class AppearanceCubit extends Cubit<AppearanceState> {
  AppearanceCubit({required bool initialDark, this.saveAppearance})
    : super(AppearanceState(dark: initialDark));

  final Future<void> Function(bool dark)? saveAppearance;
  Future<void> _pendingSave = Future<void>.value();

  void toggle() => setDark(!state.dark);

  void setDark(bool dark) {
    if (state.dark == dark || isClosed) return;
    emit(AppearanceState(dark: dark));
    final save = saveAppearance;
    if (save == null) return;
    _pendingSave = _pendingSave.then((_) => save(dark)).catchError((Object error) {
      debugPrint('Could not save the Studio appearance: $error');
    });
  }
}
