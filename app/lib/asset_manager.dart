// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';

import 'platform/skin_store_default.dart';
import 'platform/store_image.dart';

import 'dart:typed_data';

import 'package:material_ui/material_ui.dart';
import 'package:file_picker/file_picker.dart';
import 'package:path/path.dart' as p;

import 'document.dart';
import 'image_candidate.dart';
import 'studio_theme.dart';
import 'tool_bridge.dart';
import 'widgets/studio_chrome.dart';

class AssetManager extends StatefulWidget {
  const AssetManager({super.key, required this.doc});
  final StudioDocument doc;
  @override
  State<AssetManager> createState() => _AssetManagerState();
}

class _AssetManagerState extends State<AssetManager> {
  List<Json> slots = [];
  Json? selected;
  Uint8List? candidate;
  String? error;
  String query = '';
  bool busy = true;
  late final String revision = widget.doc.inspection!['revision'] as String;
  @override
  void initState() {
    super.initState();
    load();
  }

  Future<void> load() async {
    try {
      final result = await widget.doc.bridge.call('assetCatalogue', {
        'source': widget.doc.source,
        'adapter': 'generic',
      }) as Json;
      if (result['revision'] != revision) throw const BridgeException('Asset catalogue changed.');
      if (mounted) setState(() => slots = (result['slots'] as List).cast<Json>());
    } catch (e) {
      if (mounted) setState(() => error = e.toString());
    } finally {
      if (mounted) setState(() => busy = false);
    }
  }

  Future<void> choose({bool strip = false}) async {
    final slot = selected!;
    setState(() {
      busy = true;
      error = null;
    });
    try {
      final files = await FilePicker.platform.pickFiles(
        type: FileType.custom,
        allowedExtensions: ['png', 'jpeg', 'jpg', 'webp'],
        allowMultiple: strip,
      );
      if (files == null || !mounted) return;
      final paths = files.files.map((f) => f.path).whereType<String>().toList()
        ..sort((a, b) => p.basename(a).compareTo(p.basename(b)));
      setState(() => candidate = null);
      if (paths.length != files.files.length || paths.isEmpty) {
        throw const BridgeException('Choose local image files.');
      }
      final expected = slot['frames'];
      if (strip && expected is int && paths.length != expected) {
        throw BridgeException('Select exactly $expected frames.');
      }
      if (strip) {
        final yes = await showDialog<bool>(
          context: context,
          builder: (c) {
            final tokens = c.studio;
            return StudioModal(
              title: 'Confirm frame order',
              titleIcon: Icons.burst_mode_outlined,
              width: 420,
              height: 380,
              onClose: () => Navigator.pop(c, false),
              footer: Row(
                mainAxisAlignment: MainAxisAlignment.end,
                children: [
                  TextButton(onPressed: () => Navigator.pop(c, false), child: const Text('Cancel')),
                  SizedBox(width: tokens.spaceSm),
                  FilledButton(
                    onPressed: () => Navigator.pop(c, true),
                    child: const Text('Assemble'),
                  ),
                ],
              ),
              child: ListView(
                children: [
                  for (final f in paths)
                    Padding(
                      padding: EdgeInsets.symmetric(vertical: tokens.spaceXs / 2),
                      child: Text(p.basename(f), style: tokens.mono),
                    ),
                ],
              ),
            );
          },
        );
        if (yes != true || !mounted) return;
      }
      final frames = <String>[];
      Uint8List? image;
      var size = 0;
      for (final path in paths) {
        final data = await appStore.read(path);
        if (data == null) throw BridgeException('Could not read ${p.basename(path)}.');
        if (data.length > 16 * 1024 * 1024) {
          throw const BridgeException('Each image must be 16 MB or smaller.');
        }
        image = (await normalizeArtwork(data)).bytes;
        if (strip) {
          final encoded = base64Encode(image);
          size += encoded.length;
          if (size > 64 * 1024 * 1024) throw const BridgeException('Frame budget exceeded.');
          frames.add(encoded);
        }
      }
      if (strip) {
        final result = await widget.doc.bridge.call('assembleFilmstrip', {
          'source': widget.doc.source,
          'adapter': 'generic',
          'revision': revision,
          'path': slot['path'],
          'frames': frames,
        }) as Json;
        image = base64Decode(result['pngBase64'] as String);
      }
      if (mounted) setState(() => candidate = image);
    } catch (e) {
      if (mounted) setState(() => error = e.toString());
    } finally {
      if (mounted) setState(() => busy = false);
    }
  }

  Future<void> apply() async {
    if (candidate == null) return;
    setState(() => busy = true);
    try {
      final draft = await widget.doc.prepareArtwork(revision, [
        {'path': selected!['path'], 'png': base64Encode(candidate!)},
      ]);
      await widget.doc.approveAiDraft(draft);
      if (!mounted) return;
      if (widget.doc.error != null) throw BridgeException(widget.doc.error!);
      Navigator.pop(context);
    } catch (e) {
      if (mounted) {
        setState(() {
          error = e.toString();
          busy = false;
        });
      }
    }
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return StudioModal(
      title: 'Asset manager',
      titleIcon: Icons.perm_media_outlined,
      width: 820,
      height: 580,
      canClose: !busy,
      footer: Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          TextButton(
            onPressed: busy ? null : () => Navigator.pop(context),
            child: const Text('Close'),
          ),
          SizedBox(width: tokens.spaceSm),
          FilledButton(
            onPressed: busy || candidate == null ? null : apply,
            child: const Text('Approve replacement'),
          ),
        ],
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Text(
            'Replacements keep the original dimensions and transparency mask. Filmstrip frames are sorted by filename.',
            style: tokens.caption,
          ),
          SizedBox(height: tokens.spaceSm),
          TextField(
            onChanged: (v) => setState(() => query = v.toLowerCase()),
            decoration: const InputDecoration(labelText: 'Filter asset or usage'),
          ),
          SizedBox(height: tokens.spaceSm),
          Expanded(
            child: Row(
              children: [
                Expanded(
                  child: ListView(
                    children: [
                      for (final slot in slots.where(
                        (s) => s.toString().toLowerCase().contains(query),
                      ))
                        ListTile(
                          selected: selected == slot,
                          title: Text(slot['path'].toString()),
                          subtitle: Text(
                            '${slot['width']} × ${slot['height']} · ${slot['frames'] ?? 'static'}',
                          ),
                          onTap: busy
                              ? null
                              : () => setState(() {
                                  selected = slot;
                                  candidate = null;
                                  error = null;
                                }),
                        ),
                    ],
                  ),
                ),
                if (selected != null)
                  Expanded(
                    child: Column(
                      children: [
                        Expanded(
                          child: InteractiveViewer(
                            child: StoreImage(
                              p.posix.join(
                                widget.doc.projection!['assetRoot'] as String,
                                selected!['path'] as String,
                              ),
                              fit: BoxFit.contain,
                            ),
                          ),
                        ),
                        if (candidate != null)
                          Expanded(
                            child: InteractiveViewer(
                              child: Image.memory(candidate!, fit: BoxFit.contain),
                            ),
                          ),
                        Wrap(
                          spacing: tokens.spaceSm,
                          children: [
                            TextButton(
                              onPressed: busy ? null : () => choose(),
                              child: const Text('Import replacement'),
                            ),
                            if (selected!['frames'] != null)
                              TextButton(
                                onPressed: busy ? null : () => choose(strip: true),
                                child: const Text('Assemble filmstrip'),
                              ),
                          ],
                        ),
                      ],
                    ),
                  ),
              ],
            ),
          ),
          if (busy) const LinearProgressIndicator(),
          if (error != null) ...[
            SizedBox(height: tokens.spaceXs),
            Text(error!, style: tokens.caption.copyWith(color: tokens.danger)),
          ],
        ],
      ),
    );
  }
}
