// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:material_ui/material_ui.dart';
import 'package:file_picker/file_picker.dart';

import 'document.dart';

class GenericDashboard extends StatefulWidget {
  const GenericDashboard({super.key, required this.doc});
  final StudioDocument doc;
  @override
  State<GenericDashboard> createState() => _GenericDashboardState();
}

class _GenericDashboardState extends State<GenericDashboard> {
  final name = TextEditingController(text: 'Dashboard');
  final search = TextEditingController();
  final selected = <int>{};
  bool parameters = false;
  bool busy = false;
  bool front = true;

  @override
  void dispose() {
    name.dispose();
    search.dispose();
    super.dispose();
  }

  Future<void> create() async {
    setState(() => busy = true);
    final doc = widget.doc;
    await doc.createDashboard(name.text.trim(), [
      for (final i in selected)
        {
          for (final key in ['tab', 'screen', 'index']) key: doc.variants[i][key],
        },
    ], front: front);
    if (!mounted) return;
    setState(() => busy = false);
    if (doc.error == null) Navigator.pop(context);
  }

  Future<void> importCatalogue() async {
    final chosen = await FilePicker.platform.pickFiles(
      type: FileType.custom,
      allowedExtensions: ['json'],
    );
    final path = chosen?.files.single.path;
    if (path == null || !mounted) return;
    setState(() => busy = true);
    await widget.doc.importParameterCatalogue(path);
    if (!mounted) return;
    setState(() {
      busy = false;
      selected.clear();
      parameters = true;
    });
  }

  @override
  Widget build(BuildContext context) {
    final doc = widget.doc;
    final query = search.text.toLowerCase();
    return AlertDialog(
      title: const Text('Dashboard and function catalogue'),
      content: SizedBox(
        width: 760,
        height: 520,
        child: Column(
          children: [
            const Text(
              'Observed TUI/Q-Link references and optional user-declared metadata. Select real instances to pack into a new tab. Appending preserves original screen positions.',
            ),
            CheckboxListTile(
              value: front,
              onChanged: busy ? null : (v) => setState(() => front = v!),
              title: const Text('Put dashboard first'),
              subtitle: const Text(
                'Shifts native tab and Q-Link positions. Blocked for positional handles/actions; runtime unverified.',
              ),
            ),
            TextField(
              controller: name,
              enabled: !busy,
              decoration: const InputDecoration(labelText: 'Dashboard name'),
              onChanged: (_) => setState(() {}),
            ),
            Row(
              children: [
                Expanded(
                  child: TextField(
                    controller: search,
                    decoration: const InputDecoration(labelText: 'Filter controls or parameters'),
                    onChanged: (_) => setState(() {}),
                  ),
                ),
                TextButton(
                  onPressed: busy ? null : importCatalogue,
                  child: const Text('Import parameter JSON'),
                ),
                TextButton(
                  onPressed: busy ? null : () => setState(() => parameters = !parameters),
                  child: Text(parameters ? 'Show controls' : 'Show parameters'),
                ),
              ],
            ),
            Expanded(
              child: ListView(
                children: [
                  if (parameters)
                    for (final row in doc.parameters)
                      if (row.toString().toLowerCase().contains(query))
                        ListTile(
                          title: Text('${row['name']} · #${row['index']}'),
                          subtitle: Text(
                            [
                              if (row['metadata'] != null) 'User-declared metadata',
                              for (final c in (doc.projection?['functionCoverage'] as List? ?? []))
                                if (c['index'] == row['index'])
                                  'Current screen: ${(c['controls'] as List).map((n) => n['control']).join(', ')}',
                              ...(row['occurrences'] as List? ?? []).map((v) => v.toString()),
                            ].join(' • '),
                          ),
                        ),
                  if (!parameters)
                    for (var i = 0; i < doc.variants.length; i++)
                      if (doc.variants[i].toString().toLowerCase().contains(query))
                        CheckboxListTile(
                          value: selected.contains(i),
                          onChanged: busy
                              ? null
                              : (v) => setState(() {
                                  if (v == true) {
                                    selected.add(i);
                                  } else {
                                    selected.remove(i);
                                  }
                                }),
                          title: Text(doc.variants[i]['name'].toString()),
                          subtitle: Text(
                            '${doc.variants[i]['page']} · ${doc.variants[i]['type']} · ${doc.variants[i]['bindings'] ?? ''} ${doc.variants[i]['handle'] ?? ''}',
                          ),
                        ),
                ],
              ),
            ),
            if (doc.error != null) Text(doc.error!),
          ],
        ),
      ),
      actions: [
        TextButton(
          onPressed: busy ? null : () => Navigator.pop(context),
          child: const Text('Close'),
        ),
        FilledButton(
          onPressed: busy || selected.isEmpty || selected.length > 64 || name.text.trim().isEmpty
              ? null
              : create,
          child: Text('Create dashboard (${selected.length})'),
        ),
      ],
    );
  }
}
