// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The element kit of the scene editor: every part drawn as it will look on this skin, and the parameter a new
// control drives.

import 'dart:async' show unawaited;
import 'dart:convert';
import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

import '../../core/scene/scene.dart';
import '../../core/scene/scene_insert.dart';
import '../../scene/scene_layers.dart';
import '../../studio_theme.dart';

String sceneKindName(String kind) => switch (kind) {
  'vu' => 'VU meter',
  'slots' => 'Vent slots',
  'section' => 'Section title',
  _ => '${kind[0].toUpperCase()}${kind.substring(1)}',
};

/// One piece of the kit; [material] only applies to plates.
typedef ScenePart = ({String kind, String material});

/// The kit as a grid of previews. Returns the picked part, or null.
Future<ScenePart?> showSceneLibrary(BuildContext context, Scene scene, String schema) {
  final parts = <ScenePart>[
    for (final kind in sceneKinds)
      if (kind == 'plate')
        for (final material in sceneMaterials) (kind: kind, material: material)
      else
        (kind: kind, material: sceneMaterials.first),
  ];
  return showDialog<ScenePart>(
    context: context,
    builder: (c) => AlertDialog(
      title: const Text('Library'),
      content: SizedBox(
        width: 640,
        height: 480,
        child: GridView.builder(
          gridDelegate: const SliverGridDelegateWithMaxCrossAxisExtent(
            maxCrossAxisExtent: 160,
            mainAxisExtent: 140,
            crossAxisSpacing: 8,
            mainAxisSpacing: 8,
          ),
          itemCount: parts.length,
          itemBuilder: (_, index) {
            final part = parts[index];
            final name = part.kind == 'plate'
                ? 'Plate · ${part.material}'
                : sceneKindName(part.kind);
            return OutlinedButton(
              style: OutlinedButton.styleFrom(padding: const EdgeInsets.all(8)),
              onPressed: () => Navigator.pop(c, part),
              child: Column(
                children: [
                  Expanded(
                    child: _Preview(scene: scene, schema: schema, part: part),
                  ),
                  const SizedBox(height: 6),
                  Text(name, maxLines: 1, overflow: TextOverflow.ellipsis),
                ],
              ),
            );
          },
        ),
      ),
      actions: [TextButton(onPressed: () => Navigator.pop(c), child: const Text('Close'))],
    ),
  );
}

class _Preview extends StatefulWidget {
  const _Preview({required this.scene, required this.schema, required this.part});

  final Scene scene;
  final String schema;
  final ScenePart part;

  @override
  State<_Preview> createState() => _PreviewState();
}

class _PreviewState extends State<_Preview> {
  final _layers = SceneLayers();
  Scene? _sample;

  @override
  void initState() {
    super.initState();
    unawaited(_record());
  }

  /// A scene of this skin's colours and styles that holds only the part.
  Future<void> _record() async {
    final source = jsonDecode(jsonEncode(widget.scene.source)) as Map<String, dynamic>;
    (source['canvas'] as Map)['vignette'] = 0;
    const parameter = SceneParameter('sample', 0, 'Level', .6, '60 %');
    source['parameters'] = [
      {'id': parameter.id, 'index': 0, 'name': parameter.name, 'preview': parameter.preview},
    ];
    source['pages'] = [
      {'name': 'Sample', 'elements': <Object>[]},
    ];
    insertElement(
      source,
      0,
      widget.part.kind,
      parameter: sceneKindNeedsParameter(widget.part.kind) ? parameter : null,
      material: widget.part.material,
    );
    final sample = Scene.parse(jsonEncode(source), widget.schema);
    await _layers.update(sample, 0);
    if (mounted) setState(() => _sample = sample);
  }

  @override
  Widget build(BuildContext context) => _sample == null
      ? const SizedBox.expand()
      : ClipRRect(
          borderRadius: BorderRadius.circular(6),
          child: CustomPaint(size: Size.infinite, painter: _PreviewPainter(_sample!, _layers)),
        );
}

class _PreviewPainter extends CustomPainter {
  _PreviewPainter(this.scene, this.layers);
  final Scene scene;
  final SceneLayers layers;

  @override
  void paint(Canvas canvas, Size size) {
    final b = scene.pages.first.elements.single.bounds;
    // Labels and shadows reach past the element's own area.
    final area = Rect.fromLTWH(b.x, b.y, b.width, b.height).inflate(28);
    final scale = math.min(size.width / area.width, size.height / area.height);
    canvas.drawRect(Offset.zero & size, Paint()..color = Color(scene.background));
    canvas.translate(size.width / 2, size.height / 2);
    canvas.scale(scale);
    canvas.translate(-area.center.dx, -area.center.dy);
    layers.paint(canvas, scene, 0);
  }

  @override
  bool shouldRepaint(_PreviewPainter old) => old.scene != scene;
}

/// Asks which parameter a new control drives. Those already on the page are marked and listed last.
Future<SceneParameter?> showSceneParameterPicker(
  BuildContext context,
  Scene scene,
  Set<String> used,
) => showDialog<SceneParameter>(
  context: context,
  builder: (_) => _ParameterPicker(parameters: scene.parameters.values.toList(), used: used),
);

class _ParameterPicker extends StatefulWidget {
  const _ParameterPicker({required this.parameters, required this.used});

  final List<SceneParameter> parameters;
  final Set<String> used;

  @override
  State<_ParameterPicker> createState() => _ParameterPickerState();
}

class _ParameterPickerState extends State<_ParameterPicker> {
  String _search = '';

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final found = widget.parameters
        .where((p) => p.name.toLowerCase().contains(_search.toLowerCase()))
        .toList();
    final rows = [
      ...found.where((p) => !widget.used.contains(p.id)),
      ...found.where((p) => widget.used.contains(p.id)),
    ];
    return AlertDialog(
      title: const Text('Which parameter?'),
      content: SizedBox(
        width: 360,
        height: 420,
        child: Column(
          children: [
            TextField(
              autofocus: true,
              decoration: const InputDecoration(hintText: 'Search parameters'),
              onChanged: (value) => setState(() => _search = value.trim()),
            ),
            const SizedBox(height: 8),
            Expanded(
              child: rows.isEmpty
                  ? Center(child: Text('No parameter found.', style: tokens.body))
                  : ListView.builder(
                      itemCount: rows.length,
                      itemBuilder: (_, index) {
                        final p = rows[index];
                        return ListTile(
                          dense: true,
                          title: Text(p.name),
                          subtitle: widget.used.contains(p.id)
                              ? const Text('Already on this screen')
                              : null,
                          onTap: () => Navigator.pop(context, p),
                        );
                      },
                    ),
            ),
          ],
        ),
      ),
      actions: [TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel'))],
    );
  }
}
