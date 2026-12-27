// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:material_ui/material_ui.dart';

import 'display_names.dart';
import 'document.dart';
import 'studio_theme.dart';
import 'tool_bridge.dart';
import 'widgets/studio_chrome.dart';

Future<void> showComponentLibrary(
  BuildContext context,
  StudioDocument doc, {
  VoidCallback? onPicked,
  VoidCallback? onInspect,
}) async {
  final source = doc.source;
  if (source == null || doc.busy || doc.generic) return;
  try {
    final catalogue = await doc.bridge.call('definitionCatalogue', {'source': source}) as Map;
    if (!context.mounted || doc.source != source) return;
    final rows = (catalogue['definitions'] as List).cast<Json>();
    final revision = doc.inspection?['revision'];
    final projection = doc.projection;
    final variants = <String, Json>{};
    if (rows.isNotEmpty && projection?['editablePage'] == true && !doc.livePreview) {
      final factory = await doc.bridge.call('componentFactory', {'source': source}) as Json;
      if (!context.mounted || doc.source != source || !identical(projection, doc.projection)) {
        return;
      }
      if (catalogue['revision'] != revision || factory['revision'] != revision) {
        throw const BridgeException('The skin changed. Reopen it before inserting a component.');
      }
      for (final entry in (factory['variants'] as List).cast<Json>()) {
        final bounds = (entry['rect'] as List).cast<num>();
        final board = (projection!['rect'] as List).cast<num>();
        if (bounds[2] <= board[2] && bounds[3] <= board[3]) {
          variants.putIfAbsent(entry['type'] as String, () => entry);
        }
      }
    }
    if (!context.mounted) return;
    // Resolve a definition part to a visible instance on this screen.
    // Prefer the selected instance when several copies share a definition.
    final partsOnPage = <(String, int), String>{};
    final active = doc.selected?['topIndex'];
    if (!doc.livePreview) {
      for (final n in doc.nodes) {
        final owner = n['definitionOwner'], index = n['definitionIndex'];
        if (owner is! String ||
            index is! int ||
            n['definitionEditable'] != true ||
            doc.lockedLayers.contains(n['id']) ||
            doc.lockedLayers.contains('root/${n['topIndex']}')) {
          continue;
        }
        final key = (owner, index);
        if (!partsOnPage.containsKey(key) || n['topIndex'] == active) {
          partsOnPage[key] = n['id'] as String;
        }
      }
    }
    final selected = await showDialog<Json>(
      context: context,
      builder: (_) => _SharedComponents(rows: rows, variants: variants, partsOnPage: partsOnPage),
    );
    if (selected == null ||
        !context.mounted ||
        doc.busy ||
        doc.source != source ||
        !identical(projection, doc.projection) ||
        doc.inspection?['revision'] != revision) {
      return;
    }
    if (selected['editPart'] case final String id) {
      doc.selectNode(id);
      onInspect?.call();
      return;
    }
    final rect = (selected['rect'] as List).cast<num>();
    await doc.insertCatalogue({
      'template': {
        for (final key in ['tab', 'screen', 'index']) key: selected[key],
      },
      'size': [rect[2], rect[3]],
      'title': isInternalComponentId(selected['type']) ? 'Component' : selected['name'],
    });
    if (context.mounted && doc.error == null) onPicked?.call();
  } catch (e) {
    if (context.mounted && doc.source == source) doc.reportError(e);
  }
}

class _SharedComponents extends StatefulWidget {
  const _SharedComponents({required this.rows, required this.variants, required this.partsOnPage});
  final Map<(String, int), String> partsOnPage;
  final Map<String, Json> variants;
  final List<Json> rows;

  @override
  State<_SharedComponents> createState() => _SharedComponentsState();
}

class _SharedComponentsState extends State<_SharedComponents> {
  final search = TextEditingController();
  String query = '';

  @override
  void dispose() {
    search.dispose();
    super.dispose();
  }

  // Some skin variants differ only by a size suffix. Keep them distinct
  // even when a search narrows the list to a single variant.
  final labels = <String, String>{};
  final searchIndex = <String, String>{};

  @override
  void initState() {
    super.initState();
    final seen = <String, int>{};
    for (final row in widget.rows) {
      final key = row['name'] as String;
      final parts = (row['children'] as List).cast<Json>();
      final name = isInternalComponentId(key) && parts.isNotEmpty
          ? '${displayName(parts.first['name'])} group'
          : displayName(key);
      final variant = seen.update(name, (n) => n + 1, ifAbsent: () => 1);
      labels[key] = variant == 1 ? name : '$name · Variant $variant';
      searchIndex[key] = [
        key,
        labels[key],
        for (final part in parts) ...[
          part['name'],
          displayName(part['name']),
          part['type'],
          displayName(part['type']),
        ],
      ].join(' ').toLowerCase();
    }
  }

  Widget _part(String owner, int index, Json part) {
    final id = widget.partsOnPage[(owner, index)];
    return ListTile(
      dense: true,
      contentPadding: const EdgeInsets.only(left: 32, right: 16),
      title: Text(displayName(part['name'])),
      subtitle: Text(displayName(part['type'])),
      trailing: id == null
          ? null
          : const Tooltip(
              message: 'Edit shared part in Properties',
              child: Icon(Icons.edit_outlined, size: 18),
            ),
      onTap: id == null ? null : () => Navigator.pop(context, <String, dynamic>{'editPart': id}),
    );
  }

  Widget _component(Json row) {
    final parts = (row['children'] as List).cast<Json>();
    final label = Text(labels[row['name']]!);
    final variant = widget.variants[row['name']];
    final add = variant == null
        ? null
        : IconButton(
            tooltip: 'Insert with the same parameter assignments',
            icon: const Icon(Icons.add_circle_outline),
            onPressed: () => Navigator.pop(context, variant),
          );
    if (parts.isEmpty) return ListTile(title: label, leading: add);
    return ExpansionTile(
      key: ValueKey(row['name']),
      leading: add,
      title: label,
      children: [
        for (final (index, part) in parts.indexed) _part(row['name'] as String, index, part),
        const SizedBox(height: 8),
      ],
    );
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final terms = query.split(RegExp(r'\s+'));
    final rows = query.isEmpty
        ? widget.rows
        : widget.rows.where((row) => terms.every(searchIndex[row['name']]!.contains)).toList();
    return StudioModal(
      title: 'Shared components',
      titleIcon: Icons.widgets_outlined,
      width: 520,
      height: 560,
      footer: Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          TextButton(onPressed: () => Navigator.pop(context), child: const Text('Close')),
        ],
      ),
      child: Column(
        children: [
          TextField(
            controller: search,
            autofocus: true,
            decoration: InputDecoration(
              isDense: true,
              prefixIcon: const Icon(Icons.search, size: 18),
              hintText: 'Search components and parts',
              suffixIcon: search.text.isEmpty
                  ? null
                  : IconButton(
                      tooltip: 'Clear search',
                      icon: const Icon(Icons.clear, size: 16),
                      onPressed: () => setState(() {
                        search.clear();
                        query = '';
                      }),
                    ),
            ),
            onSubmitted: (value) {
              if (query.isEmpty || value.trim().toLowerCase() != query) return;
              final exact = rows.where((row) => labels[row['name']]!.toLowerCase() == query);
              final row = rows.length == 1 ? rows.single : exact.singleOrNull;
              final variant = row == null ? null : widget.variants[row['name']];
              if (variant != null) Navigator.pop(context, variant);
            },
            onChanged: (value) => setState(() => query = value.trim().toLowerCase()),
          ),
          SizedBox(height: tokens.spaceSm),
          Expanded(
            child: rows.isEmpty
                ? Center(
                    child: Text(
                      widget.rows.isEmpty
                          ? 'Select layers and choose Create component in Properties.'
                          : 'No matching components.',
                      style: tokens.caption,
                    ),
                  )
                : ListView.builder(
                    key: ValueKey(query),
                    itemCount: rows.length,
                    itemBuilder: (_, i) => _component(rows[i]),
                  ),
          ),
        ],
      ),
    );
  }
}
