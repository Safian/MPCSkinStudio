// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:material_ui/material_ui.dart';

import 'tool_bridge.dart';

/// Generic import is intentionally separate from the SynthyBoy edit session.
class GenericInspector extends StatelessWidget {
  const GenericInspector({super.key, required this.report});
  final Json report;

  @override
  Widget build(BuildContext context) {
    final screens = (report['screens'] as List).cast<Json>();
    final definitions = (report['definitions'] as List).cast<Json>();
    final assets = (report['assets'] as List).cast<Json>();
    final diagnostics = (report['diagnostics'] as List).cast<Json>();
    final schema = report['referenceSchema'] as Json;
    return AlertDialog(
      title: const Text('Generic MPC import report'),
      content: SizedBox(
        width: 700,
        height: 500,
        child: ListView(
          children: [
            const Text(
              'Read-only inspection. Open the folder as a generic draft to edit a supported layout.',
            ),
            Text('Source: ${report['format']} · ${report['description'] ?? 'unknown'}'),
            Text('Structure: ${report['structure']} · reference schema: ${schema['status']}'),
            if (report['genericSchema'] == 'valid' && schema['status'] != 'valid')
              const Text('The generic adapter recognizes the SDK widget variants in this layout.'),
            Text(
              'Q-Links: ${report['qlinksPresent'] == true ? 'present' : 'missing'} · installation not verified',
            ),
            ExpansionTile(
              initiallyExpanded: true,
              title: Text('Screens (${screens.length})'),
              children: [
                for (final s in screens)
                  ListTile(
                    dense: true,
                    title: Text(s['name'].toString()),
                    subtitle: Text(
                      'Tab ${s['tab']} / screen ${s['screen']} · ${s['rootType']} v${s['version']}',
                    ),
                  ),
              ],
            ),
            ExpansionTile(
              title: Text('Definitions (${definitions.length})'),
              children: [
                for (final d in definitions)
                  ListTile(
                    dense: true,
                    title: Text(d['id'].toString()),
                    subtitle: Text(d['source'].toString()),
                  ),
              ],
            ),
            ExpansionTile(
              title: Text('Referenced images (${assets.length})'),
              children: [
                for (final a in assets)
                  ListTile(
                    dense: true,
                    leading: Icon(
                      a['available'] == true ? Icons.check_circle_outline : Icons.warning_amber,
                    ),
                    title: Text(a['path'].toString()),
                  ),
              ],
            ),
            ExpansionTile(
              initiallyExpanded: true,
              title: Text('Import diagnostics (${diagnostics.length})'),
              children: [
                for (final d in diagnostics)
                  ListTile(
                    dense: true,
                    title: Text(d['message'].toString()),
                    subtitle: Text('${d['severity']} · ${d['code']} · ${d['path']}'),
                  ),
              ],
            ),
            ExpansionTile(
              title: const Text('Reference schema differences (not universal SDK failures)'),
              children: [
                for (final d in schema['diagnostics'] as List)
                  ListTile(
                    dense: true,
                    title: Text(d['message'].toString()),
                    subtitle: Text(d['path'].toString()),
                  ),
              ],
            ),
          ],
        ),
      ),
      actions: [TextButton(onPressed: () => Navigator.pop(context), child: const Text('Close'))],
    );
  }
}
