// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The element kit: how each scene element looks, as decoration of the background and as a moving part.
// All coordinates are canvas pixels; the caller sets the supersampling transform.
import 'dart:math' as math;
import 'dart:ui' as ui;

import '../core/scene/scene.dart';
import 'scene_pixels.dart';

const sceneSupersampling = 2;
const _scale = sceneSupersampling;
const sceneFont = 'Titillium Web';

ui.Color _black(int alpha) => ui.Color.fromARGB(alpha, 0, 0, 0);
ui.Color _rgb(int r, int g, int b, [int a = 255]) => ui.Color.fromARGB(a, r, g, b);
ui.Rect _circle(double x, double y, double r) =>
    ui.Rect.fromCircle(center: ui.Offset(x, y), radius: r);
ui.Offset _polar(double x, double y, double angle, double r) =>
    ui.Offset(x + math.cos(angle) * r, y + math.sin(angle) * r);
double _radians(double degrees) => degrees * math.pi / 180;

ui.Paint _fill(ui.Color color, [double blur = 0]) => ui.Paint()
  ..color = color
  ..maskFilter = blur > 0 ? ui.MaskFilter.blur(ui.BlurStyle.normal, blur) : null;

ui.Paint _stroke(ui.Color color, double width) => ui.Paint()
  ..color = color
  ..style = ui.PaintingStyle.stroke
  ..strokeWidth = width;

void _image(ui.Canvas canvas, ui.Image image, ui.Rect target) => canvas.drawImageRect(
  image,
  ui.Rect.fromLTWH(0, 0, image.width.toDouble(), image.height.toDouble()),
  target,
  ui.Paint()..filterQuality = ui.FilterQuality.medium,
);

/// A round part filled with [image].
void _disc(ui.Canvas canvas, ui.Image image, double x, double y, double r) {
  canvas.save();
  canvas.clipPath(ui.Path()..addOval(_circle(x, y, r)));
  _image(canvas, image, _circle(x, y, r));
  canvas.restore();
}

/// A lit sphere-like fill; [focus] is the highlight position relative to the part.
void _dome(
  ui.Canvas canvas,
  double x,
  double y,
  double r,
  ui.Color inner,
  ui.Color outer, [
  ui.Offset focus = const ui.Offset(.5, .5),
]) {
  final centre = ui.Offset(x - r + 2 * r * focus.dx, y - r + 2 * r * focus.dy);
  canvas.drawCircle(
    ui.Offset(x, y),
    r,
    ui.Paint()..shader = ui.Gradient.radial(centre, 4 / 3 * r, [inner, outer]),
  );
}

void sceneShadow(
  ui.Canvas canvas,
  ui.Rect box,
  double radius, {
  ui.Offset offset = const ui.Offset(0, 6),
  double blur = 9,
  int alpha = 150,
}) => canvas.drawRRect(
  ui.RRect.fromRectAndRadius(box.shift(offset), ui.Radius.circular(radius)),
  _fill(_black(alpha), blur),
);

/// A textured rounded plate with a lit top edge and a dark bottom edge.
Future<void> _slab(
  ui.Canvas canvas,
  ui.Rect box,
  double radius,
  String surfaceName,
  SceneRandom random, {
  double bevel = 2,
  bool drop = true,
  ui.Image? face,
}) async {
  if (drop) sceneShadow(canvas, box, radius);
  final image =
      face ??
      await material(
        surfaceName,
        (box.width * _scale).ceil(),
        (box.height * _scale).ceil(),
        _scale,
        random,
      );
  final shape = ui.RRect.fromRectAndRadius(box, ui.Radius.circular(radius));
  canvas.save();
  canvas.clipRRect(shape);
  _image(canvas, image, box);
  if (bevel > 0) {
    for (final (dy, color) in [(bevel, const ui.Color(0x50ffffff)), (-bevel, _black(150))]) {
      canvas.drawPath(
        ui.Path.combine(
          ui.PathOperation.difference,
          ui.Path()..addRRect(shape),
          ui.Path()..addRRect(shape.shift(ui.Offset(0, dy))),
        ),
        _fill(color),
      );
    }
  }
  canvas.restore();
  image.dispose();
}

ui.Paragraph _paragraph(String value, double size, ui.Color color, bool bold, double tracking) {
  final builder =
      ui.ParagraphBuilder(
          ui.ParagraphStyle(fontFamily: sceneFont, textDirection: ui.TextDirection.ltr),
        )
        ..pushStyle(
          ui.TextStyle(
            color: color,
            fontFamily: sceneFont,
            fontSize: size,
            fontWeight: bold ? ui.FontWeight.w700 : ui.FontWeight.w400,
            letterSpacing: tracking,
          ),
        )
        ..addText(value);
  return builder.build()..layout(const ui.ParagraphConstraints(width: 2000));
}

/// Text centred on ([x], [y]); [engraved] adds the shade below the letters.
void sceneText(
  ui.Canvas canvas,
  String value,
  double x,
  double y,
  double size,
  ui.Color color, {
  bool engraved = false,
  double tracking = 0,
}) {
  void draw(ui.Color c, double dy) {
    final p = _paragraph(value, size, c, true, tracking);
    // Letter spacing also trails the last glyph.
    canvas.drawParagraph(p, ui.Offset(x - (p.longestLine - tracking) / 2, y + dy - p.height / 2));
    p.dispose();
  }

  // Light ink is cut into a dark surface, dark ink into a light one.
  if (engraved) draw(color.computeLuminance() > .2 ? _black(170) : const ui.Color(0x80ffffff), 1);
  draw(color, 0);
}

Future<void> _screw(ui.Canvas canvas, double x, double y, double r, SceneRandom random) async {
  canvas.drawOval(ui.Rect.fromLTRB(x - r - 2, y - r - 1, x + r + 2, y + r + 3), _fill(_black(120)));
  _dome(canvas, x, y, r, _rgb(215, 212, 200), _rgb(80, 78, 72), const ui.Offset(.35, .3));
  final a = random.next() * math.pi;
  canvas.drawLine(
    _polar(x, y, a + math.pi, r * .75),
    _polar(x, y, a, r * .75),
    _stroke(_rgb(45, 42, 36), 1.8),
  );
}

const _vuMarks = [
  (229.0, '-20'),
  (244.0, '-10'),
  (258.0, '-7'),
  (270.0, '-5'),
  (281.0, '-3'),
  (292.0, '0'),
  (301.0, '1'),
  (311.0, '3'),
];

Future<void> _vuFace(ui.Canvas canvas, SceneElement e, SceneRandom random) async {
  final r = e.rect;
  final box = ui.Rect.fromLTWH(r.x, r.y, r.width, r.height);
  await _slab(canvas, box, 10, 'metal.gunmetal', random);
  final face = box.deflate(12);
  final w = (face.width * _scale).ceil(), h = (face.height * _scale).ceil();
  final lamp = await shade(w, h, (x, y) {
    final dx = (x - w / 2) / (w * .72), dy = (y - h) / (h * 1.25);
    final glow = (1 - math.sqrt(dx * dx + dy * dy)).clamp(0, 1);
    return (196 + glow * 58, 160 + glow * 76, 96 + glow * 82);
  });
  await _slab(canvas, face, 5, '', random, drop: false, face: lamp);
  final px = box.center.dx, py = face.bottom + 30;
  const radius = 112.0;
  final dark = _rgb(40, 32, 20), red = _rgb(178, 44, 30);
  canvas.drawArc(_circle(px, py, radius), _radians(229), _radians(63), false, _stroke(dark, 2));
  canvas.drawArc(
    _circle(px, py, radius - 1.5),
    _radians(292),
    _radians(19),
    false,
    _stroke(red, 5),
  );
  for (final (degrees, mark) in _vuMarks) {
    final a = _radians(degrees);
    final color = degrees >= 292 ? red : dark;
    canvas.drawLine(_polar(px, py, a, radius), _polar(px, py, a, radius + 9), _stroke(color, 1.6));
    final at = _polar(px, py, a, radius + 19);
    sceneText(canvas, mark, at.dx, at.dy, 11, color);
  }
  sceneText(canvas, 'VU', px, face.bottom - 44, 22, dark);
  sceneText(canvas, e.string('label'), px, face.bottom - 20, 12, _rgb(70, 52, 30));
}

/// A recessed glass window: a selector face, a value readout or the area a plugin draws itself.
void _display(ui.Canvas canvas, ui.Rect box, double radius) {
  final bezel = box.height < 60 ? 3.0 : 7.0;
  final outer = ui.RRect.fromRectAndRadius(box, ui.Radius.circular(radius));
  final inner = ui.RRect.fromRectAndRadius(
    box.deflate(bezel),
    ui.Radius.circular(math.max(2, radius - bezel)),
  );
  canvas.drawRRect(
    outer,
    ui.Paint()
      ..shader = ui.Gradient.linear(
        box.topCenter,
        box.bottomCenter,
        [_rgb(12, 12, 11), _rgb(76, 76, 72), _rgb(190, 188, 180)],
        [0, .8, 1],
      ),
  );
  canvas.drawRRect(inner, _fill(_rgb(9, 13, 12)));
  canvas.save();
  canvas.clipRRect(inner);
  canvas.drawRect(
    ui.Rect.fromLTWH(box.left, box.top, box.width, bezel + 7),
    _fill(_black(170), 4),
  );
  canvas.drawPath(
    ui.Path()..addPolygon([
      box.topLeft,
      ui.Offset(box.left + box.width * .55, box.top),
      ui.Offset(box.left, box.top + box.height * .55),
    ], true),
    _fill(const ui.Color(0x0cffffff)),
  );
  canvas.restore();
}

/// A perforated speaker cover.
void _grille(ui.Canvas canvas, ui.Rect box, double radius) {
  final shape = ui.RRect.fromRectAndRadius(box, ui.Radius.circular(radius));
  canvas.drawRRect(
    shape,
    ui.Paint()
      ..shader = ui.Gradient.linear(box.topLeft, box.bottomRight, [
        _rgb(188, 184, 172),
        _rgb(112, 108, 98),
      ]),
  );
  canvas.save();
  canvas.clipRRect(shape.deflate(4));
  const pitch = 10.0, row = pitch * .866;
  for (var j = 0; box.top + j * row < box.bottom + row; j++) {
    for (var i = 0; box.left + i * pitch < box.right + pitch; i++) {
      final hole = ui.Offset(box.left + i * pitch + (j.isOdd ? pitch / 2 : 0), box.top + j * row);
      canvas.drawCircle(hole.translate(0, 1), 3.1, _fill(const ui.Color(0x90ffffff)));
      canvas.drawCircle(hole, 3.1, _fill(_rgb(22, 21, 19)));
    }
  }
  canvas.restore();
  canvas.drawRRect(shape, _stroke(_black(150), 2));
}

void _led(ui.Canvas canvas, double x, double y, double r, ui.Color color) {
  canvas.drawCircle(ui.Offset(x, y), r * 2.1, _fill(color.withAlpha(90), r));
  canvas.drawCircle(ui.Offset(x, y), r + 2.5, _fill(_rgb(40, 38, 34)));
  _dome(canvas, x, y, r, ui.Color.lerp(color, _rgb(255, 255, 255), .65)!, color, const ui.Offset(.35, .3));
}

/// The printed scale or collar around a knob, drawn for a 104 px knob centred on ([x], [y]).
Future<void> _knobSurround(
  ui.Canvas canvas,
  SceneElement e,
  double x,
  double y,
  double k,
  ui.Color mark,
  SceneRandom random,
) async {
  switch (e.string('look')) {
    case 'arc-collar':
      sceneShadow(canvas, _circle(x, y, 50 * k), 50 * k, offset: const ui.Offset(0, 4), blur: 5);
      final metal = await turnedMetal((100 * k * _scale).round(), 178, 66, -.7, random);
      _disc(canvas, metal, x, y, 50 * k);
      metal.dispose();
      canvas.drawCircle(ui.Offset(x, y), 47 * k, _fill(_rgb(34, 33, 30)));
    case 'white-pot':
      for (var i = 0; i <= 10; i++) {
        canvas.drawCircle(_polar(x, y, _radians(135 + 27.0 * i), 47 * k), i % 5 == 0 ? 2.4 : 1.5, _fill(mark));
      }
    default:
      final skirt = e.string('look') == 'black-skirt';
      for (var i = 0; i <= 10; i++) {
        final a = _radians(135 + 27.0 * i);
        final outer = (i % 5 == 0 ? 51 : 48) * k;
        canvas.drawLine(
          _polar(x, y, a, 45 * k),
          _polar(x, y, a, outer),
          _stroke(mark, skirt && i % 5 == 0 ? 2.4 : 1.4),
        );
      }
  }
}

/// Draws the part of [e] that never moves.
Future<void> drawDecoration(ui.Canvas canvas, Scene scene, SceneElement e) async {
  final random = SceneRandom(e.id);
  final ink = ui.Color(scene.role('ink', 0xffe9e0c8));
  final dim = ui.Color(scene.role('inkDim', 0xffa8a28c));
  switch (e.kind) {
    case 'plate':
      final r = e.rect;
      await _slab(
        canvas,
        ui.Rect.fromLTWH(r.x, r.y, r.width, r.height),
        e.number('radius', 6),
        e.string('material'),
        random,
        bevel: e.number('bevel', 2),
        drop: e.data['shadow'] != false,
      );
    case 'screw':
      final (x, y) = e.center;
      await _screw(canvas, x, y, e.number('radius', 6), random);
    case 'text':
      final (x, y) = e.center;
      final color = e.data['color'] == null ? ink : ui.Color(scene.colour(e.string('color')));
      sceneText(
        canvas,
        e.string('text'),
        x,
        y,
        e.number('size'),
        color,
        engraved: true,
        tracking: e.number('tracking', 0),
      );
    case 'tape':
      final points = [
        for (final p in e.data['points'] as List)
          ui.Offset((p[0] as num).toDouble(), (p[1] as num).toDouble()),
      ];
      final width = e.number('width', 4);
      for (final (dy, color, w) in [
        (0.0, _black(170), width + 3),
        (-3.0, _rgb(78, 44, 28), width),
      ]) {
        canvas.drawPath(
          ui.Path()..addPolygon([for (final p in points) p.translate(0, dy)], false),
          _stroke(color, w)..strokeJoin = ui.StrokeJoin.round,
        );
      }
    case 'roller':
      final (x, y) = e.center;
      final r = e.number('radius');
      sceneShadow(canvas, _circle(x, y, r), r);
      final metal = await turnedMetal((2 * r * _scale).round(), 160, 80, .7, random);
      _disc(canvas, metal, x, y, r);
      metal.dispose();
      _dome(canvas, x, y, r * .35, _rgb(60, 58, 52), _rgb(20, 19, 16));
    case 'slots':
      final r = e.rect;
      final count = e.number('count').round();
      for (var i = 0; i < count; i++) {
        final top = r.y + i * r.height / count;
        canvas.drawLine(ui.Offset(r.x, top), ui.Offset(r.right, top), _stroke(_rgb(8, 8, 7), 2.6));
        canvas.drawLine(
          ui.Offset(r.x, top + 2.4),
          ui.Offset(r.right, top + 2.4),
          _stroke(_rgb(100, 100, 90, 170), 1),
        );
      }
    case 'section':
      final r = e.rect;
      final mid = r.x + r.width / 2, line = r.y + r.height / 2;
      final title = _paragraph(e.string('text'), 13, ink, true, 3);
      final half = title.longestLine / 2 + 12;
      title.dispose();
      for (final (a, b) in [(r.x, mid - half), (mid + half, r.right)]) {
        canvas.drawLine(ui.Offset(a, line), ui.Offset(b, line), _stroke(_rgb(120, 114, 96), 1));
      }
      sceneText(
        canvas,
        e.string('text'),
        mid,
        line - 1,
        13,
        ui.Color(scene.role('accent', 0xffffaa3c)),
        engraved: true,
        tracking: 3,
      );
    case 'reel':
      // The well the moving reel sits in.
      final (x, y) = e.center;
      final r = e.number('radius');
      canvas.drawCircle(ui.Offset(x, y + 10), r, _fill(_black(150), 10));
    case 'vu':
      await _vuFace(canvas, e, random);
    case 'knob':
      final (x, y) = e.center;
      final size = e.number('size'), k = size / 104;
      await _knobSurround(canvas, e, x, y, k, dim, random);
      sceneText(canvas, e.string('label'), x, y - 59 * k, 15, ink, engraved: true, tracking: 1.6);
      if (e.data['readout'] == true && e.data['valueText'] == true) {
        _display(
          canvas,
          ui.Rect.fromCenter(center: ui.Offset(x, y + size / 2 + 5), width: 88, height: 28),
          6,
        );
      }
    case 'display':
      final r = e.rect;
      final box = ui.Rect.fromLTWH(r.x, r.y, r.width, r.height);
      _display(canvas, box, e.number('radius', 8));
      final color = ui.Color(
        e.data['color'] == null ? scene.role('accent', 0xffffaa3c) : scene.colour(e.string('color')),
      );
      final arrow = e.data['arrow'] == true;
      if (e.data['text'] != null) {
        sceneText(
          canvas,
          e.string('text'),
          box.center.dx - (arrow ? 8 : 0),
          box.center.dy - 1,
          math.min(19, box.height * .48),
          color,
        );
      }
      if (arrow) {
        final tip = ui.Offset(box.right - 18, box.center.dy + 4);
        canvas.drawPath(
          ui.Path()..addPolygon([tip.translate(-7, -7), tip, tip.translate(7, -7)], false),
          _stroke(color, 2.4),
        );
      }
    case 'grille':
      final r = e.rect;
      _grille(canvas, ui.Rect.fromLTWH(r.x, r.y, r.width, r.height), e.number('radius', 12));
    case 'led':
      final (x, y) = e.center;
      final color = e.data['color'] == null ? scene.role('accent', 0xffffaa3c) : scene.colour(e.string('color'));
      _led(canvas, x, y, e.number('radius', 6), ui.Color(color));
  }
}

typedef FramePainter = void Function(ui.Canvas canvas, int frame);

/// Draws one knob position in a square of [size] pixels. Knobs are designed at 104 px.
Future<FramePainter> knobPainter(
  double size,
  int frames,
  ui.Color accent,
  String seed, [
  String look = 'knurled-aluminium',
]) async {
  final random = SceneRandom(seed);
  if (look != 'knurled-aluminium') return _plainKnob(look, size, frames, accent, random);
  final cap = await turnedMetal(54 * _scale, 186, 62, -.8, random);
  return (ui.Canvas canvas, int frame) {
    canvas.scale(size / 104);
    const mid = 52.0, centre = ui.Offset(mid, mid);
    final a = _radians(135 + 270 * frame / (frames - 1));
    sceneShadow(
      canvas,
      _circle(mid, mid, 38),
      38,
      offset: const ui.Offset(0, 8),
      blur: 6,
      alpha: 180,
    );
    canvas.drawCircle(centre, 43, _fill(_rgb(22, 21, 19)));
    _dome(canvas, mid, mid, 42, _rgb(84, 80, 72), _rgb(14, 13, 12), const ui.Offset(.35, .25));
    _dome(canvas, mid, mid, 31, _rgb(20, 19, 17), _rgb(70, 66, 58), const ui.Offset(.35, .25));
    for (var k = 0; k < 36; k++) {
      final b = a + k * math.pi / 18;
      canvas.drawLine(_polar(mid, mid, b, 36), _polar(mid, mid, b, 42), _stroke(_black(150), 2.4));
    }
    _disc(canvas, cap, mid, mid, 27);
    canvas.drawCircle(centre, 26.4, _stroke(_rgb(30, 28, 24), 1.2));
    canvas.drawLine(
      _polar(mid, mid, a, 10),
      _polar(mid, mid, a, 25),
      _stroke(_rgb(24, 20, 14), 3.6),
    );
    canvas.drawCircle(_polar(mid, mid, a, 38), 3, _fill(accent));
  };
}

Future<FramePainter> _plainKnob(
  String look,
  double size,
  int frames,
  ui.Color accent,
  SceneRandom random,
) async {
  final cap = await turnedMetal(40 * _scale, 190, 66, -.8, random);
  return (ui.Canvas canvas, int frame) {
    canvas.scale(size / 104);
    const mid = 52.0, centre = ui.Offset(mid, mid), light = ui.Offset(.35, .25);
    final a = _radians(135 + 270 * frame / (frames - 1));
    void body(double r, ui.Color inner, ui.Color outer) {
      sceneShadow(canvas, _circle(mid, mid, r), r, offset: const ui.Offset(0, 7), blur: 5, alpha: 180);
      _dome(canvas, mid, mid, r, inner, outer, light);
    }

    void pointer(double from, double to, ui.Color color, double width) => canvas.drawLine(
      _polar(mid, mid, a, from),
      _polar(mid, mid, a, to),
      _stroke(color, width)..strokeCap = ui.StrokeCap.round,
    );

    switch (look) {
      case 'black-skirt':
        body(40, _rgb(70, 68, 64), _rgb(9, 9, 8));
        pointer(31, 38, _rgb(244, 240, 226), 3.4);
        _dome(canvas, mid, mid, 29, _rgb(96, 92, 86), _rgb(16, 15, 14), light);
        for (var k = 0; k < 28; k++) {
          final b = a + k * math.pi / 14;
          canvas.drawLine(_polar(mid, mid, b, 23), _polar(mid, mid, b, 29), _stroke(_black(190), 2.6));
        }
        _disc(canvas, cap, mid, mid, 20);
        canvas.drawCircle(centre, 20, _stroke(_rgb(30, 28, 24), 1));
        pointer(6, 19, _rgb(24, 20, 14), 2.8);
      case 'arc-collar':
        void arc(double sweep, ui.Color color) => canvas.drawArc(
          _circle(mid, mid, 42),
          _radians(135),
          sweep,
          false,
          _stroke(color, 6),
        );
        arc(_radians(270), _rgb(70, 68, 62));
        arc(a - _radians(135), accent);
        body(34, _rgb(82, 80, 74), _rgb(8, 8, 7));
        _dome(canvas, mid, mid, 26, _rgb(54, 52, 48), _rgb(20, 20, 18), light);
        pointer(10, 30, _rgb(246, 243, 232), 4.4);
      case 'white-pot':
        body(38, _rgb(66, 64, 60), _rgb(12, 12, 11));
        _dome(canvas, mid, mid, 33, _rgb(255, 253, 246), _rgb(170, 166, 154), light);
        _dome(canvas, mid, mid, 24, _rgb(214, 210, 198), _rgb(244, 241, 230), light);
        pointer(8, 31, _rgb(28, 30, 40), 4.4);
    }
  };
}

/// A window between two spokes, with rounded corners.
void _cutWindow(ui.Canvas canvas, double start) {
  const inner = 57.0, outer = 109.0, inset = .06, sweep = 84 * math.pi / 180;
  final path = ui.Path()
    ..arcTo(_circle(134, 134, outer), start + inset / 2, sweep - inset, true)
    ..arcTo(_circle(134, 134, inner), start + sweep - inset * 2, -(sweep - inset * 4), false)
    ..close();
  final cut = ui.Paint()..blendMode = ui.BlendMode.dstOut;
  canvas.drawPath(path, cut);
  canvas.drawPath(
    path,
    cut
      ..style = ui.PaintingStyle.stroke
      ..strokeWidth = 10
      ..strokeJoin = ui.StrokeJoin.round,
  );
}

/// Draws one reel position. The frames cover a third of a turn; the three spoke flange repeats after that.
/// Reels are designed at a radius of 134 px.
Future<FramePainter> reelPainter(double radius, double tapeRadius, String seed) async {
  final random = SceneRandom(seed);
  final flange = await turnedMetal(268 * _scale, 188, 58, -.9, random);
  final hub = await turnedMetal(80 * _scale, 150, 70, .5, random);
  final windings = [for (var r = 45.0; r <= tapeRadius; r++) (random.next() * 18 - 9).round()];
  return (ui.Canvas canvas, int frame) {
    canvas.scale(radius / 134);
    const mid = 134.0, centre = ui.Offset(mid, mid);
    final turn = _radians(120 * frame / reelFrames);
    for (var i = windings.length - 1; i >= 0; i--) {
      final v = windings[i];
      canvas.drawCircle(centre, 45.0 + i, _fill(_rgb(70 + v, 41 + v ~/ 2, 27 + v ~/ 3)));
    }
    canvas.saveLayer(_circle(mid, mid, 134), ui.Paint());
    _disc(canvas, flange, mid, mid, 132);
    for (var k = 0; k < 3; k++) {
      _cutWindow(canvas, turn + _radians(120.0 * k - 72));
    }
    canvas.restore();
    canvas.drawCircle(centre, 131.3, _stroke(_rgb(235, 232, 220, 190), 1.5));
    canvas.drawCircle(centre, 123, _stroke(_rgb(90, 88, 80, 150), 1));
    _disc(canvas, hub, mid, mid, 40);
    _dome(canvas, mid, mid, 12, _rgb(70, 66, 58), _rgb(12, 11, 10));
    for (var k = 0; k < 3; k++) {
      final b = turn + k * 2 * math.pi / 3 - math.pi / 2;
      final hole = _polar(mid, mid, b, 26);
      _dome(canvas, hole.dx, hole.dy, 6, _rgb(10, 9, 8), _rgb(52, 48, 40));
      canvas.drawLine(
        _polar(mid, mid, b, 10),
        _polar(mid, mid, b, 18),
        _stroke(_rgb(12, 11, 10), 5),
      );
    }
  };
}

/// Draws the VU needle at one position.
void needlePainter(ui.Canvas canvas, int frame) {
  final px = needleSize.width / 2, py = needleSize.height + 30.0;
  final a = _radians(229 + 82 * frame / (needleFrames - 1));
  final tip = _polar(px, py, a, 124);
  const shift = ui.Offset(3, 4);
  canvas.drawLine(ui.Offset(px, py) + shift, tip + shift, _stroke(_black(60), 2.4));
  canvas.drawLine(ui.Offset(px, py), tip, _stroke(_rgb(24, 18, 12), 2));
  final h = needleSize.height.toDouble();
  canvas.drawRRect(
    ui.RRect.fromLTRBR(px - 44, h - 7, px + 44, h + 8, const ui.Radius.circular(7)),
    _fill(_rgb(30, 28, 25)),
  );
}

/// A square push key with a lamp strip, sized by its rectangle.
FramePainter _squareKey(SceneElement e, ui.Color accent) {
  final r = e.rect;
  return (ui.Canvas canvas, int frame) {
    final on = frame == 1;
    final face = ui.Rect.fromLTRB(3, on ? 4 : 2, r.width - 3, r.height - (on ? 4 : 6));
    final shape = ui.RRect.fromRectAndRadius(face, const ui.Radius.circular(5));
    sceneShadow(canvas, face, 5, offset: ui.Offset(0, on ? 2 : 4), blur: 3);
    canvas.drawRRect(
      shape,
      ui.Paint()
        ..shader = ui.Gradient.linear(face.topCenter, face.bottomCenter, [
          on ? _rgb(44, 43, 40) : _rgb(92, 90, 84),
          on ? _rgb(58, 56, 52) : _rgb(34, 33, 30),
        ]),
    );
    canvas.drawRRect(shape, _stroke(_black(190), 1.4));
    final lamp = ui.RRect.fromLTRBR(
      face.left + 9,
      face.top + 6,
      face.right - 9,
      face.top + 12,
      const ui.Radius.circular(3),
    );
    if (on) canvas.drawRRect(lamp.inflate(2), _fill(accent.withAlpha(200), 5));
    canvas.drawRRect(lamp, _fill(on ? ui.Color.lerp(accent, _rgb(255, 255, 255), .45)! : _rgb(22, 18, 12)));
    sceneText(
      canvas,
      e.string('label'),
      face.center.dx,
      face.center.dy + 7,
      math.min(15, r.height * .3),
      on ? _rgb(255, 250, 235) : _rgb(196, 192, 180),
      tracking: 1,
    );
  };
}

/// A chrome bat switch, up when on, with its label below in [ink].
FramePainter _toggleKey(SceneElement e, ui.Color accent, ui.Color ink) {
  final r = e.rect;
  return (ui.Canvas canvas, int frame) {
    final on = frame == 1;
    final x = r.width / 2, y = (r.height - 20) / 2;
    final reach = math.min(y - 5, r.width / 2 - 4);
    sceneShadow(canvas, _circle(x, y, reach * .62), reach, offset: const ui.Offset(0, 3), blur: 3);
    _dome(canvas, x, y, reach * .66, _rgb(232, 230, 222), _rgb(92, 90, 84), const ui.Offset(.35, .25));
    _dome(canvas, x, y, reach * .4, _rgb(30, 28, 25), _rgb(80, 77, 70));
    final tip = ui.Offset(x, y + (on ? -reach : reach) * .82);
    canvas.drawLine(
      ui.Offset(x, y),
      tip,
      _stroke(_rgb(196, 194, 186), reach * .34)..strokeCap = ui.StrokeCap.round,
    );
    _dome(canvas, tip.dx, tip.dy, reach * .27, _rgb(255, 255, 250), _rgb(120, 118, 110), const ui.Offset(.35, .25));
    sceneText(canvas, e.string('label'), x, r.height - 9, 13, on ? ink : ink.withAlpha(170), tracking: 1);
  };
}

/// Draws a key in its released or pressed state.
Future<FramePainter> keyPainter(SceneElement e, ui.Color accent, [ui.Color? ink]) async {
  if (e.string('look') == 'lamp-square') return _squareKey(e, accent);
  if (e.string('look') == 'toggle') return _toggleKey(e, accent, ink ?? _rgb(233, 224, 200));
  final r = e.rect;
  final random = SceneRandom(e.id);
  final released = await material(
    'metal.champagne',
    (r.width * _scale).ceil(),
    (r.height * _scale).ceil(),
    _scale,
    random,
  );
  final pressed = await surface(
    (r.width * _scale).ceil(),
    (r.height * _scale).ceil(),
    0xff807c70,
    grain(random, (r.width * _scale).ceil(), (r.height * _scale).ceil(), 16, cellX: 24),
    1.12,
    .84,
  );
  return (ui.Canvas canvas, int frame) {
    final on = frame == 1;
    final top = on ? 7.0 : 3.0;
    final face = ui.Rect.fromLTRB(4, top, r.width - 4, r.height - 11 + top);
    final shape = ui.RRect.fromRectAndRadius(face, const ui.Radius.circular(6));
    if (!on) sceneShadow(canvas, face, 6);
    canvas.save();
    canvas.clipRRect(shape);
    _image(canvas, on ? pressed : released, face);
    canvas.drawRect(
      ui.Rect.fromLTWH(face.left, face.top, face.width, 2),
      _fill(const ui.Color(0x50ffffff)),
    );
    canvas.drawRect(
      ui.Rect.fromLTWH(face.left, face.bottom - 2, face.width, 2),
      _fill(_black(150)),
    );
    canvas.restore();
    if (on) {
      canvas.drawRRect(
        ui.RRect.fromLTRBR(18, top + 7, r.width - 18, top + 15, const ui.Radius.circular(4)),
        _fill(accent.withAlpha(210), 5),
      );
    }
    canvas.drawRRect(
      ui.RRect.fromLTRBR(22, top + 8, r.width - 22, top + 14, const ui.Radius.circular(3)),
      _fill(on ? _rgb(255, 214, 140) : _rgb(74, 60, 40)),
    );
    sceneText(canvas, e.string('label'), r.width / 2, top + 30, 15, _rgb(24, 22, 18));
  };
}
