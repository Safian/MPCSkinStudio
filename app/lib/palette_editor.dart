// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:material_ui/material_ui.dart';

import 'canvas.dart';
import 'document.dart';
import 'studio_theme.dart';
import 'tool_bridge.dart';
import 'widgets/studio_chrome.dart';

class PaletteEditor extends StatefulWidget {
  const PaletteEditor({super.key, required this.palette});
  final Json palette;
  @override
  State<PaletteEditor> createState() => _PaletteEditorState();
}

class _PaletteEditorState extends State<PaletteEditor> {
  late final Json original = Map<String, dynamic>.of(widget.palette['roles'] as Json? ?? {});
  late final Json draft = Map<String, dynamic>.of(original);
  String query = '';

  Future<void> editRole(String role) async {
    final value = await showDialog<String>(
      context: context,
      builder: (_) => PaletteHexDialog(role: role, initial: draft[role].toString()),
    );
    if (value != null && mounted) setState(() => draft[role] = value);
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final reference = widget.palette['reference'] as Json? ?? {};
    final roles = draft.keys.where((k) => k.toLowerCase().contains(query.toLowerCase())).toList()
      ..sort();
    final edits = <Json>[
      for (final entry in draft.entries)
        if (entry.value != original[entry.key])
          {'op': 'setPaletteRole', 'role': entry.key, 'value': entry.value},
    ];
    return StudioModal(
      title: 'Theme palette',
      titleIcon: Icons.palette_outlined,
      width: 650,
      height: 560,
      footer: Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
          SizedBox(width: tokens.spaceSm),
          FilledButton(
            onPressed: edits.isEmpty ? null : () => Navigator.pop(context, edits),
            child: Text('Apply (${edits.length})'),
          ),
        ],
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Text(
            'Edit shared colour roles. Use Build generated artwork for a separate native export.',
            style: tokens.caption,
          ),
          SizedBox(height: tokens.spaceSm),
          TextField(
            decoration: const InputDecoration(
              prefixIcon: Icon(Icons.search),
              hintText: 'Search colours',
            ),
            onChanged: (v) => setState(() => query = v.trim()),
            onSubmitted: (_) {
              if (roles.length == 1) editRole(roles.single);
            },
          ),
          if ((widget.palette['presets'] as List? ?? []).isNotEmpty) ...[
            SizedBox(height: tokens.spaceSm),
            Wrap(
              crossAxisAlignment: WrapCrossAlignment.center,
              children: [
                Text('Replace with preset:', style: tokens.caption),
                for (final name in (widget.palette['presets'] as List? ?? []).cast<String>())
                  TextButton(
                    onPressed: () => Navigator.pop(context, <Json>[
                      {'op': 'setPalettePreset', 'preset': name},
                    ]),
                    child: Text(name),
                  ),
              ],
            ),
          ],
          SizedBox(height: tokens.spaceSm),
          Expanded(
            child: ListView.builder(
              itemCount: roles.length,
              itemBuilder: (_, i) {
                final role = roles[i];
                final before = original[role].toString(), after = draft[role].toString();
                return ListTile(
                  dense: true,
                  leading: Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      _swatch(before),
                      const Icon(Icons.arrow_right, size: 14),
                      _swatch(after),
                    ],
                  ),
                  title: Text(role),
                  subtitle: Text(before == after ? after : '$before → $after'),
                  trailing: IconButton(
                    tooltip: 'Reset role to reference',
                    onPressed: reference.containsKey(role) && reference[role] != draft[role]
                        ? () => setState(() => draft[role] = reference[role])
                        : null,
                    icon: const Icon(Icons.restart_alt),
                  ),
                  onTap: () => editRole(role),
                );
              },
            ),
          ),
        ],
      ),
    );
  }

  Widget _swatch(String hex) => Container(
    width: 24,
    height: 24,
    decoration: BoxDecoration(
      color: skinColor('ff${hex.replaceFirst('#', '')}'),
      border: Border.all(color: Colors.white24),
      borderRadius: BorderRadius.circular(4),
    ),
  );
}

class PaletteHexDialog extends StatefulWidget {
  const PaletteHexDialog({super.key, required this.role, required this.initial});
  final String role, initial;
  @override
  State<PaletteHexDialog> createState() => _PaletteHexDialogState();
}

class _PaletteHexDialogState extends State<PaletteHexDialog> {
  late final controller = TextEditingController(text: widget.initial)
    ..selection = TextSelection(baseOffset: 0, extentOffset: widget.initial.length);
  @override
  void dispose() {
    controller.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final hex = controller.text.trim().replaceFirst(RegExp(r'^#'), '').toLowerCase();
    final valid = RegExp(r'^[0-9a-f]{6}$').hasMatch(hex);
    void submit() {
      if (valid) Navigator.pop(context, '#$hex');
    }

    return StudioModal(
      title: widget.role,
      titleIcon: Icons.colorize_outlined,
      width: 420,
      footer: Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
          SizedBox(width: tokens.spaceSm),
          FilledButton(onPressed: valid ? submit : null, child: const Text('Apply')),
        ],
      ),
      child: SingleChildScrollView(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            Container(
              width: 100,
              height: 65,
              decoration: BoxDecoration(
                color: valid ? skinColor('ff$hex') : Colors.transparent,
                borderRadius: BorderRadius.circular(tokens.radiusSm),
                border: Border.all(color: tokens.borderSubtle),
              ),
            ),
            SizedBox(height: tokens.spaceMd),
            TextField(
              controller: controller,
              autofocus: true,
              onChanged: (_) => setState(() {}),
              onSubmitted: (_) => submit(),
              decoration: InputDecoration(
                labelText: 'Hex colour',
                hintText: '#8090ff',
                errorText: valid ? null : 'Enter six hex digits, e.g. #8090ff.',
              ),
            ),
          ],
        ),
      ),
    );
  }
}

/// The Theme tab: the project's own named colours and sizes (empty for a new project), saved with the project.
class ThemePanel extends StatefulWidget {
  const ThemePanel({super.key, required this.doc});
  final StudioDocument doc;
  @override
  State<ThemePanel> createState() => _ThemePanelState();
}

class _ThemePanelState extends State<ThemePanel> {
  Map<String, dynamic> colors = {}, sizes = {};
  String? loadedFor;
  String? problem;

  String? get skin => widget.doc.activeProject?['path'] as String?;

  bool loading = false, saving = false, loadFailed = false;

  Future<void> _load() async {
    final path = skin;
    if (path == null || path == loadedFor) return;
    loadedFor = path;
    loading = true;
    await Future<void>.value();
    if (!mounted || path != skin) return;
    try {
      final theme = await widget.doc.bridge.call('projectThemeGet', {'skin': path}) as Json;
      if (!mounted || path != skin) return;
      colors = Map.of(theme['colors'] as Json);
      sizes = Map.of(theme['sizes'] as Json);
      loadFailed = false;
      problem = null;
    } catch (e) {
      if (!mounted || path != skin) return;
      loadFailed = true;
      problem = e.toString();
    } finally {
      if (mounted && path == skin) setState(() => loading = false);
    }
  }

  Future<void> _save(String key, Object? value, {required bool colour}) async {
    final path = skin;
    if (path == null || path != loadedFor || loading || saving || loadFailed) return;
    final nextColors = Map<String, dynamic>.of(colors);
    final nextSizes = Map<String, dynamic>.of(sizes);
    final entries = colour ? nextColors : nextSizes;
    if (value == null) {
      entries.remove(key);
    } else {
      entries[key] = value;
    }
    setState(() => saving = true);
    try {
      await widget.doc.bridge.call('projectThemeSet', {
        'skin': path,
        'theme': {'colors': nextColors, 'sizes': nextSizes},
      });
      if (!mounted || skin != path) return;
      colors = nextColors;
      sizes = nextSizes;
      problem = null;
    } catch (e) {
      if (mounted && skin == path) problem = e.toString();
    } finally {
      if (mounted) setState(() => saving = false);
    }
  }

  Future<String?> _newName(bool colour) => showDialog<String>(
    context: context,
    builder: (_) => _TextDialog(
      title: colour ? 'Colour name' : 'Size name',
      hint: colour ? 'e.g. surface.panel' : 'e.g. dial.reference',
      validate: (name) {
        if (!RegExp(r'^[A-Za-z0-9._-]{1,48}$').hasMatch(name)) {
          return 'Use 1–48 letters (A–Z), digits, dots, dashes or underscores.';
        }
        if ((colour ? colors : sizes).containsKey(name)) return 'This name is already in use.';
        return null;
      },
    ),
  );

  Future<void> _editColour(String? role) async {
    final name = role ?? await _newName(true);
    if (name == null || name.isEmpty || !mounted) return;
    final value = await showDialog<String>(
      context: context,
      builder: (_) => PaletteHexDialog(role: name, initial: colors[name]?.toString() ?? '#808080'),
    );
    if (value != null && mounted) await _save(name, value, colour: true);
  }

  Future<void> _editSize(String? key) async {
    final name = key ?? await _newName(false);
    if (name == null || name.isEmpty || !mounted) return;
    final current = sizes[name];
    List<num?> parse(String input) =>
        input.split(RegExp(r'[ ,×xX]+')).where((t) => t.isNotEmpty).map(num.tryParse).toList();
    final text = await showDialog<String>(
      context: context,
      builder: (_) => _TextDialog(
        title: 'Size $name',
        hint: 'one to four numbers, e.g. 56 or 200 94',
        initial: current is List ? current.join(' ') : (current?.toString() ?? ''),
        validate: (input) {
          final numbers = parse(input);
          return numbers.isEmpty ||
                  numbers.length > 4 ||
                  numbers.any((n) => n == null || !n.isFinite || n < 0 || n > 100000)
              ? 'Use 1–4 numbers between 0 and 100000.'
              : null;
        },
      ),
    );
    if (text == null || !mounted) return;
    final numbers = parse(text).cast<num>().toList();
    await _save(name, numbers.length == 1 ? numbers.first : numbers, colour: false);
  }

  @override
  Widget build(BuildContext context) {
    _load();
    if (skin == null) {
      return const Padding(
        padding: EdgeInsets.all(12),
        child: Text('Open a skin project to edit its theme.'),
      );
    }
    if (loading) return const Center(child: CircularProgressIndicator());
    if (loadFailed) return Center(child: Text(problem ?? 'Could not load theme.'));
    return AbsorbPointer(
      absorbing: saving,
      child: ListView(
        children: [
          if (saving) const LinearProgressIndicator(),
          if (problem != null)
            Padding(
              padding: const EdgeInsets.all(8),
              child: Text(problem!, style: const TextStyle(color: Colors.redAccent)),
            ),
          ListTile(
            dense: true,
            title: const Text('Colours', style: TextStyle(fontWeight: FontWeight.bold)),
            trailing: IconButton(
              tooltip: 'Add colour',
              icon: const Icon(Icons.add),
              onPressed: () => _editColour(null),
            ),
          ),
          if (colors.isEmpty)
            const Padding(
              padding: EdgeInsets.symmetric(horizontal: 16),
              child: Text('No colours yet.'),
            ),
          for (final e in colors.entries)
            ListTile(
              dense: true,
              leading: _swatch(e.value.toString()),
              title: Text(e.key, overflow: TextOverflow.ellipsis),
              subtitle: Text(e.value.toString()),
              onTap: () => _editColour(e.key),
              trailing: IconButton(
                tooltip: 'Delete',
                icon: const Icon(Icons.delete_outline, size: 16),
                onPressed: () => _save(e.key, null, colour: true),
              ),
            ),
          const Divider(),
          ListTile(
            dense: true,
            title: const Text('Sizes', style: TextStyle(fontWeight: FontWeight.bold)),
            trailing: IconButton(
              tooltip: 'Add size',
              icon: const Icon(Icons.add),
              onPressed: () => _editSize(null),
            ),
          ),
          if (sizes.isEmpty)
            const Padding(
              padding: EdgeInsets.symmetric(horizontal: 16),
              child: Text('No sizes yet.'),
            ),
          for (final e in sizes.entries)
            ListTile(
              dense: true,
              title: Text(e.key, overflow: TextOverflow.ellipsis),
              subtitle: Text(e.value is List ? (e.value as List).join(' × ') : '${e.value}'),
              onTap: () => _editSize(e.key),
              trailing: IconButton(
                tooltip: 'Delete',
                icon: const Icon(Icons.delete_outline, size: 16),
                onPressed: () => _save(e.key, null, colour: false),
              ),
            ),
        ],
      ),
    );
  }

  Widget _swatch(String hex) => Container(
    width: 24,
    height: 24,
    decoration: BoxDecoration(
      color: skinColor('ff${hex.replaceFirst('#', '')}'),
      border: Border.all(color: Colors.white24),
      borderRadius: BorderRadius.circular(4),
    ),
  );
}

class _TextDialog extends StatefulWidget {
  const _TextDialog({
    required this.title,
    required this.hint,
    required this.validate,
    this.initial = '',
  });
  final String title, hint, initial;
  final String? Function(String) validate;
  @override
  State<_TextDialog> createState() => _TextDialogState();
}

class _TextDialogState extends State<_TextDialog> {
  late final controller = TextEditingController(text: widget.initial)
    ..selection = TextSelection(baseOffset: 0, extentOffset: widget.initial.length);
  @override
  void dispose() {
    controller.dispose();
    super.dispose();
  }

  String? error;
  void submit() {
    final value = controller.text.trim();
    final issue = widget.validate(value);
    if (issue != null) {
      setState(() => error = issue);
      return;
    }
    Navigator.pop(context, value);
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return StudioModal(
      title: widget.title,
      titleIcon: Icons.edit_outlined,
      width: 420,
      footer: Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
          SizedBox(width: tokens.spaceSm),
          FilledButton(onPressed: submit, child: const Text('OK')),
        ],
      ),
      child: SingleChildScrollView(
        child: TextField(
          controller: controller,
          autofocus: true,
          onChanged: (_) {
            if (error != null) setState(() => error = null);
          },
          onSubmitted: (_) => submit(),
          decoration: InputDecoration(hintText: widget.hint, errorText: error, errorMaxLines: 3),
        ),
      ),
    );
  }
}
