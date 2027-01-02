// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:material_ui/material_ui.dart';

import '../core/wav_envelope.dart';
import '../signal_painter.dart';
import '../studio_theme.dart';

List<WaveColumns> _columnsOf((List<Float32List>, int) request) => [
  for (final channel in request.$1) WaveColumns.of(channel, request.$2),
];

/// The waveform of [samples], one lane for each channel, as it will be after [gain] and [reversed]. A change
/// is animated once; nothing ticks while the picture stands.
class WaveformView extends StatefulWidget {
  const WaveformView({super.key, required this.samples, this.gain = 1, this.reversed = false});

  final WavSamples samples;
  final double gain;
  final bool reversed;

  @override
  State<WaveformView> createState() => _WaveformViewState();
}

class _WaveformViewState extends State<WaveformView> with SingleTickerProviderStateMixin {
  /// The duration of SynthyBoy's view switch (`waveViewSwitchMs`).
  late final AnimationController _change = AnimationController(
    vsync: this,
    duration: const Duration(milliseconds: 220),
    value: 1,
  );

  /// The columns of [WaveformView.samples] by their number, one for each device pixel.
  final Map<int, List<WaveColumns>> _cache = {};
  int _width = 0;
  bool _loading = false;

  WavSamples? _shown;
  List<WaveColumns>? _source;
  List<WaveColumns>? _from;
  List<WaveColumns>? _to;

  @override
  void didUpdateWidget(covariant WaveformView oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (!identical(widget.samples, oldWidget.samples)) {
      _cache.clear();
      _load();
    } else if (widget.gain != oldWidget.gain || widget.reversed != oldWidget.reversed) {
      _retarget(animate: true);
    }
  }

  @override
  void dispose() {
    _change.dispose();
    super.dispose();
  }

  double get _t => Curves.easeInOut.transform(_change.value);

  /// Computes off the UI thread, one request at a time; the last asked width wins.
  Future<void> _load() async {
    if (_loading) return;
    _loading = true;
    while (mounted && _width > 0) {
      final samples = widget.samples;
      final width = _width;
      final columns =
          _cache[width] ??
          await compute<(List<Float32List>, int), List<WaveColumns>>(_columnsOf, (
            samples.channels,
            width,
          ));
      if (!mounted) return;
      if (!identical(samples, widget.samples)) continue;
      // A window being resized asks for many widths; keep only the recent ones.
      if (_cache.length >= 8) _cache.remove(_cache.keys.first);
      _cache[width] = columns;
      if (width != _width) continue;
      final fresh = !identical(_shown, samples);
      _shown = samples;
      _source = columns;
      setState(() => _retarget(animate: fresh));
      break;
    }
    _loading = false;
  }

  void _retarget({required bool animate}) {
    final source = _source;
    if (source == null) return;
    final next = [
      for (final lane in source) lane.processed(gain: widget.gain, reversed: widget.reversed),
    ];
    final to = _to;
    if (animate && !MediaQuery.disableAnimationsOf(context)) {
      // From what is on screen now, which may be half way through the last change.
      _from = to == null
          ? null
          : [
              for (final (i, lane) in to.indexed)
                WaveColumns.lerp(_from != null && i < _from!.length ? _from![i] : null, lane, _t),
            ];
      _to = next;
      _change.forward(from: 0);
    } else {
      _from = null;
      _to = next;
      _change.value = 1;
    }
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final text = DefaultTextStyle.of(context).style.merge(tokens.caption).copyWith(fontSize: 10);
    final ratio = MediaQuery.devicePixelRatioOf(context);
    return LayoutBuilder(
      builder: (context, constraints) {
        final width = (constraints.maxWidth * ratio).round().clamp(1, 16384);
        if (width != _width) {
          _width = width;
          WidgetsBinding.instance.addPostFrameCallback((_) => _load());
        }
        final peak = widget.samples.peak * widget.gain;
        return RepaintBoundary(
          child: CustomPaint(
            size: Size.infinite,
            painter: _Waveform(
              from: _from,
              to: _to,
              source: widget.gain == 1 && !widget.reversed ? null : _source,
              change: _change,
              tokens: tokens,
              textStyle: text,
              pixel: 1 / ratio,
              label: !identical(_shown, widget.samples)
                  ? null
                  : peak > 1.0001
                  ? 'Clips at 0 dB'
                  : peak <= 1e-6
                  ? 'Silent'
                  : 'Peak ${(20 * math.log(peak) / math.ln10).toStringAsFixed(1)} dB',
              clips: peak > 1.0001,
            ),
          ),
        );
      },
    );
  }
}

class _Waveform extends CustomPainter {
  _Waveform({
    required this.from,
    required this.to,
    required this.source,
    required this.change,
    required this.tokens,
    required this.textStyle,
    required this.pixel,
    required this.label,
    required this.clips,
  }) : super(repaint: change);

  final List<WaveColumns>? from;
  final List<WaveColumns>? to;

  /// The file as it is, drawn faintly behind a preview that differs from it.
  final List<WaveColumns>? source;
  final Animation<double> change;
  final StudioTokens tokens;
  final TextStyle textStyle;

  /// The strip above the lanes that holds the peak read-out.
  static const _readout = 14.0;

  /// One device pixel in logical pixels.
  final double pixel;
  final String? label;
  final bool clips;

  @override
  bool shouldRepaint(_Waveform old) =>
      !identical(from, old.from) ||
      !identical(to, old.to) ||
      !identical(source, old.source) ||
      tokens != old.tokens ||
      pixel != old.pixel ||
      label != old.label;

  @override
  void paint(Canvas canvas, Size size) {
    final target = to;
    final count = target?.length ?? 1;
    final height = (size.height - _readout) / count;
    final t = Curves.easeInOut.transform(change.value);
    final hair = Paint()
      ..color = tokens.borderSubtle
      ..strokeWidth = pixel;
    for (var i = 1; i < 4; i++) {
      final x = size.width * i / 4;
      canvas.drawLine(Offset(x, _readout), Offset(x, size.height), hair);
    }
    for (var i = 0; i < count; i++) {
      final plot = Rect.fromLTWH(0, _readout + height * i, size.width, height).deflate(1);
      final mid = plot.center.dy;
      canvas.drawLine(
        Offset(plot.left, mid),
        Offset(plot.right, mid),
        Paint()
          ..color = tokens.borderStrong.withValues(alpha: 0.7)
          ..strokeWidth = pixel,
      );
      if (target == null) continue;
      final lane = WaveColumns.lerp(
        from != null && i < from!.length ? from![i] : null,
        target[i],
        t,
      );
      if (source != null && i < source!.length) {
        canvas.drawPath(
          _envelope(source![i].processed(), plot).edges,
          Paint()
            ..style = PaintingStyle.stroke
            ..strokeWidth = pixel
            ..color = tokens.textMuted.withValues(alpha: 0.45),
        );
      }
      final envelope = _envelope(lane, plot);
      paintSignalCurve(
        canvas,
        envelope.edges,
        plot,
        color: tokens.accent,
        fill: envelope.area,
        fillColor: tokens.accent.withValues(alpha: 0.32),
        width: 1,
        glow: tokens.dark ? 0.4 : 0.22,
      );
      canvas.drawPath(_envelope(lane, plot, core: true).area, Paint()..color = tokens.accent);

      // Where the loudest point of the preview lies.
      final peak = lane.peak;
      if (peak > 0) {
        final marker = Paint()
          ..color = (clips ? tokens.danger : tokens.textSecondary).withValues(alpha: 0.6)
          ..strokeWidth = pixel;
        for (final y in [mid - peak * plot.height / 2, mid + peak * plot.height / 2]) {
          for (var x = plot.left; x < plot.right; x += 7) {
            canvas.drawLine(Offset(x, y), Offset(math.min(x + 3, plot.right), y), marker);
          }
        }
      }
      if (count == 2) _text(canvas, i == 0 ? 'L' : 'R', Offset(plot.left + 2, plot.top), false);
    }
    if (label case final text?) _text(canvas, text, Offset(size.width - 2, 0), true);
  }

  /// The outline of [lane] in [plot]: the area between its two edges and the edges themselves. The [core]
  /// is the RMS level, kept inside the envelope. Nothing is thinner than a device pixel.
  ({Path area, Path edges}) _envelope(WaveColumns lane, Rect plot, {bool core = false}) {
    final mid = plot.center.dy, half = plot.height / 2;
    final top = <Offset>[], bottom = <Offset>[];
    for (var i = 0; i < lane.length; i++) {
      final x = plot.left + (i + 0.5) * plot.width / lane.length;
      final high = core ? math.min(lane.max[i], lane.rms[i]) : lane.max[i];
      final low = core ? math.max(lane.min[i], -lane.rms[i]) : lane.min[i];
      final upper = mid - math.max(high, low) * half;
      top.add(Offset(x, upper));
      bottom.add(Offset(x, math.max(mid - math.min(high, low) * half, upper + pixel)));
    }
    return (
      area: Path()..addPolygon([...top, ...bottom.reversed], true),
      edges: Path()
        ..addPolygon(top, false)
        ..addPolygon(bottom, false),
    );
  }

  void _text(Canvas canvas, String value, Offset at, bool right) {
    final painter = TextPainter(
      text: TextSpan(
        text: value,
        style: textStyle.copyWith(
          color: clips && right ? tokens.danger : tokens.textSecondary,
          backgroundColor: tokens.surface2.withValues(alpha: 0.85),
        ),
      ),
      textDirection: TextDirection.ltr,
    )..layout();
    painter.paint(canvas, right ? at - Offset(painter.width, 0) : at);
    painter.dispose();
  }
}
