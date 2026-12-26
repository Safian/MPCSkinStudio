// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

import '../document.dart';
import '../label_layout.dart';
import '../parameter_settings.dart';
import '../platform/store_image.dart';
import '../preview_state.dart';
import '../tool_bridge.dart';
import 'host_widget_painter.dart';

Widget assetImage(String root, Object? name) {
  final target = assetPath(root, name);
  if (target == null) return const SizedBox.shrink();
  return StoreImage(target);
}

Color canvasPreviewColour(
  StudioDocument doc,
  Object? value, [
  Color fallback = Colors.transparent,
]) {
  if (doc.previewPalette && value is String && value.length == 8) {
    final map = doc.palette['mapping'] as Json? ?? {};
    final replacement = map[value.substring(2).toLowerCase()];
    if (replacement is String) value = value.substring(0, 2) + replacement;
  }
  return skinColor(value, fallback);
}

Widget canvasFilmstrip(
  StudioDocument doc,
  String root,
  Object? image,
  Object? frames,
  double height,
  double? normalized, {
  bool invert = false,
}) {
  if (frames is! int || frames <= 0 || frames > 1024) return const SizedBox.shrink();
  final frame = normalized == null
      ? 0
      : ((invert ? 1 - normalized : normalized) * (frames - 1)).round();
  return ClipRect(
    child: OverflowBox(
      alignment: Alignment(0, frames == 1 ? -1.0 : -1 + 2 * frame / (frames - 1)),
      minHeight: height * frames,
      maxHeight: height * frames,
      child: assetImage(root, image),
    ),
  );
}

Json canvasDeclaredName(StudioDocument doc, Json node) {
  final id = node['previewParameter'];
  if (!doc.generic || id == null || node['hostName'] != null) return node;
  final row = doc.parameters.where((row) => row['index'] == id).firstOrNull;
  return row == null ? node : {...node, 'hostName': row['name']};
}

/// What one projection node draws inside its own rectangle (`rect` in skin pixels). The board and the UI tab thumbnails share it;
/// `sample` draws the resting look of a catalogue item (focus ring shown, mid value on the MPC's own widgets).
Widget buildCanvasNodeFace(
  StudioDocument doc,
  Json node,
  List<double> rect,
  double scale,
  String root, {
  bool sample = false,
}) {
  final data = node['data'] as Json;
  final kind = node['type'] as String;
  final parameter = node['previewParameter'] as int?;
  final settings = sample
      ? null
      : doc.preview.settings[parameter] ?? (node['hostPreview'] as ParameterSettings?);
  final useDefault =
      !sample && (node['studioDefault'] == true || doc.preview.reading(parameter) != null);
  final active = doc.livePreview || settings != null || useDefault;
  final value = sample
      ? 0.6
      : doc.livePreview || useDefault
      ? doc.preview.value(parameter)
      : (settings?.normalized ?? 0.0);
  Widget content = const SizedBox.shrink();
  if (node['preview'] == 'group') {
    final bg =
        (node['definitionBackground'] as Json?)?[doc.livePreview && doc.preview.showFocus
                ? 'focussed'
                : 'unfocussed']
            as Json?;
    content = ColoredBox(
      color: canvasPreviewColour(doc, bg?['colour']),
      child: assetImage(root, bg?['image']),
    );
  } else if (kind == 'Image') {
    content = ColoredBox(
      color: canvasPreviewColour(doc, data['colour']),
      child: data['imageType'] == 'FilmStrip'
          ? canvasFilmstrip(
              doc,
              root,
              data['image'],
              data['numFrames'],
              rect[3] * scale,
              active ? value : null,
            )
          : assetImage(root, data['image']),
    );
  } else if (kind == 'Label') {
    final label = LabelLayout(
      !sample && data['type'] == 'Name' ? canvasDeclaredName(doc, node) : node,
      doc.preview,
      playing: doc.livePreview,
      sample: sample,
    );
    final colour = (data['textStyle'] as Json?)?['colour'];
    final text = Text(
      label.text,
      textScaler: TextScaler.noScaling,
      maxLines: 1,
      softWrap: false,
      overflow: TextOverflow.clip,
      style: label.textStyle.copyWith(
        fontSize: label.textStyle.fontSize! * scale,
        color: canvasPreviewColour(doc, colour, Colors.white),
      ),
    );
    // Imported captions can be wider in the local fallback font. Keep the
    // complete line inside the original frame without changing the layout.
    content = FittedBox(fit: BoxFit.scaleDown, alignment: label.alignment, child: text);
  } else if (kind == 'Button' &&
      (data['offImage'] ?? '') == '' &&
      (data['onImage'] ?? '') == '') {
    // SDK 6.4: a button without pictures is drawn as an outlined box with its entry name in it.
    final lit = active && PreviewState.buttonLit(value, data);
    content = DecoratedBox(
      decoration: BoxDecoration(
        color: lit ? const Color(0xffd31145) : null,
        border: Border.all(color: const Color(0xff6a6a6c), width: math.max(1, scale)),
      ),
      child: Center(
        child: Text(
          node['name']?.toString() ?? 'Button',
          maxLines: 1,
          overflow: TextOverflow.clip,
          style: TextStyle(fontSize: math.max(5.0, 18 * scale), color: Colors.white),
        ),
      ),
    );
  } else if (const [
        'Knob',
        'HaloDisplay',
        'Separator',
        'ComboBox',
        'Envelope',
        'Plotter',
        'XYPad',
        'Path',
      ].contains(kind) &&
      !(kind == 'Knob' && const ['FilmStrip', 'RotatingImage'].contains(data['knobType']))) {
    // The MPC draws these itself (SDK 6.2, 6.7, 6.8, 6.13, 6.14, 6.16, 6.17, 6.19); the board shows their shape and colours, not the firmware's exact pixels.
    final style = data['textStyle'] as Json?;
    final caption =
        kind == 'Knob' && data['knobType'] == 'GenericLegacy' ||
            kind == 'ComboBox' ||
            data['knobType'] == 'ValueSlider'
        ? previewCaption(node, doc.preview, playing: doc.livePreview, sample: sample)
        : null;
    content = CustomPaint(
      painter: HostWidgetPainter(
        kind,
        data,
        value,
        scale,
        caption,
        canvasPreviewColour(doc, style?['colour'], Colors.white),
        ((style?['font'] as Json?)?['height'] as num? ?? 22).toDouble(),
        (k, [fallback = Colors.transparent]) => canvasPreviewColour(doc, data[k], fallback),
      ),
    );
  } else if (kind == 'Button') {
    content = assetImage(
      root,
      active && PreviewState.buttonLit(value, data)
          ? (data['onImage'] ?? data['offImage'])
          : data['offImage'],
    );
  } else if (kind == 'Knob' && data['knobType'] == 'FilmStrip') {
    content = canvasFilmstrip(
      doc,
      root,
      data['filmStrip'],
      data['numFrames'],
      rect[3] * scale,
      active ? value : null,
      invert: data['invert'] == true,
    );
  } else if (kind == 'Slider' && data['sliderType'] == 'TrackAndThumb') {
    final vertical = data['direction'] == 'Vertical';
    final side = math.min(rect[2], rect[3]) * scale;
    final revealed = data['revealedImage'];
    final span = doc.preview.reveal(data['revealType']?.toString(), value);
    content = Stack(
      fit: StackFit.expand,
      children: [
        if (revealed is String && revealed.isNotEmpty)
          ClipRect(
            clipper: SpanClip(span.$1, span.$2, vertical),
            child: assetImage(root, revealed),
          ),
        Align(
          alignment: vertical ? Alignment(0, 1 - 2 * value) : Alignment(2 * value - 1, 0),
          child: SizedBox(width: side, height: side, child: assetImage(root, data['thumbImage'])),
        ),
      ],
    );
  } else if (kind == 'Slider' &&
      (data['sliderType'] == 'ColourBar' ||
          data['sliderType'] == 'GenericLegacy' ||
          data['sliderType'] == null)) {
    // SDK 6.1: ColourBar fills from the minimum end (or the centre when bipolar); GenericLegacy is the host's horizontal bar.
    final vertical = data['direction'] == 'Vertical';
    final span = doc.preview.reveal(data['isBipolar'] == true ? 'Bipolar' : null, value);
    content = DecoratedBox(
      decoration: BoxDecoration(
        color: canvasPreviewColour(doc, data['backgroundColour'], const Color(0xff2a2a2a)),
        border: Border.all(
          color: canvasPreviewColour(doc, data['outlineColour'], const Color(0xff6a6a6c)),
        ),
      ),
      child: ClipRect(
        clipper: SpanClip(span.$1, span.$2, vertical),
        child: ColoredBox(
          color: canvasPreviewColour(doc, data['valueColour'], const Color(0xffd31145)),
        ),
      ),
    );
  } else if (kind == 'Indicator') {
    final count = (data['numIndicatorsInGroup'] as num?)?.toInt() ?? 1;
    final on =
        active &&
        parameter != null &&
        count > 1 &&
        (value * (count - 1)).round() == ((data['indicatorId'] as num?)?.toInt() ?? 0);
    content = assetImage(root, on ? data['onImage'] : data['offImage']);
  } else if (kind == 'Focus' && (sample || (doc.livePreview && doc.preview.showFocus))) {
    final inset = ((data['backgroundInset'] as num?) ?? 0).toDouble() * scale;
    final thickness = ((data['outlineThickness'] as num?) ?? 1).toDouble() * scale;
    content = Padding(
      padding: EdgeInsets.all(inset),
      child: DecoratedBox(
        decoration: BoxDecoration(
          color: canvasPreviewColour(doc, data['backgroundColour']),
          border: Border.all(
            color: canvasPreviewColour(doc, data['outlineColour']),
            width: thickness,
          ),
        ),
      ),
    );
  } else if (kind == 'Meter') {
    final peak = doc.preview.value(node['previewMeterPeak'] as int?);
    final rms = doc.preview.value(node['previewMeterRms'] as int?);
    final direction = data['direction']?.toString() ?? 'Up';
    content = Stack(
      fit: StackFit.expand,
      children: [
        assetImage(root, data['inactiveImage']),
        ClipRect(clipper: MeterClip(peak, direction), child: assetImage(root, data['peakImage'])),
        ClipRect(clipper: MeterClip(rms, direction), child: assetImage(root, data['rmsImage'])),
      ],
    );
  } else if (kind == 'Knob') {
    content = Stack(
      fit: StackFit.expand,
      children: [
        assetImage(root, data['backgroundImage']),
        Transform.rotate(
          angle: active ? (value - 0.5) * math.pi * 1.5 : 0,
          child: assetImage(root, data['foregroundImage']),
        ),
      ],
    );
  } else if (kind != 'Focus') {
    content = DecoratedBox(
      decoration: BoxDecoration(border: Border.all(color: Colors.blueGrey)),
      child: Center(
        child: Text(
          kind,
          overflow: TextOverflow.clip,
          style: TextStyle(fontSize: 10 * scale),
        ),
      ),
    );
  }
  return content;
}

/// Use sample values for catalogue entries and the resting state for saved project previews.
Widget nodeFace(
  StudioDocument doc,
  Json node,
  List<double> rect,
  double scale,
  String root, {
  bool sample = true,
}) => buildCanvasNodeFace(doc, node, rect, scale, root, sample: sample);
