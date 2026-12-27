// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:material_ui/material_ui.dart';

/// Context-free one-shot UI notifications emitted by Cubits/ViewModels.
sealed class UiEffect {
  const UiEffect(this.id);
  final int id;
}

final class ShowSnackBarEffect extends UiEffect {
  const ShowSnackBarEffect(
    super.id, {
    required this.message,
    this.duration = const Duration(seconds: 3),
    this.isError = false,
  });

  final String message;
  final Duration duration;
  final bool isError;
}

/// Emits one-shot UI side effects so ViewModels and BLoCs never store or pass
/// [BuildContext] across async gaps.
class UiEffectCubit extends Cubit<UiEffect?> {
  UiEffectCubit() : super(null);

  int _seq = 0;

  void showSnackBar(
    String message, {
    Duration duration = const Duration(seconds: 3),
    bool isError = false,
  }) {
    if (isClosed) return;
    emit(ShowSnackBarEffect(++_seq, message: message, duration: duration, isError: isError));
  }

  void showError(Object error, {String? prefix}) {
    if (isClosed) return;
    final clean = error.toString().replaceFirst('Exception: ', '');
    final text = prefix == null ? clean : '$prefix $clean';
    emit(
      ShowSnackBarEffect(
        ++_seq,
        message: text,
        duration: const Duration(seconds: 4),
        isError: true,
      ),
    );
  }
}

void _displaySnackBar(
  BuildContext context, {
  required String message,
  required Duration duration,
  required bool isError,
}) {
  final messenger = ScaffoldMessenger.maybeOf(context);
  if (messenger == null) return;
  final bottomMargin = MediaQuery.sizeOf(context).width < 600 ? 68.0 : 16.0;
  messenger
    ..hideCurrentSnackBar()
    ..showSnackBar(
      SnackBar(
        duration: duration,
        behavior: SnackBarBehavior.floating,
        margin: EdgeInsets.fromLTRB(12, 0, 12, bottomMargin),
        shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(10)),
        backgroundColor: isError ? Theme.of(context).colorScheme.error : null,
        content: Text(message),
      ),
    );
}

/// Shows a snack bar via [UiEffectCubit] if one is provided above [context],
/// falling back to [ScaffoldMessenger.maybeOf] otherwise.
void showStudioSnackBar(
  BuildContext context,
  String message, {
  Duration duration = const Duration(seconds: 3),
  bool isError = false,
}) {
  try {
    BlocProvider.of<UiEffectCubit>(context, listen: false).showSnackBar(
      message,
      duration: duration,
      isError: isError,
    );
    return;
  } catch (_) {
    // No UiEffectCubit in this widget subtree; fall back to ScaffoldMessenger.
  }
  _displaySnackBar(context, message: message, duration: duration, isError: isError);
}

/// Listens to [UiEffectCubit] at a mounted ScaffoldMessenger boundary.
class UiEffectListener extends StatelessWidget {
  const UiEffectListener({super.key, required this.child});
  final Widget child;

  @override
  Widget build(BuildContext context) => BlocListener<UiEffectCubit, UiEffect?>(
    listenWhen: (previous, current) => current != null && previous?.id != current.id,
    listener: (context, effect) {
      if (effect == null) return;
      switch (effect) {
        case ShowSnackBarEffect(:final message, :final duration, :final isError):
          _displaySnackBar(context, message: message, duration: duration, isError: isError);
      }
    },
    child: child,
  );
}
