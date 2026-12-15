// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'package:material_ui/material_ui.dart';
import 'tool_bridge.dart';

class ArchiveBrowser extends StatelessWidget {
  const ArchiveBrowser({super.key, required this.rows});
  final List<Json> rows;

  @override
  Widget build(BuildContext context) => AlertDialog(
    title: const Text('Skin packages'),
    content: SizedBox(width: 600, height: 400, child: rows.isEmpty
      ? const Center(child: Text('No .skin files in this folder.'))
      : ListView.builder(itemCount: rows.length, itemBuilder: (_, index) {
        final row = rows[index];
        final valid = row['integrityVerified'] == true;
        return ListTile(
          leading: Icon(valid ? Icons.inventory_2_outlined : Icons.error_outline),
          title: Text(row['name'].toString()),
          subtitle: Text(valid ? 'Version ${row['version']} • Integrity verified' :
            (row['error']?.toString() ?? 'Invalid archive'), maxLines: 3,
            overflow: TextOverflow.ellipsis),
          onTap: valid ? () => Navigator.pop(context, row['path'] as String) : null,
        );
      })),
    actions: [TextButton(onPressed: () => Navigator.pop(context), child: const Text('Close'))],
  );
}

class ArchiveDetails extends StatelessWidget {
  const ArchiveDetails({super.key, required this.report});
  final Json report;

  @override
  Widget build(BuildContext context) {
    final preview = report['previewBase64'];
    final issues = (report['compatibilityIssues'] as List? ?? []);
    final warnings = (report['diagnostics'] as List? ?? []);
    return AlertDialog(title: Text(report['name'].toString()),
      content: SizedBox(width: 620, height: 470, child: ListView(children: [
        if (preview is String) Image.memory(base64Decode(preview), height: 130, fit: BoxFit.contain,
          errorBuilder: (_, __, ___) => const Text('Preview unavailable')),
        Text('ID: ${report['id']}'),
        Text('Version: ${report['version']}'),
        Text('Files: ${report['fileCount']}'),
        Text('List container: ${report['listContainer']}'),
        Text('Palette version: ${report['paletteVersion']}'),
        const SizedBox(height: 12),
        const Text('Archive integrity and native schema verified.'),
        Text(report['referenceCompatible'] == true
          ? 'Matches current reference UI contract.'
          : 'Different functional layout; desktop editing only.',
          style: TextStyle(color: report['referenceCompatible'] == true ? Colors.greenAccent : Colors.orangeAccent)),
        for (final issue in issues) Text(issue.toString()),
        const Text('This is not hardware installation approval.'),
        const Divider(),
        Text('Validation warnings: ${warnings.length}'),
        for (final warning in warnings.cast<Json>()) ListTile(dense:true,
          title:Text(warning['message'].toString()), subtitle:Text(warning['path'].toString())),
        const Divider(),
        SelectableText('UI fingerprint: ${report['uiContractSha256']}'),
      ])),
      actions: [
        TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
        OutlinedButton(onPressed: () => Navigator.pop(context, 'modular'), child: const Text('Open modular')),
        FilledButton(onPressed: () => Navigator.pop(context, 'native'), child: const Text('Open native')),
      ]);
  }
}

class ArchiveMetadataDialog extends StatefulWidget {
  const ArchiveMetadataDialog({super.key, required this.initialName});
  final String initialName;
  @override
  State<ArchiveMetadataDialog> createState() => _ArchiveMetadataDialogState();
}
class _ArchiveMetadataDialogState extends State<ArchiveMetadataDialog> {
  late final name = TextEditingController(text: widget.initialName);
  late final id = TextEditingController(text: widget.initialName.toLowerCase()
    .replaceAll(RegExp(r'[^a-z0-9]+'), '-').replaceAll(RegExp(r'^-+|-+$'), ''));
  @override
  void dispose() { name.dispose(); id.dispose(); super.dispose(); }

  @override
  Widget build(BuildContext context) {
    final valid = name.text.trim().isNotEmpty && name.text.trim().length <= 100 &&
      RegExp(r'^[a-z0-9][a-z0-9_-]{0,63}$').hasMatch(id.text) &&
      !RegExp(r'^(con|prn|aux|nul|com[1-9]|lpt[1-9])$').hasMatch(id.text);
    return AlertDialog(title: const Text('Export .skin'),
      content: Column(mainAxisSize: MainAxisSize.min, children: [
        TextField(controller:name, maxLength:100, onChanged: (_) => setState(() {}),
          decoration:const InputDecoration(labelText:'Skin name')),
        TextField(controller:id, maxLength:64, onChanged: (_) => setState(() {}),
          decoration:const InputDecoration(labelText:'Package ID / filename')),
        Text('${id.text}.skin'),
      ]), actions: [
        TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
        FilledButton(onPressed: valid ? () => Navigator.pop(context, <String,String>{
          'name':name.text.trim(), 'id':id.text,
        }) : null, child: const Text('Export')),
      ]);
  }
}
