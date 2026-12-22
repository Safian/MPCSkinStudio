// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';
import 'dart:convert';
import 'dart:typed_data';

import 'package:file_picker/file_picker.dart';
import 'package:material_ui/material_ui.dart';

import 'document.dart';
import 'tool_bridge.dart';

class ForeignGpuSettings extends StatefulWidget {
  const ForeignGpuSettings({super.key, required this.doc});
  final StudioDocument doc;
  @override
  State<ForeignGpuSettings> createState() => _ForeignGpuSettingsState();
}

class _ForeignGpuSettingsState extends State<ForeignGpuSettings> {
  late final endpoint = TextEditingController(text: widget.doc.gpuEndpoint);
  String? error;
  @override
  void dispose() {
    endpoint.dispose();
    super.dispose();
  }

  Future<void> importManifest() async {
    final folder = await FilePicker.platform.getDirectoryPath(
      dialogTitle: 'Select GPU catalogue and captured frames folder',
    );
    if (folder == null || !mounted) return;
    await widget.doc.importGpuCatalogue(folder);
    if (mounted) setState(() => error = widget.doc.error);
  }

  Future<void> editPlacement(Json view) async {
    final doc = widget.doc;
    final placement = view['placement'] as Json;
    final revision = doc.inspection!['revision'] as String;
    final original = (view['rect'] as List).cast<int>();
    final fields = [for (final value in original) TextEditingController(text: value.toString())];
    const labels = ['X', 'Y', 'Width', 'Height'];
    try {
      final rect = await showDialog<List<int>>(
        context: context,
        builder: (c) => StatefulBuilder(
          builder: (c, update) {
            final values = fields.map((f) => int.tryParse(f.text)).toList();
            final next = values.every((v) => v != null) ? values.cast<int>() : null;
            return AlertDialog(
              title: Text('GPU placement: ${view['id']}'),
              content: Column(
                mainAxisSize: MainAxisSize.min,
                children: [
                  Text(
                    'Declared runtime bounds: ${placement['bounds']} · Minimum: ${placement['minSize']}',
                  ),
                  for (var i = 0; i < fields.length; i++)
                    TextField(
                      controller: fields[i],
                      enabled: i < 2 ? placement['move'] == true : placement['resize'] == true,
                      keyboardType: TextInputType.number,
                      decoration: InputDecoration(labelText: labels[i]),
                      onChanged: (_) => update(() {}),
                    ),
                ],
              ),
              actions: [
                TextButton(onPressed: () => Navigator.pop(c), child: const Text('Cancel')),
                FilledButton(
                  onPressed: next == null || next.toString() == original.toString()
                      ? null
                      : () => Navigator.pop(c, next),
                  child: const Text('Apply'),
                ),
              ],
            );
          },
        ),
      );
      if (rect == null || !mounted) return;
      await doc.editGpuPlacement(view, rect, revision);
      if (mounted) setState(() => error = doc.error);
    } finally {
      for (final c in fields) {
        c.dispose();
      }
    }
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: widget.doc,
    builder: (context, _) => AlertDialog(
      title: const Text('Foreign GPU integration'),
      content: SizedBox(
        width: 580,
        height: 420,
        child: Column(
          children: [
            const Text(
              'Import a plugin-owned GPU region catalogue. Captured PNG samples work offline. For live component output, explicitly connect a trusted local renderer that implements the JSON render contract. No imported code is executed.',
            ),
            TextButton(
              onPressed: widget.doc.busy ? null : importManifest,
              child: const Text('Import GPU catalogue folder'),
            ),
            TextField(
              controller: endpoint,
              decoration: const InputDecoration(
                labelText: 'Local render endpoint (optional)',
                hintText: 'http://127.0.0.1:8765/render',
              ),
            ),
            Row(
              children: [
                FilledButton(
                  onPressed: widget.doc.busy
                      ? null
                      : () {
                          try {
                            widget.doc.setGpuEndpoint(endpoint.text.trim());
                            widget.doc.setLivePreview(true);
                            setState(() => error = null);
                          } catch (e) {
                            setState(() => error = e.toString());
                          }
                        },
                  child: const Text('Enable local renderer'),
                ),
                TextButton(
                  onPressed: () {
                    endpoint.clear();
                    widget.doc.setGpuEndpoint('');
                    setState(() => error = null);
                  },
                  child: const Text('Use offline samples'),
                ),
              ],
            ),
            const Text(
              'Use Edit mode to drag or resize only regions with declared runtime placement support. Use Live preview to simulate parameters. Device compatibility must be verified.',
            ),
            Expanded(
              child: ListView(
                children: [
                  for (final view in widget.doc.gpuViews)
                    ListTile(
                      title: Text(view['id'].toString()),
                      subtitle: Text(
                        '${view['screen']} · ${view['rect']} · ${view['placement'] == null ? 'Fixed by runtime' : 'Runtime-declared placement'}',
                      ),
                      trailing: view['placement'] == null
                          ? const Icon(Icons.lock_outline)
                          : TextButton(
                              onPressed: widget.doc.busy ? null : () => editPlacement(view),
                              child: const Text('Edit bounds'),
                            ),
                    ),
                ],
              ),
            ),
            if (error != null) Text(error!),
          ],
        ),
      ),
      actions: [
        TextButton(
          onPressed: widget.doc.busy ? null : () => Navigator.pop(context),
          child: const Text('Close'),
        ),
      ],
    ),
  );
}

/// One in-flight request per visible region. State changes coalesce; no polling.
/// The request object is immutable and contains only explicitly declared values.
class ForeignGpuLayer extends StatefulWidget {
  const ForeignGpuLayer({super.key, required this.bridge, required this.request});
  final ToolBridge bridge;
  final Json request;
  @override
  State<ForeignGpuLayer> createState() => _ForeignGpuLayerState();
}

class _ForeignGpuLayerState extends State<ForeignGpuLayer> {
  static final queues = <Future<void>>[Future.value(), Future.value()];
  static int nextQueue = 0;
  Timer? timer;
  String? completed;
  Uint8List? pixels;
  String? error, fidelity;
  bool active = false;
  String get requestKey => jsonEncode(widget.request);

  @override
  void initState() {
    super.initState();
    schedule();
  }

  @override
  void didUpdateWidget(covariant ForeignGpuLayer oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (jsonEncode(oldWidget.request) != requestKey) {
      // Never display pixels from another document revision or view.
      if (oldWidget.request['revision'] != widget.request['revision'] ||
          oldWidget.request['view'] != widget.request['view'] ||
          oldWidget.request['endpoint'] != widget.request['endpoint']) {
        pixels = null;
        error = null;
        fidelity = null;
      }
      schedule();
    }
  }

  void schedule() {
    timer?.cancel();
    if (active || completed == requestKey) return;
    timer = Timer(const Duration(milliseconds: 150), render);
  }

  Future<void> render() async {
    if (!mounted || active) return;
    active = true;
    final queue = nextQueue++ % queues.length;
    final previous = queues[queue];
    final release = Completer<void>();
    queues[queue] = release.future;
    await previous;
    if (!mounted) {
      release.complete();
      return;
    }
    final request = widget.request;
    final id = jsonEncode(request);
    try {
      final result = await widget.bridge.call('renderGpuPreview', request) as Json;
      if (!mounted || id != requestKey) return;
      if (result['revision'] != request['revision'] || result['view'] != request['view']) {
        throw const BridgeException('Stale external GPU frame.');
      }
      setState(() {
        pixels = base64Decode(result['pngBase64'] as String);
        error = null;
        fidelity = result['fidelity'] as String?;
      });
    } catch (e) {
      if (mounted && id == requestKey) {
        setState(() {
          pixels = null;
          error = e.toString();
        });
      }
    } finally {
      release.complete();
      active = false;
      completed = id;
      if (mounted && id != requestKey) schedule();
    }
  }

  @override
  void dispose() {
    timer?.cancel();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => IgnorePointer(
    child: pixels != null
        ? Stack(
            fit: StackFit.expand,
            children: [
              Image.memory(pixels!, fit: BoxFit.fill, gaplessPlayback: true),
              if (fidelity == 'external-scaled-captured-sample')
                const Align(
                  alignment: Alignment.bottomLeft,
                  child: Text(
                    'Scaled capture',
                    style: TextStyle(fontSize: 10, backgroundColor: Colors.black54),
                  ),
                ),
              if (completed != requestKey)
                const Align(
                  alignment: Alignment.topRight,
                  child: Text(
                    'Updating…',
                    style: TextStyle(fontSize: 10, backgroundColor: Colors.black54),
                  ),
                ),
            ],
          )
        : DecoratedBox(
            decoration: BoxDecoration(
              color: Colors.black54,
              border: Border.all(color: Colors.blueGrey),
            ),
            child: Center(
              child: Text(
                error ?? 'GPU preview…',
                maxLines: 3,
                overflow: TextOverflow.ellipsis,
                style: const TextStyle(fontSize: 10),
              ),
            ),
          ),
  );
}
