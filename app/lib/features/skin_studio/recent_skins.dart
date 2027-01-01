// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async' show unawaited;

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../../core/parameter_catalogue.dart';
import '../../last_skin.dart';
import '../../project_thumbnail.dart';
import '../../projects.dart';
import '../../state/project_library_cubit.dart';
import '../../studio_theme.dart';
import '../../tool_bridge.dart';

String _title(Json record) {
  final name = record['name']?.toString().trim() ?? '';
  return name.isEmpty ? 'Untitled skin' : name;
}

/// The saved skins, the last edited one first and then the newest.
List<Json> _recent(List<Json> projects, LastSkin? last) => [
  ...projects.where((record) => record['id'] == last?.id),
  ...projects.where((record) => record['id'] != last?.id),
];

Future<void> _openSkin(
  BuildContext context,
  WidgetRef ref,
  Json record,
  VoidCallback onAllSkins,
) async {
  final library = context.read<ProjectLibraryCubit>();
  final opened = await openSkinRecord(context, ref, record);
  // The skin library page shows why a skin did not open.
  if (!opened && !library.isClosed && library.state.error != null) onAllSkins();
}

/// "Continue in Skin Studio": the last edited skin, one click from the editor.
class ContinueSkinCard extends ConsumerWidget {
  const ContinueSkinCard({super.key, required this.onAllSkins});

  final VoidCallback onAllSkins;

  String _details(BuildContext context, Json record, LastSkin? last) {
    final parts = [_title(record)];
    if (record['format'] == 'native' && record['parameterCatalogue'] != null) {
      try {
        parts.add(ParameterCatalogue.parse(record['parameterCatalogue']).name);
      } on BridgeException {
        // The skin library page reports unusable plugin settings.
      }
    }
    final edited = record['id'] == last?.id;
    final seconds = edited ? last!.opened : record['created'];
    if (seconds is int && seconds > 0 && seconds < 8640000000000) {
      final date = MaterialLocalizations.of(
        context,
      ).formatShortDate(DateTime.fromMillisecondsSinceEpoch(seconds * 1000));
      parts.add('${edited ? 'edited' : 'created'} $date');
    }
    return parts.join(' · ');
  }

  @override
  Widget build(BuildContext context, WidgetRef ref) {
    final tokens = context.studio;
    final phone = MediaQuery.sizeOf(context).width < 720;
    return BlocBuilder<ProjectLibraryCubit, ProjectLibraryState>(
      builder: (context, library) => ValueListenableBuilder<LastSkin?>(
        valueListenable: lastSkin,
        builder: (context, last, _) {
          if (!library.loaded) return const SizedBox.shrink();
          final record = _recent(library.projects, last).firstOrNull;
          final allSkins = OutlinedButton(onPressed: onAllSkins, child: const Text('All skins'));
          final open = record == null
              ? null
              : () => unawaited(_openSkin(context, ref, record, onAllSkins));
          return Card(
            margin: EdgeInsets.zero,
            child: Padding(
              padding: EdgeInsets.symmetric(horizontal: phone ? 14 : 18, vertical: phone ? 12 : 16),
              child: Row(
                children: [
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Text(
                          phone && record != null ? _title(record) : 'Continue in Skin Studio',
                          maxLines: 1,
                          overflow: TextOverflow.ellipsis,
                          style: tokens.heading,
                        ),
                        const SizedBox(height: 2),
                        Text(
                          record == null
                              ? 'No skins yet. Create or import one in Skin Studio.'
                              : phone
                              ? 'Continue the skin'
                              : _details(context, record, last),
                          maxLines: 2,
                          overflow: TextOverflow.ellipsis,
                          style: tokens.body.copyWith(color: tokens.textSecondary),
                        ),
                      ],
                    ),
                  ),
                  const SizedBox(width: 16),
                  if (!phone || record == null) allSkins,
                  if (open != null) ...[
                    const SizedBox(width: 10),
                    FilledButton(
                      onPressed: library.working ? null : open,
                      child: const Text('Open'),
                    ),
                  ],
                ],
              ),
            ),
          );
        },
      ),
    );
  }
}

/// Preview cards of the recent skins, for windows with room beside the devices.
class RecentSkinsColumn extends ConsumerWidget {
  const RecentSkinsColumn({super.key, required this.onAllSkins});

  final VoidCallback onAllSkins;

  @override
  Widget build(BuildContext context, WidgetRef ref) {
    final tokens = context.studio;
    return BlocBuilder<ProjectLibraryCubit, ProjectLibraryState>(
      builder: (context, library) => ValueListenableBuilder<LastSkin?>(
        valueListenable: lastSkin,
        builder: (context, last, _) => Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Row(
              children: [
                Expanded(child: Text('Recent skins', style: tokens.heading)),
                TextButton(onPressed: onAllSkins, child: const Text('All skins')),
              ],
            ),
            if (library.loaded && library.projects.isEmpty)
              Text('No skins yet.', style: tokens.caption),
            for (final record in _recent(library.projects, last).take(3)) ...[
              const SizedBox(height: 14),
              Card(
                margin: EdgeInsets.zero,
                clipBehavior: Clip.antiAlias,
                child: InkWell(
                  onTap: library.working
                      ? null
                      : () => unawaited(_openSkin(context, ref, record, onAllSkins)),
                  child: Padding(
                    padding: const EdgeInsets.all(10),
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        ClipRRect(
                          borderRadius: BorderRadius.circular(tokens.radiusSm),
                          child: AspectRatio(
                            aspectRatio: 1280 / 628,
                            child: ProjectThumbnail(
                              key: ValueKey("recent-${record['id']}"),
                              record: record,
                            ),
                          ),
                        ),
                        const SizedBox(height: 10),
                        Text(
                          _title(record),
                          maxLines: 1,
                          overflow: TextOverflow.ellipsis,
                          style: tokens.title.copyWith(fontSize: 14),
                        ),
                      ],
                    ),
                  ),
                ),
              ),
            ],
          ],
        ),
      ),
    );
  }
}
