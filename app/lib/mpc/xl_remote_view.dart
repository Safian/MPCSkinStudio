// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/services.dart' show SystemChrome, SystemUiMode;
import 'package:material_ui/material_ui.dart';

import '../core/studio_log.dart';
import '../state/ui_effect_cubit.dart';
import 'mpc_screen_recorder.dart';
import 'xl_screen.dart';
import 'xl_touch_route.dart';

/// A further button of the view, shown in its toolbar and under an error.
class XlViewAction {
  const XlViewAction({required this.icon, required this.label, required this.onPressed});
  final IconData icon;
  final String label;
  final VoidCallback onPressed;
}

class XlRemoteView extends StatefulWidget {
  const XlRemoteView({
    super.key,
    required this.endpoint,
    required this.frames,
    this.drag,
    this.anchor,
    this.onTap,
    this.onDrag,
    this.title,
    this.captureHint = 'MPC capture unavailable. Check drmgrab and pgrab on the MPC.',
    this.actions = const [],
  });

  final String endpoint;
  final Stream<XlScreen> Function() frames;
  final XlControlDrag? drag;
  final (int, int)? anchor;
  final Future<void> Function(int x, int y)? onTap;
  final Future<void> Function(int x1, int y1, int x2, int y2)? onDrag;
  final String? title;
  final String captureHint;
  final List<XlViewAction> actions;

  @override
  State<XlRemoteView> createState() => _XlRemoteViewState();
}

class _XlRemoteViewState extends State<XlRemoteView> {
  late final AppLifecycleListener _lifecycle;
  StreamSubscription<XlScreen>? _capture;
  ui.Image? _image;
  Timer? _frameExpiry, _markerTimer, _resumeFramesTimer, _dragDebounceTimer, _recElapsedTimer;
  int _generation = 0;
  int? _lastPixelHash;
  Object? _captureError, _touchError;
  (int, Offset)? _press;
  Offset? _dragCurrent;
  Offset? _lastTouchMarker;
  bool _sending = false;
  bool _framesPausedForTouch = false;
  bool _decoding = false;
  bool _touchEnabled = true;
  bool _immersive = false;
  bool _loggedFirstFrame = false;
  bool _savingCapture = false;
  final MpcScreenRecorder _recorder = MpcScreenRecorder();
  Future<void> Function()? _pendingTouchSend;

  void _syncSystemUi(bool fullscreen) {
    if (_immersive == fullscreen) return;
    _immersive = fullscreen;
    unawaited(
      SystemChrome.setEnabledSystemUIMode(
        fullscreen ? SystemUiMode.immersiveSticky : SystemUiMode.edgeToEdge,
      ),
    );
  }

  @override
  void initState() {
    super.initState();
    _lifecycle = AppLifecycleListener(onPause: () => unawaited(_stop()), onResume: _start);
    _start();
  }

  void _start() {
    if (_capture != null) return;
    final generation = ++_generation;
    _loggedFirstFrame = false;
    StudioLog.info('remote', 'XlRemoteView capture started (${widget.endpoint})');
    setState(() => _captureError = null);
    final input = widget.frames();
    _capture = input.listen(
      null,
      onError: (Object error) {
        if (mounted && generation == _generation) _lost(error);
      },
      onDone: () {
        if (mounted && generation == _generation && _captureError == null) {
          _lost('The MPC screen stream ended.');
        }
      },
    );
    final capture = _capture!;
    _decoding = false;
    capture.onData((frame) {
      _decoding = true;
      _syncCapturePause();
      unawaited(
        _show(frame, generation).whenComplete(() {
          if (!identical(_capture, capture)) return;
          _decoding = false;
          _syncCapturePause();
        }),
      );
    });
  }

  /// Frames wait while one is decoding and while the screen is touched. Both share one pause of
  /// the subscription: pauses are counted, so two of them would need two resumes.
  void _syncCapturePause() {
    final capture = _capture;
    if (capture == null) return;
    final wanted = _decoding || _framesPausedForTouch;
    if (wanted == capture.isPaused) return;
    wanted ? capture.pause() : capture.resume();
  }

  void _pauseFramesForInteraction() {
    _resumeFramesTimer?.cancel();
    if (_framesPausedForTouch) return;
    _framesPausedForTouch = true;
    _syncCapturePause();
    _frameExpiry?.cancel();
  }

  void _scheduleResumeFrames() {
    _resumeFramesTimer?.cancel();
    _resumeFramesTimer = Timer(const Duration(milliseconds: 180), () {
      if (!mounted || _press != null || _sending) return;
      _framesPausedForTouch = false;
      _syncCapturePause();
    });
  }

  Future<void> _enqueueTouchSend(Future<void> Function() action, {bool debounce = false}) async {
    _pendingTouchSend = action;
    if (_sending) return;
    if (debounce) {
      _dragDebounceTimer?.cancel();
      _dragDebounceTimer = Timer(const Duration(milliseconds: 70), () {
        unawaited(_drainTouchQueue());
      });
      return;
    }
    _dragDebounceTimer?.cancel();
    await _drainTouchQueue();
  }

  Future<void> _drainTouchQueue() async {
    if (_sending || !mounted) return;
    while (_pendingTouchSend != null && mounted) {
      final next = _pendingTouchSend!;
      _pendingTouchSend = null;
      setState(() {
        _sending = true;
        _touchError = null;
      });
      try {
        final watch = Stopwatch()..start();
        await next();
        StudioLog.info('remote', 'XlRemoteView touch sent', durationMs: watch.elapsedMilliseconds);
      } catch (error) {
        StudioLog.error('remote', 'XlRemoteView touch failed', error: error);
        if (mounted) setState(() => _touchError = error);
      } finally {
        if (mounted) setState(() => _sending = false);
      }
    }
    _scheduleResumeFrames();
  }

  int _pixelSignature(Uint8List pixels) {
    var h = pixels.length;
    for (var i = 0; i < pixels.length; i += 64) {
      h = (h * 0x1000193 ^ pixels[i]) & 0x7fffffff;
    }
    return h;
  }

  Future<void> _show(XlScreen frame, int generation) async {
    final watch = Stopwatch()..start();
    try {
      _frameExpiry?.cancel();
      _frameExpiry = Timer(const Duration(seconds: 3), () {
        if (mounted && generation == _generation) _lost('The MPC stopped sending frames.');
      });

      final sig = _pixelSignature(frame.pixels);
      if (_image != null && sig == _lastPixelHash) {
        return;
      }

      final image = await frame.image();
      if (!mounted || generation != _generation) {
        image.dispose();
        return;
      }
      _lastPixelHash = sig;
      final previous = _image;
      setState(() => _image = image);
      previous?.dispose();
      if (_recorder.isRecording) {
        unawaited(
          frame.png().then((png) {
            if (_recorder.isRecording) return _recorder.addFrame(png);
            return Future<void>.value();
          }).catchError((Object _) {}),
        );
      }
      if (!_loggedFirstFrame) {
        _loggedFirstFrame = true;
        StudioLog.info('remote', 'XlRemoteView first frame rendered', durationMs: watch.elapsedMilliseconds);
      } else if (watch.elapsedMilliseconds >= 250) {
        StudioLog.warn('remote', 'XlRemoteView slow frame decode', durationMs: watch.elapsedMilliseconds);
      }
    } catch (error) {
      if (mounted && generation == _generation) _lost(error);
    }
  }

  Future<void> _takeScreenshot() async {
    final img = _image;
    if (img == null || _savingCapture) return;
    setState(() => _savingCapture = true);
    try {
      final byteData = await img.toByteData(format: ui.ImageByteFormat.png);
      if (byteData == null || !mounted) return;
      final ts = DateTime.now().toIso8601String().replaceAll(':', '-').split('.').first;
      final saved = await MpcScreenRecorder.saveOrShareCapture(
        bytes: byteData.buffer.asUint8List(),
        suggestedFileName: 'mpc_screen_$ts.png',
        mimeType: 'image/png',
      );
      if (saved != null && mounted) {
        showStudioSnackBar(context, saved == 'Shared' ? 'Screenshot shared.' : 'Screenshot saved.');
      }
    } catch (error) {
      if (mounted) showStudioSnackBar(context, 'Screenshot failed: $error');
    } finally {
      if (mounted) setState(() => _savingCapture = false);
    }
  }

  Future<void> _toggleRecording() async {
    if (_savingCapture) return;
    if (_recorder.isRecording) {
      _recElapsedTimer?.cancel();
      _recElapsedTimer = null;
      setState(() => _savingCapture = true);
      try {
        final output = await _recorder.stopAndFinalize();
        if (!mounted) return;
        if (output == null) {
          showStudioSnackBar(context, 'No frames were captured.');
          return;
        }
        final ts = DateTime.now().toIso8601String().replaceAll(':', '-').split('.').first;
        final saved = await MpcScreenRecorder.saveOrShareCapture(
          sourceFilePath: output.path,
          suggestedFileName: 'mpc_recording_$ts.${output.extension}',
          mimeType: output.extension == 'mp4' ? 'video/mp4' : 'video/x-msvideo',
        );
        if (saved != null && mounted) {
          showStudioSnackBar(
            context,
            saved == 'Shared' ? 'Recording shared.' : 'Recording saved (.${output.extension}).',
          );
        }
      } catch (error) {
        if (mounted) showStudioSnackBar(context, 'Recording failed: $error');
      } finally {
        if (mounted) setState(() => _savingCapture = false);
      }
      return;
    }

    if (_image == null) return;
    await _recorder.start();
    try {
      final firstPng = await _image?.toByteData(format: ui.ImageByteFormat.png);
      if (firstPng != null) {
        await _recorder.addFrame(firstPng.buffer.asUint8List());
      }
    } catch (_) {}
    _recElapsedTimer?.cancel();
    _recElapsedTimer = Timer.periodic(const Duration(seconds: 1), (_) {
      if (mounted) setState(() {});
    });
    if (mounted) setState(() {});
  }

  String _formatRecElapsed(Duration d) {
    final mins = d.inMinutes.toString().padLeft(2, '0');
    final secs = (d.inSeconds % 60).toString().padLeft(2, '0');
    return '$mins:$secs';
  }

  void _lost(Object error) {
    StudioLog.error('remote', 'XlRemoteView stream lost', error: error);
    unawaited(_stop());
    setState(() => _captureError = error);
  }

  Future<void> _stop() async {
    ++_generation;
    _lastPixelHash = null;
    final capture = _capture;
    _capture = null;
    _frameExpiry?.cancel();
    _markerTimer?.cancel();
    _resumeFramesTimer?.cancel();
    _dragDebounceTimer?.cancel();
    _framesPausedForTouch = false;
    _pendingTouchSend = null;
    _press = null;
    _dragCurrent = null;
    _lastTouchMarker = null;
    final previous = _image;
    _image = null;
    previous?.dispose();
    if (capture != null) await capture.cancel();
  }

  @override
  void dispose() {
    if (_immersive) {
      _immersive = false;
      unawaited(SystemChrome.setEnabledSystemUIMode(SystemUiMode.edgeToEdge));
    }
    _recElapsedTimer?.cancel();
    unawaited(_recorder.dispose());
    _lifecycle.dispose();
    _markerTimer?.cancel();
    unawaited(_stop());
    super.dispose();
  }

  void _showMarker(Offset pos) {
    _markerTimer?.cancel();
    setState(() => _lastTouchMarker = pos);
    _markerTimer = Timer(const Duration(milliseconds: 400), () {
      if (mounted) setState(() => _lastTouchMarker = null);
    });
  }

  void _down(PointerDownEvent event, double scale) {
    if (_image == null || _press != null || !_touchEnabled) return;
    if (widget.anchor case (final ax, final ay)) {
      final center = Offset(ax * scale, ay * scale);
      if ((event.localPosition - center).distance <= 42 * scale) {
        setState(() {
          _press = (event.pointer, event.localPosition);
          _dragCurrent = event.localPosition;
        });
        _pauseFramesForInteraction();
      }
      return;
    }
    final maxW = XlScreen.width * scale;
    final maxH = XlScreen.height * scale;
    if (event.localPosition.dx >= 0 &&
        event.localPosition.dx <= maxW &&
        event.localPosition.dy >= 0 &&
        event.localPosition.dy <= maxH) {
      setState(() {
        _press = (event.pointer, event.localPosition);
        _dragCurrent = event.localPosition;
      });
      _pauseFramesForInteraction();
    }
  }

  void _move(PointerMoveEvent event, double scale) {
    final press = _press;
    if (press == null || press.$1 != event.pointer) return;
    final clamped = Offset(
      event.localPosition.dx.clamp(0.0, XlScreen.width * scale),
      event.localPosition.dy.clamp(0.0, XlScreen.height * scale),
    );
    setState(() => _dragCurrent = clamped);
  }

  Future<void> _up(PointerUpEvent event, double scale) async {
    final press = _press;
    if (press == null || press.$1 != event.pointer) return;
    setState(() {
      _press = null;
      _dragCurrent = null;
    });
    if (_image == null) {
      _scheduleResumeFrames();
      return;
    }
    if (widget.anchor case (final ax, final ay)) {
      final delta = ((event.localPosition.dy - press.$2.dy) / scale).round().clamp(-90, 90);
      if (delta.abs() < 4 || widget.drag == null) {
        _scheduleResumeFrames();
        return;
      }
      await _enqueueTouchSend(() => widget.drag!(ax, ay, delta), debounce: true);
      return;
    }
    final x1 = (press.$2.dx / scale).round().clamp(0, XlScreen.width - 1);
    final y1 = (press.$2.dy / scale).round().clamp(0, XlScreen.height - 1);
    final x2 = (event.localPosition.dx / scale).round().clamp(0, XlScreen.width - 1);
    final y2 = (event.localPosition.dy / scale).round().clamp(0, XlScreen.height - 1);
    _showMarker(Offset(x2 * scale, y2 * scale));
    final dx = x2 - x1;
    final dy = y2 - y1;
    final isTap = dx * dx + dy * dy < 100;
    if (isTap) {
      await _enqueueTouchSend(() async => await widget.onTap?.call(x1, y1));
    } else {
      await _enqueueTouchSend(
        () async => await widget.onDrag?.call(x1, y1, x2, y2),
        debounce: true,
      );
    }
  }

  @override
  Widget build(BuildContext context) {
    final landscape = MediaQuery.orientationOf(context) == Orientation.landscape;
    final canPop = Navigator.of(context).canPop();
    final fullscreen = (landscape && _touchEnabled) || !canPop;
    _syncSystemUi(landscape && _touchEnabled);

    final screenContent = Center(
      child: _image == null
          ? (_captureError == null
                ? const CircularProgressIndicator()
                : Column(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      Padding(
                        padding: const EdgeInsets.all(12),
                        child: Text(
                          '${widget.captureHint}\n$_captureError',
                          textAlign: TextAlign.center,
                          style: fullscreen ? const TextStyle(color: Colors.white70) : null,
                        ),
                      ),
                      TextButton(onPressed: _start, child: const Text('Retry')),
                      for (final action in widget.actions)
                        TextButton(onPressed: action.onPressed, child: Text(action.label)),
                    ],
                  ))
          : AspectRatio(
              aspectRatio: XlScreen.width / XlScreen.height,
              child: LayoutBuilder(
                builder: (context, bounds) {
                  final scale = bounds.maxWidth / XlScreen.width;
                  return Listener(
                    behavior: HitTestBehavior.opaque,
                    onPointerDown: (event) => _down(event, scale),
                    onPointerMove: (event) => _move(event, scale),
                    onPointerUp: (event) => unawaited(_up(event, scale)),
                    onPointerCancel: (event) {
                      if (_press?.$1 == event.pointer) {
                        setState(() {
                          _press = null;
                          _dragCurrent = null;
                        });
                        _scheduleResumeFrames();
                      }
                    },
                    child: Stack(
                      fit: StackFit.expand,
                      children: [
                        RawImage(image: _image, fit: BoxFit.contain),
                        if (_dragCurrent case final current?)
                          IgnorePointer(
                            child: CustomPaint(
                              painter: _TouchMarkerPainter(
                                current,
                                Theme.of(context).colorScheme.primary,
                                origin: _press?.$2,
                              ),
                            ),
                          )
                        else if (_lastTouchMarker case final marker?)
                          IgnorePointer(
                            child: CustomPaint(
                              painter: _TouchMarkerPainter(
                                marker,
                                Theme.of(context).colorScheme.primary,
                              ),
                            ),
                          ),
                      ],
                    ),
                  );
                },
              ),
            ),
    );

    if (fullscreen) {
      return Scaffold(
        backgroundColor: Colors.black,
        body: Stack(
          fit: StackFit.expand,
          children: [
            Positioned.fill(child: screenContent),
            Positioned(
              top: 8,
              left: 8,
              child: SafeArea(
                child: Material(
                  color: Colors.black.withValues(alpha: 0.45),
                  borderRadius: BorderRadius.circular(20),
                  child: Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      if (canPop)
                        IconButton(
                          tooltip: 'Back',
                          color: Colors.white70,
                          iconSize: 20,
                          visualDensity: VisualDensity.compact,
                          onPressed: () => Navigator.of(context).maybePop(),
                          icon: const Icon(Icons.arrow_back),
                        ),
                      IconButton(
                        tooltip: _touchEnabled ? 'Touch on (tap to disable)' : 'View only (tap to enable touch)',
                        color: _touchEnabled ? Colors.white : Colors.white54,
                        iconSize: 20,
                        visualDensity: VisualDensity.compact,
                        onPressed: () => setState(() => _touchEnabled = !_touchEnabled),
                        icon: Icon(_touchEnabled ? Icons.touch_app : Icons.touch_app_outlined),
                      ),
                      IconButton(
                        tooltip: 'Save screenshot (PNG)',
                        color: Colors.white70,
                        iconSize: 20,
                        visualDensity: VisualDensity.compact,
                        onPressed: _image == null || _savingCapture ? null : () => unawaited(_takeScreenshot()),
                        icon: const Icon(Icons.camera_alt_outlined),
                      ),
                      IconButton(
                        tooltip: _recorder.isRecording ? 'Stop recording' : 'Record screen video',
                        color: _recorder.isRecording ? Colors.redAccent : Colors.white70,
                        iconSize: 20,
                        visualDensity: VisualDensity.compact,
                        onPressed: _image == null || _savingCapture ? null : () => unawaited(_toggleRecording()),
                        icon: Icon(_recorder.isRecording ? Icons.stop_circle : Icons.fiber_manual_record),
                      ),
                      for (final action in widget.actions)
                        IconButton(
                          tooltip: action.label,
                          color: Colors.white70,
                          iconSize: 20,
                          visualDensity: VisualDensity.compact,
                          onPressed: action.onPressed,
                          icon: Icon(action.icon),
                        ),
                      if (_recorder.isRecording)
                        Padding(
                          padding: const EdgeInsets.only(right: 10),
                          child: Text(
                            'REC ${_formatRecElapsed(_recorder.elapsed)}',
                            style: const TextStyle(
                              color: Colors.redAccent,
                              fontSize: 11,
                              fontWeight: FontWeight.w700,
                            ),
                          ),
                        ),
                    ],
                  ),
                ),
              ),
            ),
            if (_touchError != null)
              Positioned(
                bottom: 8,
                left: 16,
                right: 16,
                child: Center(
                  child: Material(
                    color: Colors.black.withValues(alpha: 0.72),
                    borderRadius: BorderRadius.circular(12),
                    child: Padding(
                      padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 6),
                      child: Text(
                        _touchError.toString(),
                        style: const TextStyle(color: Colors.white, fontSize: 12),
                        textAlign: TextAlign.center,
                      ),
                    ),
                  ),
                ),
              ),
          ],
        ),
      );
    }

    return Scaffold(
      appBar: AppBar(
        toolbarHeight: 72,
        title: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Row(
              children: [
                Icon(
                  _image == null ? Icons.monitor_outlined : Icons.sensors,
                  size: 19,
                  color: _image == null ? null : Theme.of(context).colorScheme.primary,
                ),
                const SizedBox(width: 8),
                Flexible(
                  child: Text(
                    _image != null
                        ? (widget.title ?? 'MPC · Live screen')
                        : _captureError != null
                        ? 'MPC · Screen unavailable'
                        : 'MPC · Waiting for screen',
                    style: Theme.of(context).textTheme.titleMedium,
                  ),
                ),
              ],
            ),
            Text(widget.endpoint, style: Theme.of(context).textTheme.bodySmall),
          ],
        ),
        actions: [
          for (final action in widget.actions)
            IconButton(tooltip: action.label, onPressed: action.onPressed, icon: Icon(action.icon)),
          if (_recorder.isRecording)
            Center(
              child: Container(
                margin: const EdgeInsets.only(right: 6),
                padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 3),
                decoration: BoxDecoration(
                  color: Colors.redAccent.withValues(alpha: 0.16),
                  borderRadius: BorderRadius.circular(999),
                  border: Border.all(color: Colors.redAccent.withValues(alpha: 0.5)),
                ),
                child: Text(
                  'REC ${_formatRecElapsed(_recorder.elapsed)}',
                  style: const TextStyle(
                    color: Colors.redAccent,
                    fontSize: 11.5,
                    fontWeight: FontWeight.w700,
                  ),
                ),
              ),
            )
          else if (_savingCapture)
            const Padding(
              padding: EdgeInsets.symmetric(horizontal: 10),
              child: SizedBox(
                width: 16,
                height: 16,
                child: CircularProgressIndicator(strokeWidth: 2),
              ),
            ),
          IconButton(
            tooltip: 'Save screenshot (PNG)',
            onPressed: _image == null || _savingCapture ? null : () => unawaited(_takeScreenshot()),
            icon: const Icon(Icons.camera_alt_outlined),
          ),
          IconButton(
            tooltip: _recorder.isRecording ? 'Stop recording' : 'Record screen video',
            onPressed: _image == null || _savingCapture ? null : () => unawaited(_toggleRecording()),
            icon: Icon(
              _recorder.isRecording ? Icons.stop_circle : Icons.fiber_manual_record,
              color: _recorder.isRecording ? Colors.redAccent : null,
            ),
          ),
          IconButton(
            tooltip: _touchEnabled ? 'Touch control enabled' : 'View only (touch disabled)',
            onPressed: () => setState(() => _touchEnabled = !_touchEnabled),
            icon: Icon(_touchEnabled ? Icons.touch_app : Icons.touch_app_outlined),
          ),
        ],
      ),
      body: SafeArea(
        child: Column(
          children: [
            Expanded(child: screenContent),
            Padding(
              padding: const EdgeInsets.all(12),
              child: Text(
                _touchError?.toString() ??
                    (!_touchEnabled
                        ? 'View only — tap the touch icon to enable control.'
                        : widget.anchor != null
                        ? (_sending
                              ? 'Sending Cutoff drag…'
                              : 'Drag Cutoff up or down on the live screen.')
                        : (_sending
                              ? 'Sending touch…'
                              : 'Tap or drag anywhere on the live screen.')),
                textAlign: TextAlign.center,
              ),
            ),
          ],
        ),
      ),
    );
  }
}

class _TouchMarkerPainter extends CustomPainter {
  _TouchMarkerPainter(this.center, this.color, {this.origin});
  final Offset center;
  final Offset? origin;
  final Color color;

  @override
  void paint(Canvas canvas, Size size) {
    if (origin case final start?) {
      canvas.drawCircle(start, 6, Paint()..color = color.withValues(alpha: 0.45));
      canvas.drawLine(
        start,
        center,
        Paint()
          ..color = color.withValues(alpha: 0.75)
          ..strokeWidth = 2,
      );
    }
    canvas.drawCircle(center, 16, Paint()..color = color.withValues(alpha: 0.28));
    canvas.drawCircle(
      center,
      16,
      Paint()
        ..color = color
        ..style = PaintingStyle.stroke
        ..strokeWidth = 2,
    );
  }

  @override
  bool shouldRepaint(_TouchMarkerPainter old) =>
      old.center != center || old.origin != origin || old.color != color;
}
