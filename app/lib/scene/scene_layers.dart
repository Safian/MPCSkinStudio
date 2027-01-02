// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The editor's drawing of a scene: one cached picture per element, so that moving an element redraws nothing and
// changing one re-records only that one. The MPC files are still made by scene_renderer.dart.
import 'dart:convert';
import 'dart:typed_data';
import 'dart:ui' as ui;

import '../core/scene/scene.dart';
import '../core/scene/scene_skin.dart';
import 'scene_elements.dart';

/// The point an element's picture is recorded at; a move only changes this.
ui.Offset sceneAnchor(SceneElement e) {
  if (e.data['center'] != null) {
    final (x, y) = e.center;
    return ui.Offset(x, y);
  }
  if (e.data['rect'] != null) return ui.Offset(e.rect.x, e.rect.y);
  final first = (e.data['points'] as List).first as List;
  return ui.Offset((first[0] as num).toDouble(), (first[1] as num).toDouble());
}

class _Layer {
  _Layer(this.key, this.origin, this.decoration, this.moving, this.movingKey);
  final String key, movingKey;
  final ui.Offset origin;
  final ui.Picture decoration;
  final ui.Picture? moving;
}

class SceneLayers {
  final _layers = <String, _Layer>{};

  /// Records what changed since the last call. [values] overrides the preview values by parameter id and
  /// [texts] the value labels.
  Future<void> update(
    Scene scene,
    int page, {
    Map<String, double> values = const {},
    Map<String, String> texts = const {},
  }) async {
    final accent = ui.Color(scene.role('accent', 0xffffaa3c));
    final palette = jsonEncode(scene.source['palette']);
    for (final e in scene.pages[page].elements) {
      final anchor = sceneAnchor(e);
      final data = {...e.data}..remove('center');
      if (data['rect'] case final List rect) data['rect'] = [rect[2], rect[3]];
      if (data['points'] case final List points) {
        data['points'] = [
          for (final p in points) [(p[0] as num) - anchor.dx, (p[1] as num) - anchor.dy],
        ];
      }
      data.remove('qlink');
      final key = '${jsonEncode(data)}$palette';
      final parameter = scene.parameters[e.data['param']];
      final value = parameter == null ? 0.0 : values[parameter.id] ?? parameter.preview;
      final text = parameter == null ? '' : texts[parameter.id] ?? parameter.previewText;
      final movingKey = '$key|$value|$text';
      final old = _layers[e.id];
      if (old != null && old.key == key && old.movingKey == movingKey) continue;

      final ui.Picture decoration;
      final ui.Offset origin;
      if (old != null && old.key == key) {
        decoration = old.decoration;
        origin = old.origin;
      } else {
        final recorder = ui.PictureRecorder();
        await drawDecoration(ui.Canvas(recorder), scene, e);
        decoration = recorder.endRecording();
        origin = anchor;
      }
      // The moving part is recorded at the same origin as the decoration, so one translation places both.
      final recorder = ui.PictureRecorder();
      final canvas = ui.Canvas(recorder)..translate(origin.dx - anchor.dx, origin.dy - anchor.dy);
      final moved = await _moving(canvas, e, value, text, accent);
      final picture = recorder.endRecording();
      _layers[e.id] = _Layer(key, origin, decoration, moved ? picture : null, movingKey);
    }
  }

  Future<bool> _moving(
    ui.Canvas canvas,
    SceneElement e,
    double value,
    String text,
    ui.Color accent,
  ) async {
    int frame(int count) => (value * (count - 1)).round();
    switch (e.kind) {
      case 'knob':
        final size = e.number('size').round(), frames = e.number('frames').round();
        final painter = await knobPainter(size.toDouble(), frames, accent, knobImage(e));
        final (x, y) = e.center;
        canvas.save();
        canvas.translate(x - size / 2, y - size / 2);
        painter(canvas, frame(frames));
        canvas.restore();
        if (e.data['valueText'] == true) {
          sceneText(canvas, text, x, y + size / 2 + 5, 18, accent);
        }
      case 'reel':
        final painter = await reelPainter(e.number('radius'), e.number('tapeRadius'), e.id);
        canvas.translate(e.bounds.x, e.bounds.y);
        painter(canvas, frame(reelFrames));
      case 'vu':
        final r = e.rect;
        canvas.translate(r.x + (r.width - needleSize.width) / 2, r.y + 12);
        canvas.clipRect(
          ui.Rect.fromLTWH(0, 0, needleSize.width.toDouble(), needleSize.height.toDouble()),
        );
        needlePainter(canvas, frame(needleFrames));
      case 'key':
        final painter = await keyPainter(e, accent);
        final radio = e.data['radio'] as Map?;
        final on = radio == null
            ? value >= .5
            : (value * ((radio['count'] as int) - 1)).round() == radio['index'];
        canvas.translate(e.rect.x, e.rect.y);
        painter(canvas, on ? 1 : 0);
      default:
        return false;
    }
    return true;
  }

  /// Draws the page in canvas pixels. [element] is shown moved by [offset] and scaled by [scale] around its
  /// anchor while a gesture is running.
  void paint(
    ui.Canvas canvas,
    Scene scene,
    int page, {
    String? element,
    ui.Offset offset = ui.Offset.zero,
    double scale = 1,
  }) {
    final full = ui.Rect.fromLTWH(0, 0, scene.width.toDouble(), scene.height.toDouble());
    canvas.save();
    canvas.clipRect(full);
    canvas.drawRect(full, ui.Paint()..color = ui.Color(scene.background));
    final elements = scene.pages[page].elements;
    void draw(SceneElement e, ui.Picture? picture) {
      final layer = _layers[e.id];
      if (layer == null || picture == null) return;
      final anchor = sceneAnchor(e);
      canvas.save();
      if (e.id == element) {
        canvas.translate(anchor.dx + offset.dx, anchor.dy + offset.dy);
        canvas.scale(scale);
        canvas.translate(-anchor.dx, -anchor.dy);
      }
      canvas.translate(anchor.dx - layer.origin.dx, anchor.dy - layer.origin.dy);
      canvas.drawPicture(picture);
      canvas.restore();
    }

    for (final e in elements) {
      draw(e, _layers[e.id]?.decoration);
    }
    _vignette(canvas, scene, full);
    for (final e in elements) {
      draw(e, _layers[e.id]?.moving);
    }
    canvas.restore();
  }

  /// The same falloff the renderer bakes into the background.
  void _vignette(ui.Canvas canvas, Scene scene, ui.Rect full) {
    final edge = (255 * (1 - scene.vignette)).round();
    final stretch = scene.width / scene.height;
    final matrix = Float64List(16)
      ..[0] = stretch
      ..[5] = 1
      ..[10] = 1
      ..[12] = full.center.dx * (1 - stretch)
      ..[15] = 1;
    canvas.drawRect(
      full,
      ui.Paint()
        ..blendMode = ui.BlendMode.multiply
        ..shader = ui.Gradient.radial(
          full.center,
          scene.height * 2 / 3,
          [const ui.Color(0xffffffff), ui.Color.fromARGB(255, edge, edge, edge)],
          null,
          ui.TileMode.clamp,
          matrix,
        ),
    );
  }
}
