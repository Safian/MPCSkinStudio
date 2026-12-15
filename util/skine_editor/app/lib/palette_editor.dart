// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:material_ui/material_ui.dart';
import 'canvas.dart';
import 'tool_bridge.dart';

class PaletteEditor extends StatefulWidget {
  const PaletteEditor({super.key, required this.palette});
  final Json palette;
  @override
  State<PaletteEditor> createState() => _PaletteEditorState();
}

class _PaletteEditorState extends State<PaletteEditor> {
  late final Json original = Map<String,dynamic>.of(widget.palette['roles'] as Json? ?? {});
  late final Json draft = Map<String,dynamic>.of(original);
  String query = '';

  Future<void> editRole(String role) async {
    final value = await showDialog<String>(context: context, builder: (_) =>
      PaletteHexDialog(role: role, initial: draft[role].toString()));
    if (value != null && mounted) setState(() => draft[role] = value);
  }

  @override
  Widget build(BuildContext context) {
    final reference = widget.palette['reference'] as Json? ?? {};
    final roles = draft.keys.where((k) => k.toLowerCase().contains(query.toLowerCase())).toList()..sort();
    final edits = <Json>[
      for (final entry in draft.entries)
        if (entry.value != original[entry.key])
          {'op':'setPaletteRole','role':entry.key,'value':entry.value},
    ];
    return AlertDialog(
      title: const Text('Theme palette'),
      content: SizedBox(width: 650, height: 480, child: Column(children: [
        const Text('Edit shared colour roles. Use Build generated artwork for a separate native export.'),
        TextField(decoration: const InputDecoration(prefixIcon: Icon(Icons.search), hintText: 'Search tokens'),
          onChanged: (v) => setState(() => query = v)),
        Row(children: [
          const Text('Replace with preset:'),
          for (final name in (widget.palette['presets'] as List? ?? []).cast<String>())
            TextButton(onPressed: () => Navigator.pop(context,
              <Json>[{'op':'setPalettePreset','preset':name}]), child: Text(name)),
        ]),
        Expanded(child: ListView.builder(itemCount: roles.length, itemBuilder: (_, i) {
          final role = roles[i];
          final before = original[role].toString(), after = draft[role].toString();
          return ListTile(dense: true,
            leading: Row(mainAxisSize: MainAxisSize.min, children: [
              _swatch(before), const Icon(Icons.arrow_right, size: 14), _swatch(after),
            ]),
            title: Text(role), subtitle: Text(before == after ? after : '$before → $after'),
            trailing: IconButton(tooltip: 'Reset role to reference',
              onPressed: reference.containsKey(role) && reference[role] != draft[role]
                ? () => setState(() => draft[role] = reference[role]) : null,
              icon: const Icon(Icons.restart_alt)),
            onTap: () => editRole(role));
        })),
      ])),
      actions: [
        TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
        FilledButton(onPressed: edits.isEmpty ? null : () => Navigator.pop(context, edits),
          child: Text('Apply (${edits.length})')),
      ],
    );
  }

  Widget _swatch(String hex) => Container(width: 24, height: 24,
    decoration: BoxDecoration(color: skinColor('ff${hex.replaceFirst('#','')}'),
      border: Border.all(color: Colors.white24), borderRadius: BorderRadius.circular(4)));
}

class PaletteHexDialog extends StatefulWidget {
  const PaletteHexDialog({super.key, required this.role, required this.initial});
  final String role, initial;
  @override
  State<PaletteHexDialog> createState() => _PaletteHexDialogState();
}

class _PaletteHexDialogState extends State<PaletteHexDialog> {
  late final controller = TextEditingController(text: widget.initial);
  @override
  void dispose() { controller.dispose(); super.dispose(); }

  @override
  Widget build(BuildContext context) {
    final valid = RegExp(r'^#[0-9a-fA-F]{6}$').hasMatch(controller.text);
    return AlertDialog(title: Text(widget.role), content: Column(mainAxisSize: MainAxisSize.min, children: [
      Container(width: 100, height: 65, color: valid
        ? skinColor('ff${controller.text.substring(1)}') : Colors.transparent),
      TextField(controller: controller, autofocus: true, onChanged: (_) => setState(() {}),
        decoration: const InputDecoration(labelText: '#RRGGBB')),
    ]), actions: [
      TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
      FilledButton(onPressed: valid ? () => Navigator.pop(context, controller.text.toLowerCase()) : null,
        child: const Text('Apply')),
    ]);
  }
}
