// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async' show unawaited;

import 'package:material_ui/material_ui.dart';

import '../../core/scene/scene.dart';
import '../../scene/scene_layers.dart';

/// One page of a scene, at the aspect ratio of the MPC screen. [gesture] moves or scales one element while the
/// pointer is down; [overlay] is painted on top in canvas pixels.
class SceneView extends StatefulWidget {
  const SceneView({
    super.key,
    required this.scene,
    this.page = 0,
    this.values = const {},
    this.texts = const {},
    this.gesture,
    this.overlay,
  });

  final Scene scene;
  final int page;
  final Map<String, double> values;
  final Map<String, String> texts;
  final ({String id, Offset offset, double scale})? gesture;
  final void Function(Canvas canvas)? overlay;

  @override
  State<SceneView> createState() => _SceneViewState();
}

class _SceneViewState extends State<SceneView> {
  final _layers = SceneLayers();
  int _revision = 0;
  bool _recording = false, _again = false, _ready = false;
  Object? _error;

  @override
  void initState() {
    super.initState();
    unawaited(_record());
  }

  @override
  void didUpdateWidget(SceneView old) {
    super.didUpdateWidget(old);
    if (!identical(old.scene, widget.scene) ||
        old.page != widget.page ||
        !identical(old.values, widget.values)) {
      unawaited(_record());
    }
  }

  // One recording at a time: the newest request wins.
  Future<void> _record() async {
    if (_recording) {
      _again = true;
      return;
    }
    _recording = true;
    do {
      _again = false;
      try {
        await _layers.update(widget.scene, widget.page, values: widget.values, texts: widget.texts);
        _error = null;
      } catch (error) {
        _error = error;
      }
    } while (_again && mounted);
    _recording = false;
    if (!mounted) return;
    setState(() {
      _ready = true;
      _revision++;
    });
  }

  @override
  Widget build(BuildContext context) => AspectRatio(
    aspectRatio: widget.scene.width / widget.scene.height,
    child: _error != null
        ? Center(child: Text('Could not draw the skin: $_error'))
        : !_ready
        ? const Center(child: CircularProgressIndicator())
        : RepaintBoundary(child: CustomPaint(painter: _ScenePainter(widget, _layers, _revision))),
  );
}

class _ScenePainter extends CustomPainter {
  _ScenePainter(this.view, this.layers, this.revision);
  final SceneView view;
  final SceneLayers layers;
  final int revision;

  @override
  void paint(Canvas canvas, Size size) {
    canvas.scale(size.width / view.scene.width);
    final gesture = view.gesture;
    layers.paint(
      canvas,
      view.scene,
      view.page,
      element: gesture?.id,
      offset: gesture?.offset ?? Offset.zero,
      scale: gesture?.scale ?? 1,
    );
    view.overlay?.call(canvas);
  }

  @override
  bool shouldRepaint(_ScenePainter old) =>
      old.revision != revision || old.view.gesture != view.gesture || old.view != view;
}
