// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/services.dart'
    show DeviceOrientation, LogicalKeyboardKey, SystemChrome, SystemUiMode;
import 'package:material_ui/material_ui.dart';

import '../core/studio_log.dart';
import '../platform/platform_info.dart';
import '../state/ui_effect_cubit.dart';
import '../studio_theme.dart';
import '../widgets/page_header.dart';
import 'mpc_screen_recorder.dart';
import 'xl_screen.dart';
import 'xl_touch_route.dart';

/// Puts the MPC's controls around [screen].
typedef HardwareBuilder = Widget Function(
  Widget screen, {
  required VoidCallback onFullScreen,
  required VoidCallback onClose,
  required ValueChanged<bool> onActive,
});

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
    this.captureHint = 'MPC capture unavailable. Check drmgrab and pgrab on the MPC.',
    this.actions = const [],
    this.deviceName,
    this.connection = 'SSH',
    this.headerActions = const [],
    this.hardware,
    this.notice,
  });

  /// The MPC's buttons, pads and knobs, shown beside the picture or below it.
  final HardwareBuilder? hardware;

  /// A line about this view, above the picture.
  final Widget? notice;

  /// The MPC's name in the header, and how its picture arrives.
  final String? deviceName;
  final String connection;

  /// The shell's own buttons, shown in the page header.
  final List<Widget> headerActions;

  final String endpoint;
  final Stream<XlScreen> Function() frames;
  final XlControlDrag? drag;
  final (int, int)? anchor;
  final Future<void> Function(int x, int y)? onTap;
  final Future<void> Function(int x1, int y1, int x2, int y2)? onDrag;
  final String captureHint;
  final List<XlViewAction> actions;

  @override
  State<XlRemoteView> createState() => _XlRemoteViewState();
}

class _XlRemoteViewState extends State<XlRemoteView> {
  late final AppLifecycleListener _lifecycle;
  StreamSubscription<XlScreen>? _capture;
  ui.Image? _image;
  Timer? _frameExpiry,
      _markerTimer,
      _resumeFramesTimer,
      _dragDebounceTimer,
      _recElapsedTimer,
      _retryTimer;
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
  bool _showHardware = true;

  /// Whether the MPC takes the controls; null until the panel has asked it.
  bool? _controlsOn;
  bool _immersive = false;
  bool _fullScreen = false;

  /// Always showing; it draws something only in full screen.
  final OverlayPortalController _overlay = OverlayPortalController()..show();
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
          frame
              .png()
              .then((png) {
                if (_recorder.isRecording) return _recorder.addFrame(png);
                return Future<void>.value();
              })
              .catchError((Object _) {}),
        );
      }
      if (!_loggedFirstFrame) {
        _loggedFirstFrame = true;
        StudioLog.info(
          'remote',
          'XlRemoteView first frame rendered',
          durationMs: watch.elapsedMilliseconds,
        );
      } else if (watch.elapsedMilliseconds >= 250) {
        StudioLog.warn(
          'remote',
          'XlRemoteView slow frame decode',
          durationMs: watch.elapsedMilliseconds,
        );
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
    // The MPC app restarting closes the connection for a while; a taken screen is not asked again.
    if (!'$error'.startsWith('Another viewer')) {
      _retryTimer = Timer(const Duration(seconds: 5), () {
        if (mounted) _start();
      });
    }
  }

  Future<void> _stop() async {
    ++_generation;
    _lastPixelHash = null;
    _retryTimer?.cancel();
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
    _turn(false);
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

  /// A phone turns its picture sideways for full screen, whatever its rotation lock says.
  var _turned = false;

  void _toggleFullScreen() {
    setState(() => _fullScreen = !_fullScreen);
    _turn(_fullScreen && !isDesktop && MediaQuery.sizeOf(context).shortestSide < 600);
  }

  void _turn(bool sideways) {
    if (_turned == sideways) return;
    _turned = sideways;
    unawaited(
      SystemChrome.setPreferredOrientations(
        sideways
            ? const [DeviceOrientation.landscapeLeft, DeviceOrientation.landscapeRight]
            : const [],
      ),
    );
  }

  /// Touch, screenshot, record and full screen, with their names.
  List<Widget> _controls({required bool full, required bool autoFull}) {
    final ready = _image != null && !_savingCapture;
    final recording = _recorder.isRecording;
    return [
      OutlinedButton(
        onPressed: () => setState(() => _touchEnabled = !_touchEnabled),
        child: Text(_touchEnabled ? 'Touch: on' : 'Touch: off'),
      ),
      OutlinedButton(
        onPressed: ready ? () => unawaited(_takeScreenshot()) : null,
        child: const Text('Screenshot'),
      ),
      OutlinedButton(
        onPressed: ready ? () => unawaited(_toggleRecording()) : null,
        style: recording ? OutlinedButton.styleFrom(foregroundColor: context.studio.danger) : null,
        child: Text(recording ? 'Stop ${_formatRecElapsed(_recorder.elapsed)}' : 'Record'),
      ),
      if (widget.hardware != null)
        OutlinedButton(
          onPressed: () => setState(() => _showHardware = !_showHardware),
          child: Text(_showHardware ? 'Controls: on' : 'Controls: off'),
        ),
      // A phone held sideways is full screen until it is turned back.
      if (!autoFull)
        OutlinedButton(
          onPressed: _toggleFullScreen,
          child: Text(full ? 'Exit full screen' : 'Full screen'),
        ),
    ];
  }

  String get _statusText {
    if (_touchError != null) return _touchError.toString();
    if (!_touchEnabled) return 'View only. Turn touch on to control the MPC.';
    if (widget.anchor != null) {
      return _sending ? 'Sending Cutoff drag…' : 'Drag Cutoff up or down on the live screen.';
    }
    if (_sending) return 'Sending touch…';
    return isDesktop ? 'Click is a tap, drag is a swipe.' : 'Tap and swipe as on the MPC.';
  }

  /// The picture; nothing of the app is drawn over it. [framed] gives it a black edge of its
  /// own; without one it fills the place it is given, such as a display in a photo.
  Widget _buildPicture(StudioTokens tokens, {bool framed = true}) {
    // The same shape before the picture arrives, so that nothing behind it shows.
    Widget unframed(Widget child) => Center(
      child: AspectRatio(
        aspectRatio: XlScreen.width / XlScreen.height,
        child: ColoredBox(color: Colors.black, child: child),
      ),
    );
    if (_image == null) {
      final waiting = Center(
        child: _captureError == null
            ? const CircularProgressIndicator()
            : SingleChildScrollView(
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    Padding(
                      padding: const EdgeInsets.all(12),
                      child: Text(
                        // A taken screen needs no advice about switching anything on.
                        '$_captureError'.startsWith('Another viewer')
                            ? '$_captureError'
                            : '${widget.captureHint}\n$_captureError',
                        textAlign: TextAlign.center,
                        style: framed ? tokens.body : tokens.body.copyWith(color: Colors.white70),
                      ),
                    ),
                    TextButton(onPressed: _start, child: const Text('Retry')),
                  ],
                ),
              ),
      );
      return framed ? waiting : unframed(waiting);
    }
    final live = LayoutBuilder(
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
              // Where the finger or the pointer is, while it touches.
              if (_dragCurrent case final current?)
                IgnorePointer(
                  child: CustomPaint(
                    painter: _TouchMarkerPainter(current, tokens.accent, origin: _press?.$2),
                  ),
                )
              else if (_lastTouchMarker case final marker?)
                IgnorePointer(
                  child: CustomPaint(painter: _TouchMarkerPainter(marker, tokens.accent)),
                ),
            ],
          ),
        );
      },
    );
    if (!framed) return unframed(live);
    return Center(
      child: Container(
        padding: const EdgeInsets.all(6),
        decoration: BoxDecoration(
          color: Colors.black,
          borderRadius: BorderRadius.circular(tokens.radiusMd),
        ),
        child: AspectRatio(aspectRatio: XlScreen.width / XlScreen.height, child: live),
      ),
    );
  }

  Widget _buildStatusLine(StudioTokens tokens, {required bool narrow}) => Container(
    width: double.infinity,
    padding: EdgeInsets.symmetric(horizontal: tokens.spaceLg, vertical: tokens.spaceXs),
    decoration: BoxDecoration(
      border: Border(top: BorderSide(color: tokens.borderSubtle)),
    ),
    child: Wrap(
      alignment: WrapAlignment.spaceBetween,
      crossAxisAlignment: WrapCrossAlignment.center,
      spacing: tokens.spaceMd,
      children: [
        Text(
          _statusText,
          style: tokens.caption.copyWith(color: _touchError == null ? null : tokens.danger),
        ),
        Wrap(
          crossAxisAlignment: WrapCrossAlignment.center,
          spacing: tokens.spaceSm,
          children: [
            for (final action in widget.actions)
              TextButton.icon(
                onPressed: action.onPressed,
                icon: Icon(action.icon, size: 15),
                label: Text(action.label),
              ),
            if (!narrow)
              Text(
                '${widget.connection} · ${widget.endpoint} · ${XlScreen.width}×${XlScreen.height}',
                style: tokens.mono.copyWith(color: tokens.textMuted),
              ),
          ],
        ),
      ],
    ),
  );

  /// The picture, among the hardware controls while they are shown.
  Widget _buildStage(StudioTokens tokens, {required bool narrow}) {
    final hardware = widget.hardware;
    if (hardware != null && _showHardware) {
      return hardware(
        _buildPicture(tokens, framed: false),
        onFullScreen: _toggleFullScreen,
        onActive: (on) {
          if (mounted && on != _controlsOn) setState(() => _controlsOn = on);
        },
        onClose: () {
          final navigator = Navigator.of(context);
          if (navigator.canPop()) {
            unawaited(navigator.maybePop());
          } else {
            setState(() => _showHardware = false);
          }
        },
      );
    }
    return Padding(
      padding: EdgeInsets.all(narrow ? tokens.spaceSm : tokens.spaceXl),
      child: _buildPicture(tokens),
    );
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final size = MediaQuery.sizeOf(context);
    // With working controls shown, a phone held sideways has its own layout for them.
    final autoFull =
        !isDesktop &&
        (widget.hardware == null || !_showHardware || _controlsOn == false) &&
        size.shortestSide < 600 &&
        MediaQuery.orientationOf(context) == Orientation.landscape;
    final full = autoFull || _fullScreen;
    final narrow = size.width < 600;
    final canPop = Navigator.of(context).canPop();
    _syncSystemUi(full);

    final state = _image != null
        ? 'Live'
        : _captureError != null
        ? 'Unavailable'
        : 'Connecting';
    final name = widget.deviceName;
    final controls = _controls(full: full, autoFull: autoFull);

    final page = Scaffold(
      backgroundColor: tokens.surface1,
      body: SafeArea(
        child: Column(
          children: [
            PageHeader(
              title: 'Screen',
              // A phone has room for the title only; the device picker names the MPC.
              chip: size.width < 720 ? null : (name == null ? state : '$state · $name'),
              chipColor: _image != null
                  ? tokens.success
                  : (_captureError != null ? tokens.danger : null),
              actions: [
                if (canPop) const BackButton(),
                if (!narrow) ...controls,
                ...widget.headerActions,
              ],
            ),
            ?widget.notice,
            Expanded(child: _buildStage(tokens, narrow: narrow)),
            if (narrow && !isDesktop)
              Padding(
                padding: EdgeInsets.all(tokens.spaceSm),
                child: Text('Turn the phone sideways for full screen', style: tokens.caption),
              ),
            _buildStatusLine(tokens, narrow: narrow),
            if (narrow)
              Padding(
                padding: EdgeInsets.fromLTRB(tokens.spaceMd, 0, tokens.spaceMd, tokens.spaceSm),
                child: Row(
                  children: [
                    // Full screen comes from turning the phone.
                    for (final (index, button)
                        in controls.take(controls.length - (isDesktop ? 0 : 1)).indexed) ...[
                      if (index > 0) SizedBox(width: tokens.spaceSm),
                      Expanded(child: button),
                    ],
                  ],
                ),
              ),
          ],
        ),
      ),
    );

    return OverlayPortal(
      controller: _overlay,
      overlayLocation: OverlayChildLocation.rootOverlay,
      overlayChildBuilder: (_) => full
          ? CallbackShortcuts(
              bindings: {
                const SingleActivator(LogicalKeyboardKey.escape): () => _toggleFullScreen(),
              },
              child: Focus(
                autofocus: true,
                child: Material(
                  color: Colors.black,
                  child: SafeArea(
                    child: _turned
                        ? Stack(
                            children: [
                              Positioned.fill(child: _buildPicture(tokens)),
                              Positioned(
                                top: 8,
                                right: 8,
                                child: IconButton.outlined(
                                  tooltip: 'Exit full screen',
                                  onPressed: _toggleFullScreen,
                                  icon: Icon(Icons.close, color: tokens.accent),
                                ),
                              ),
                            ],
                          )
                        : Column(
                            children: [
                              Padding(
                                padding: EdgeInsets.all(tokens.spaceXs),
                                child: FittedBox(
                                  fit: BoxFit.scaleDown,
                                  child: Row(
                                    mainAxisSize: MainAxisSize.min,
                                    children: [
                                      if (canPop) const BackButton(),
                                      for (final control in controls) ...[
                                        SizedBox(width: tokens.spaceSm),
                                        control,
                                      ],
                                      for (final action in widget.actions)
                                        IconButton(
                                          tooltip: action.label,
                                          onPressed: action.onPressed,
                                          icon: Icon(action.icon),
                                        ),
                                    ],
                                  ),
                                ),
                              ),
                              Expanded(child: _buildPicture(tokens)),
                              if (_touchError != null)
                                Text(
                                  _touchError.toString(),
                                  style: tokens.caption.copyWith(color: tokens.danger),
                                ),
                            ],
                          ),
                  ),
                ),
              ),
            )
          : const SizedBox.shrink(),
      child: full ? const SizedBox.expand() : page,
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
