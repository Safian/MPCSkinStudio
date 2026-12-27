// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:material_ui/material_ui.dart';

import '../choice_lists.dart';
import '../display_names.dart';
import '../document.dart';
import '../tool_bridge.dart';

/// Interactive panel for viewing and editing a dropdown (`ComboBox`) item list,
/// picking from existing shared lists, creating a new list with a suggested name,
/// and warning when a shared list affects multiple UI elements.
class DropdownListPanel extends StatefulWidget {
  const DropdownListPanel({
    super.key,
    required this.doc,
    required this.node,
    this.onClose,
  });

  final StudioDocument doc;
  final Json node;
  final VoidCallback? onClose;

  @override
  State<DropdownListPanel> createState() => _DropdownListPanelState();
}

class _DropdownListPanelState extends State<DropdownListPanel> {
  final _newItemController = TextEditingController();
  bool _busy = false;

  @override
  void dispose() {
    _newItemController.dispose();
    super.dispose();
  }

  int? get _paramId => widget.node['previewParameter'] as int?;

  @override
  Widget build(BuildContext context) {
    final colours = Theme.of(context).colorScheme;
    final doc = widget.doc;
    final paramId = _paramId;
    final allLists = doc.choiceLists.allLists(doc);
    final activeList = doc.choiceLists.listForParameter(doc, paramId);
    final items = activeList?.items ??
        (paramId != null ? doc.parameterSettings(paramId).choices : const <String>[]);
    final usages = activeList == null
        ? const <({int paramId, String label})>[]
        : doc.choiceLists.usagesOfList(doc, activeList.id);

    return Material(
      elevation: 8,
      color: colours.surfaceContainerHigh,
      borderRadius: BorderRadius.circular(14),
      clipBehavior: Clip.antiAlias,
      child: ConstrainedBox(
        constraints: const BoxConstraints(maxWidth: 320, maxHeight: 380),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            // Header
            Container(
              color: colours.surfaceContainerHighest,
              padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 8),
              child: Row(
                children: [
                  Icon(Icons.list_alt, size: 18, color: colours.primary),
                  const SizedBox(width: 8),
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Text(
                          activeList?.name ?? displayName(widget.node['name']),
                          maxLines: 1,
                          overflow: TextOverflow.ellipsis,
                          style: const TextStyle(fontWeight: FontWeight.w600, fontSize: 13),
                        ),
                        if (usages.length > 1)
                          Text(
                            'Megosztva: ${usages.length} UI elem használja',
                            style: TextStyle(fontSize: 11, color: colours.primary),
                          ),
                      ],
                    ),
                  ),
                  IconButton(
                    tooltip: 'Bezárás',
                    visualDensity: VisualDensity.compact,
                    onPressed: widget.onClose ?? () => doc.setShowListPanel(false),
                    icon: const Icon(Icons.close, size: 18),
                  ),
                ],
              ),
            ),

            if (paramId == null)
              const Padding(
                padding: EdgeInsets.all(14),
                child: Text(
                  'Ehhez a dropdown elemhez még nincs paraméter rendelve.',
                  style: TextStyle(fontSize: 12),
                ),
              )
            else ...[
              // Existing list selector + New list button
              Padding(
                padding: const EdgeInsets.fromLTRB(12, 8, 12, 4),
                child: Row(
                  children: [
                    Expanded(
                      child: DropdownButtonFormField<String>(
                        initialValue: activeList != null && allLists.any((l) => l.id == activeList.id)
                            ? activeList.id
                            : null,
                        isExpanded: true,
                        decoration: const InputDecoration(
                          labelText: 'Lista',
                          isDense: true,
                          border: OutlineInputBorder(),
                          contentPadding: EdgeInsets.symmetric(horizontal: 10, vertical: 8),
                        ),
                        items: [
                          for (final list in allLists)
                            DropdownMenuItem(
                              value: list.id,
                              child: Text(
                                '${list.name} (${list.items.length})',
                                overflow: TextOverflow.ellipsis,
                                style: const TextStyle(fontSize: 12),
                              ),
                            ),
                        ],
                        onChanged: _busy
                            ? null
                            : (selectedId) async {
                                if (selectedId == null) return;
                                final chosen = allLists.where((l) => l.id == selectedId).firstOrNull;
                                if (chosen == null) return;
                                setState(() => _busy = true);
                                try {
                                  await doc.choiceLists.assignExistingList(doc, paramId, chosen);
                                } finally {
                                  if (mounted) setState(() => _busy = false);
                                }
                              },
                      ),
                    ),
                    const SizedBox(width: 6),
                    IconButton.filledTonal(
                      tooltip: 'Új lista létrehozása',
                      onPressed: _busy ? null : () => _createNewListFlow(paramId, items),
                      icon: const Icon(Icons.playlist_add, size: 20),
                    ),
                  ],
                ),
              ),

              const Divider(height: 8),

              // List items
              Flexible(
                child: items.isEmpty
                    ? const Padding(
                        padding: EdgeInsets.all(14),
                        child: Text(
                          'Nincs még listaelem. Adj hozzá lent!',
                          style: TextStyle(fontSize: 12),
                        ),
                      )
                    : ListView.builder(
                        shrinkWrap: true,
                        padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 2),
                        itemCount: items.length,
                        itemBuilder: (_, index) => ListTile(
                          dense: true,
                          visualDensity: VisualDensity.compact,
                          contentPadding: const EdgeInsets.symmetric(horizontal: 8),
                          title: Text(
                            items[index].trim().isEmpty ? '—' : items[index],
                            style: const TextStyle(fontSize: 12.5),
                          ),
                          trailing: items.length > 2
                              ? IconButton(
                                  tooltip: 'Elem törlése',
                                  icon: const Icon(Icons.delete_outline, size: 16),
                                  onPressed: _busy
                                      ? null
                                      : () {
                                          final next = List<String>.from(items)..removeAt(index);
                                          _applyModifiedItems(paramId, activeList, next);
                                        },
                                )
                              : null,
                        ),
                      ),
              ),

              const Divider(height: 1),

              // Add new item input
              Padding(
                padding: const EdgeInsets.all(10),
                child: Row(
                  children: [
                    Expanded(
                      child: TextField(
                        controller: _newItemController,
                        enabled: !_busy,
                        decoration: const InputDecoration(
                          hintText: 'Új listaelem...',
                          isDense: true,
                          border: OutlineInputBorder(),
                          contentPadding: EdgeInsets.symmetric(horizontal: 10, vertical: 8),
                        ),
                        style: const TextStyle(fontSize: 12.5),
                        onSubmitted: (_) => _addItem(paramId, activeList, items),
                      ),
                    ),
                    const SizedBox(width: 6),
                    FilledButton.icon(
                      onPressed: _busy ? null : () => _addItem(paramId, activeList, items),
                      icon: const Icon(Icons.add, size: 16),
                      label: const Text('Hozzáad'),
                    ),
                  ],
                ),
              ),
            ],
          ],
        ),
      ),
    );
  }

  Future<void> _addItem(int paramId, ChoiceList? activeList, List<String> currentItems) async {
    final text = _newItemController.text.trim();
    if (text.isEmpty) return;
    final next = [...currentItems, text];
    final applied = await _applyModifiedItems(paramId, activeList, next);
    if (applied && mounted) {
      _newItemController.clear();
    }
  }

  Future<bool> _applyModifiedItems(
    int paramId,
    ChoiceList? activeList,
    List<String> nextItems,
  ) async {
    final doc = widget.doc;
    if (activeList == null) {
      final suggested = doc.choiceLists.suggestListName(doc, widget.node, paramId, unique: true);
      setState(() => _busy = true);
      try {
        await doc.choiceLists.createAndAssignList(doc, paramId, name: suggested, items: nextItems);
        return true;
      } finally {
        if (mounted) setState(() => _busy = false);
      }
    }

    final usages = doc.choiceLists.usagesOfList(doc, activeList.id);
    if (usages.length <= 1) {
      setState(() => _busy = true);
      try {
        await doc.choiceLists.updateSharedList(doc, activeList, newItems: nextItems);
        return true;
      } finally {
        if (mounted) setState(() => _busy = false);
      }
    }

    // Multiple UI elements share this list -> ask user!
    final suggestedNewName = doc.choiceLists.suggestListName(
      doc,
      widget.node,
      paramId,
      baseName: activeList.name,
      unique: true,
    );
    final nameController = TextEditingController(text: suggestedNewName);
    final usageNames = usages.map((u) => '• ${u.label}').take(5).join('\n');
    final more = usages.length > 5 ? '\n… és még ${usages.length - 5} elem' : '';

    final choice = await showDialog<({bool fork, String newName})?>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Ez a lista több UI elemet is érint'),
        content: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(
                'A(z) "${activeList.name}" listát ${usages.length} elem használja:\n$usageNames$more\n\nHa OK-zod, mindegyiknél módosul a lista. Létrehozhatsz új listát is csak ehhez az elemhez:',
                style: const TextStyle(fontSize: 13),
              ),
              const SizedBox(height: 12),
              TextField(
                controller: nameController,
                decoration: const InputDecoration(
                  labelText: 'Új lista neve (ha újat kérsz)',
                  border: OutlineInputBorder(),
                  isDense: true,
                ),
              ),
            ],
          ),
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx, null),
            child: const Text('Mégse'),
          ),
          OutlinedButton(
            onPressed: () => Navigator.pop(ctx, (fork: true, newName: nameController.text)),
            child: const Text('Új lista létrehozása'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(ctx, (fork: false, newName: '')),
            child: const Text('OK (mindenhol)'),
          ),
        ],
      ),
    );
    nameController.dispose();

    if (choice == null || !mounted) return false;
    setState(() => _busy = true);
    try {
      if (choice.fork) {
        final finalName = choice.newName.trim().isEmpty ? suggestedNewName : choice.newName.trim();
        await doc.choiceLists.createAndAssignList(doc, paramId, name: finalName, items: nextItems);
      } else {
        await doc.choiceLists.updateSharedList(doc, activeList, newItems: nextItems);
      }
      return true;
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _createNewListFlow(int paramId, List<String> seedItems) async {
    final doc = widget.doc;
    final suggested = doc.choiceLists.suggestListName(doc, widget.node, paramId, unique: true);
    final nameController = TextEditingController(text: suggested);
    final createdName = await showDialog<String?>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Új lista létrehozása'),
        content: TextField(
          controller: nameController,
          autofocus: true,
          decoration: const InputDecoration(
            labelText: 'Lista neve',
            border: OutlineInputBorder(),
            isDense: true,
          ),
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx, null),
            child: const Text('Mégse'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(ctx, nameController.text),
            child: const Text('Létrehozás'),
          ),
        ],
      ),
    );
    nameController.dispose();

    if (createdName == null || !mounted) return;
    final initialItems = seedItems.length >= 2 ? seedItems : const ['Opció 1', 'Opció 2'];
    setState(() => _busy = true);
    try {
      await doc.choiceLists.createAndAssignList(
        doc,
        paramId,
        name: createdName.trim().isEmpty ? suggested : createdName.trim(),
        items: initialItems,
      );
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }
}
