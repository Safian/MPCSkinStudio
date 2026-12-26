// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../document.dart';
import '../state/busy_cubit.dart';
import '../state/document_providers.dart';

class WorkspaceStatusBanner extends ConsumerWidget {
  const WorkspaceStatusBanner({
    super.key,
    required this.maxHeight,
    required this.onRetrySave,
  });

  final double maxHeight;
  final VoidCallback onRetrySave;

  @override
  Widget build(BuildContext context, WidgetRef ref) {
    final status = ref.watch(documentStatusProvider);
    final activeProject = ref.watch(documentActiveProjectProvider);
    final busy = ref.watch(documentBusyProvider);
    final doc = ref.read(documentProvider);

    final retry = activeProject != null && status.needsSave && !busy;
    final message = status.error ?? (retry ? 'Changes are not saved yet.' : status.notice);
    if (message == null) return const SizedBox.shrink();

    return Positioned(
      left: 8,
      right: 8,
      bottom: 8,
      child: Material(
        elevation: 6,
        color: status.error == null
            ? Theme.of(context).colorScheme.surface
            : Theme.of(context).colorScheme.errorContainer,
        borderRadius: BorderRadius.circular(12),
        child: Row(
          children: [
            const SizedBox(width: 16),
            Expanded(
              child: ConstrainedBox(
                constraints: BoxConstraints(maxHeight: maxHeight * .25),
                child: SingleChildScrollView(child: Text(message)),
              ),
            ),
            if (retry) TextButton(onPressed: onRetrySave, child: const Text('Retry save')),
            if (!retry || status.error != null)
              IconButton(
                tooltip: 'Dismiss',
                onPressed: status.error != null ? doc.clearError : doc.clearNotice,
                icon: const Icon(Icons.close, size: 21),
              ),
          ],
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
