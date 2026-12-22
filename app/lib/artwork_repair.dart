// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';

import 'platform/store_image.dart';

import 'dart:typed_data';

import 'package:file_picker/file_picker.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import 'ai_provider.dart';
import 'ai_settings.dart';
import 'image_candidate.dart';
import 'tool_bridge.dart';

class ArtworkRepair extends StatefulWidget {
  const ArtworkRepair({
    super.key,
    required this.bridge,
    required this.source,
    required this.plan,
    this.budget,
  });
  final AiBudget? budget;
  final ToolBridge bridge;
  final String source;
  final Json plan;
  @override
  State<ArtworkRepair> createState() => _ArtworkRepairState();
}

class _ArtworkRepairState extends State<ArtworkRepair> {
  final url = TextEditingController(text: 'http://127.0.0.1:7860');
  final model = TextEditingController();
  final key = TextEditingController();
  final cloudKeys = {
    for (final service in CloudAi.values.where((s) => s.supportsImages))
      service: TextEditingController(),
  };
  CloudAi? cloud = CloudAi.openai;
  @override
  void initState() {
    super.initState();
    restoreProfile();
  }

  Future<void> restoreProfile() async {
    setState(() => busy = true);
    try {
      final profile = await AiSettings.load();
      if (!mounted || profile == null) return;
      setState(() {
        widget.budget?.restoreLimits(profile);
        final selected = CloudAi.fromName(profile['cloud']);
        // Claude is not an image generator; keep the visible default until selected explicitly.
        if (selected == null || selected.supportsImages) cloud = selected;
        for (final e in cloudKeys.entries) {
          e.value.text = (profile['cloudKeys'] as Json? ?? {})[e.key.name] as String? ?? '';
        }
        url.text = profile['imageUrl'] as String? ?? url.text;
        model.text = profile['imageModel'] as String? ?? model.text;
        key.text = profile['imageKey'] as String? ?? key.text;
        webUi = profile['webUi'] as bool? ?? webUi;
      });
    } catch (_) {
      if (mounted) {
        setState(() => error = 'Secure profile unavailable. Enter the key for this session.');
      }
    } finally {
      if (mounted) setState(() => busy = false);
    }
  }

  Future<void> saveKey() async {
    final service = cloud;
    if (service == null) return;
    setState(() => busy = true);
    try {
      await AiSettings.saveCloudKey(service.name, cloudKeys[service]!.text);
      if (mounted) setState(() => error = null);
    } catch (e) {
      if (mounted) {
        setState(
          () => error = e is BridgeException ? e.message : 'Could not save API key securely.',
        );
      }
    } finally {
      if (mounted) setState(() => busy = false);
    }
  }

  final style = TextEditingController(
    text: 'Clean tactile synthesizer hardware, restrained contrast, coherent materials',
  );
  final Map<String, Json> replacements = {};
  final Map<String, Uint8List> previews = {};
  bool webUi = true, busy = false;
  String? error, staged, assetRoot;
  AiProvider? active;
  int generation = 0;
  List<Json> get slots => (widget.plan['slots'] as List).cast<Json>();

  @override
  void dispose() {
    active?.cancel();
    for (final c in [url, model, key, style, ...cloudKeys.values]) {
      c.dispose();
    }
    super.dispose();
  }

  Future<void> store(Json slot, Uint8List input, {required bool manual, int? requestId}) async {
    final image = await normalizeArtwork(input);
    if (image.bytes.length > 16 * 1024 * 1024) {
      throw const BridgeException('Candidate exceeds image budget.');
    }
    if (!mounted || (requestId != null && requestId != generation)) return;
    final path = slot['path'] as String;
    final png = base64Encode(image.bytes);
    final total = replacements.entries
        .where((e) => e.key != path)
        .fold<int>(png.length, (n, e) => n + (e.value['png'] as String).length);
    if (total > 64 * 1024 * 1024) throw const BridgeException('Repair batch exceeds budget.');
    setState(() {
      staged = null;
      assetRoot = null;
      replacements[path] = {
        'path': path,
        'png': png,
        'manual': manual,
        'width': manual ? image.width : slot['width'],
        'height': manual ? image.height : slot['height'],
      };
      previews[path] = image.bytes;
    });
  }

  Future<void> generate() async {
    final pending = slots
        .where((s) => s['automatic'] == true && !replacements.containsKey(s['path']))
        .toList();
    if (pending.isEmpty || busy) return;
    final id = ++generation;
    final service = cloud;
    final provider = service == null
        ? AiProvider(url.text, model.text, key.text, budget: widget.budget)
        : service.image(cloudKeys[service]!.text, budget: widget.budget);
    setState(() {
      busy = true;
      error = null;
      active = provider;
    });
    try {
      for (final slot in pending) {
        final bytes = await provider.image(
          '${style.text}. Original static UI artwork for ${slot['path']}. Role: ${slot['usages']}. Size ${slot['width']} by ${slot['height']}. No text, no baked controls, no fake graph.',
          webUi: service == null && webUi,
        );
        if (!mounted || id != generation) return;
        await store(slot, bytes, manual: false, requestId: id);
        if (!mounted || id != generation) return;
      }
    } catch (e) {
      if (mounted && id == generation) {
        setState(() => error = e is BridgeException ? e.message : 'Image generation failed.');
      }
    } finally {
      if (mounted && id == generation) {
        setState(() {
          busy = false;
          active = null;
        });
      }
    }
  }

  void cancelGeneration() {
    generation++;
    active?.cancel();
    setState(() {
      busy = false;
      active = null;
      error = 'Cancelled. Completed candidates are kept.';
    });
  }

  void previewImage(Json slot) {
    final path = slot['path'] as String;
    final image = assetRoot != null
        ? StoreImage(p.posix.join(assetRoot!, path), fit: BoxFit.contain)
        : Image.memory(previews[path]!, fit: BoxFit.contain);
    showDialog<void>(
      context: context,
      builder: (c) => AlertDialog(
        title: Text(path),
        content: SizedBox(width: 700, height: 460, child: InteractiveViewer(child: image)),
        actions: [TextButton(onPressed: () => Navigator.pop(c), child: const Text('Close'))],
      ),
    );
  }

  Future<void> pick(Json slot) async {
    final file = await FilePicker.platform.pickFiles(
      type: FileType.custom,
      allowedExtensions: ['png', 'jpg', 'jpeg', 'bmp', 'gif', 'webp'],
    );
    final path = file?.files.single.path;
    if (path == null || !mounted) return;
    setState(() {
      busy = true;
      error = null;
    });
    try {
      final source = File(path);
      if (await source.length() > 16 * 1024 * 1024) {
        throw const BridgeException('File exceeds image budget.');
      }
      await store(slot, await source.readAsBytes(), manual: true);
    } catch (e) {
      if (mounted) setState(() => error = e.toString());
    } finally {
      if (mounted) setState(() => busy = false);
    }
  }

  Future<void> apply() async {
    setState(() {
      busy = true;
      error = null;
    });
    try {
      final parent = await Directory.systemTemp.createTemp('studio-repair-');
      final output = p.join(parent.path, 'repaired');
      final result = await widget.bridge.call('repairArtwork', {
        'adapter': 'generic',
        'source': widget.source,
        'output': output,
        'revision': widget.plan['revision'],
        'replacements': replacements.values.toList(),
      }) as Json;
      if (mounted) {
        setState(() {
          staged = result['output'] as String;
          assetRoot = result['assetRoot'] as String;
          busy = false;
        });
      }
    } catch (e) {
      if (mounted) {
        setState(() {
          busy = false;
          error = e.toString();
        });
      }
    }
  }

  @override
  Widget build(BuildContext context) {
    final auto = slots
        .where((s) => s['automatic'] == true && !replacements.containsKey(s['path']))
        .length;
    return AlertDialog(
      title: const Text('Repair missing artwork'),
      content: SizedBox(
        width: 760,
        height: 590,
        child: Column(
          children: [
            const Text(
              'Generate missing static assets from the layout, or supply the original state-dependent bitmap. Review each candidate. Source files remain unchanged.',
            ),
            Row(
              children: [
                DropdownButton<String>(
                  value: cloud?.name ?? 'local',
                  onChanged: busy ? null : (v) => setState(() => cloud = CloudAi.fromName(v)),
                  items: [
                    for (final service in cloudKeys.keys)
                      DropdownMenuItem(value: service.name, child: Text(service.label)),
                    const DropdownMenuItem(value: 'local', child: Text('Local / advanced')),
                  ],
                ),
                if (cloud != null) ...[
                  Expanded(
                    child: TextField(
                      controller: cloudKeys[cloud],
                      enabled: !busy,
                      obscureText: true,
                      decoration: InputDecoration(labelText: '${cloud!.label} API key'),
                    ),
                  ),
                  TextButton(onPressed: busy ? null : saveKey, child: const Text('Save key')),
                ],
              ],
            ),
            if (cloud == null) ...[
              Row(
                children: [
                  Expanded(
                    child: TextField(
                      controller: url,
                      enabled: !busy,
                      decoration: const InputDecoration(labelText: 'Image endpoint'),
                    ),
                  ),
                  Expanded(
                    child: TextField(
                      controller: model,
                      enabled: !busy,
                      decoration: const InputDecoration(labelText: 'Model ID'),
                    ),
                  ),
                  Expanded(
                    child: TextField(
                      controller: key,
                      enabled: !busy,
                      obscureText: true,
                      decoration: const InputDecoration(labelText: 'API key (optional)'),
                    ),
                  ),
                ],
              ),
              DropdownButton<bool>(
                value: webUi,
                items: const [
                  DropdownMenuItem(value: true, child: Text('WebUI')),
                  DropdownMenuItem(value: false, child: Text('OpenAI-compatible')),
                ],
                onChanged: busy
                    ? null
                    : (v) => setState(() {
                        webUi = v!;
                        url.text = webUi ? 'http://127.0.0.1:7860' : 'http://127.0.0.1:7860/v1';
                      }),
              ),
            ],
            TextField(
              controller: style,
              enabled: !busy,
              decoration: const InputDecoration(labelText: 'Design style'),
            ),
            FilledButton(
              onPressed: busy || auto == 0 ? null : generate,
              child: Text('Generate $auto missing static images'),
            ),
            Expanded(
              child: ListView(
                children: [
                  for (final slot in slots)
                    ListTile(
                      leading: assetRoot != null
                          ? SizedBox(
                              width: 96,
                              height: 70,
                              child: StoreImage(
                                p.posix.join(assetRoot!, slot['path'] as String),
                                fit: BoxFit.contain,
                              ),
                            )
                          : previews.containsKey(slot['path'])
                          ? SizedBox(
                              width: 64,
                              height: 48,
                              child: Image.memory(previews[slot['path']]!, fit: BoxFit.contain),
                            )
                          : const Icon(Icons.image_not_supported),
                      onTap: previews.containsKey(slot['path']) ? () => previewImage(slot) : null,
                      title: Text(slot['path'].toString()),
                      subtitle: Text(
                        slot['automatic'] == true
                            ? 'Proposed ${slot['width']} × ${slot['height']}'
                            : 'Original artwork required: state-dependent or ambiguous slot',
                      ),
                      trailing: TextButton(
                        onPressed: busy || slot['raster'] != true ? null : () => pick(slot),
                        child: const Text('Import image'),
                      ),
                    ),
                ],
              ),
            ),
            Text(
              staged == null
                  ? '${replacements.length}/${slots.length} ready'
                  : 'Validated staged repair. Review the final normalized images before opening.',
            ),
            if (error != null) Text(error!),
          ],
        ),
      ),
      actions: [
        if (active != null)
          TextButton(onPressed: cancelGeneration, child: const Text('Cancel generation')),
        TextButton(
          onPressed: busy ? null : () => Navigator.pop(context),
          child: const Text('Cancel'),
        ),
        FilledButton(
          onPressed: busy || replacements.length != slots.length
              ? null
              : staged == null
              ? apply
              : () => Navigator.pop(context, staged),
          child: Text(staged == null ? 'Stage repair and preview' : 'Approve repair and open'),
        ),
      ],
    );
  }
}
