// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../document.dart';
import '../state/busy_cubit.dart';
import '../state/document_providers.dart';
import '../studio_theme.dart';

class WorkspaceStatusBanner extends ConsumerWidget {
  const WorkspaceStatusBanner({
    super.key,
    required this.maxHeight,
    required this.onRetrySave,
    this.bottomOffset = 12,
  });

  final double maxHeight;
  final VoidCallback onRetrySave;
  final double bottomOffset;

  @override
  Widget build(BuildContext context, WidgetRef ref) {
    final status = ref.watch(documentStatusProvider);
    final activeProject = ref.watch(documentActiveProjectProvider);
    final busy = ref.watch(documentBusyProvider);
    final doc = ref.read(documentProvider);
    final tokens = context.studio;

    final retry = activeProject != null && status.needsSave && !busy;
    final message = status.error ?? (retry ? 'Changes are not saved yet.' : status.notice);
    if (message == null) return const SizedBox.shrink();

    final isError = status.error != null;
    return Positioned(
      left: 10,
      right: 10,
      bottom: bottomOffset,
      child: Material(
        elevation: 8,
        color: isError ? tokens.danger.withValues(alpha: 0.16) : tokens.surface3,
        shape: RoundedRectangleBorder(
          borderRadius: BorderRadius.circular(tokens.radiusMd),
          side: BorderSide(
            color: isError ? tokens.danger.withValues(alpha: 0.45) : tokens.borderSubtle,
          ),
        ),
        child: Padding(
          padding: const EdgeInsets.symmetric(vertical: 4),
          child: Row(
            children: [
              const SizedBox(width: 14),
              Expanded(
                child: ConstrainedBox(
                  constraints: BoxConstraints(maxHeight: maxHeight * .25),
                  child: SingleChildScrollView(
                    child: Text(
                      message,
                      style: tokens.body.copyWith(
                        color: isError ? tokens.danger : tokens.textPrimary,
                      ),
                    ),
                  ),
                ),
              ),
              if (retry) TextButton(onPressed: onRetrySave, child: const Text('Retry save')),
              if (!retry || isError)
                IconButton(
                  tooltip: 'Dismiss',
                  onPressed: isError ? doc.clearError : doc.clearNotice,
                  icon: Icon(Icons.close, size: 19, color: tokens.textSecondary),
                ),
            ],
          ),
        ),
      ),
    );
  }
}

class WorkspaceBusyBar extends ConsumerWidget {
  const WorkspaceBusyBar({super.key});

  @override
  Widget build(BuildContext context, WidgetRef ref) {
    final busy = ref.watch(documentBusyProvider);
    if (!busy) return const SizedBox.shrink();
    return BlocSelector<BusyCubit, BusyState, bool>(
      selector: (state) => state.isBusy,
      builder: (context, overlayBusy) {
        if (overlayBusy) return const SizedBox.shrink();
        return const Positioned(
          left: 0,
          right: 0,
          top: 0,
          child: LinearProgressIndicator(minHeight: 2),
        );
      },
    );
  }
}
