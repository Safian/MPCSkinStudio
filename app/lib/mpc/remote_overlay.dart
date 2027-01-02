// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

/// The plugin graphics for the MPC's own screen sharing. The MPC sends only its own rendering;
/// plugins draw on a second display plane, which is read over SSH and laid on top here.
library;

import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:isolate';
import 'dart:typed_data';

import '../core/lossless_json.dart';
import '../core/studio_log.dart';
import 'xl_screen.dart';

/// One picture of the plugin plane and where it sits on the panel.
typedef RemoteOverlay = ({Uint8List plane, int x, int y, bool panelLandscape, bool key61Rotation});

/// Reads the answers of `mpcOverlayCaptureScript`.
class RemoteOverlayReader {
  RemoteOverlayReader(Stream<Uint8List> stdout, {this.key61Rotation = false})
    : _chunks = StreamIterator(stdout);

  static const _maxPlane = 16384 * 1280 + 101;
  final bool key61Rotation;
  final StreamIterator<Uint8List> _chunks;
  var _chunk = Uint8List(0);
  var _offset = 0;

  Future<void> close() => _chunks.cancel();

  Future<void> _refill() async {
    while (_offset == _chunk.length) {
      if (!await _chunks.moveNext()) throw const CoreError('The MPC overlay capture stopped.');
      _chunk = _chunks.current;
      _offset = 0;
    }
  }

  /// [changed] is false when the plane is as before; a null overlay means nothing is shown on it.
  Future<({bool changed, RemoteOverlay? overlay})> next() async {
    final header = <int>[];
    while (true) {
      await _refill();
      final byte = _chunk[_offset++];
      if (byte == 10) break;
      if (header.length == 96) throw const CoreError('Invalid MPC overlay header.');
      header.add(byte);
    }
    final text = ascii.decode(header);
    if (text == 'same') return (changed: false, overlay: null);
    final fields = text.split(' ').map(int.tryParse).toList();
    if (fields.length != 6 || fields.contains(null)) {
      throw const CoreError('Invalid MPC overlay header.');
    }
    final length = fields[0]!;
    if (length < 0 || length > _maxPlane) throw const CoreError('Invalid MPC overlay size.');
    if (fields[1] == 0) return (changed: true, overlay: null);
    final compressed = BytesBuilder(copy: false);
    while (compressed.length < length) {
      await _refill();
      final end = (_offset + length - compressed.length).clamp(_offset, _chunk.length);
      compressed.add(Uint8List.sublistView(_chunk, _offset, end));
      _offset = end;
    }
    final bytes = compressed.takeBytes();
    final plane = await Isolate.run(() => Uint8List.fromList(gzip.decode(bytes)));
    if (plane.length > _maxPlane) throw const CoreError('Invalid MPC overlay size.');
    return (
      changed: true,
      overlay: (
        plane: plane,
        x: fields[2]!,
        y: fields[3]!,
        panelLandscape: fields[4] == XlScreen.width,
        key61Rotation: key61Rotation,
      ),
    );
  }
}

/// [screens] with the latest plugin plane on each, and a new picture when only the plane moved.
/// Without the plane, for example with no grabbers on the MPC, the screens pass through.
Stream<XlScreen> withOverlay(
  Stream<XlScreen> screens,
  Stream<RemoteOverlay?> Function() overlays, {
  void Function(bool shown)? onShown,
}) {
  late final StreamController<XlScreen> out;
  StreamSubscription<XlScreen>? base;
  StreamSubscription<RemoteOverlay?>? top;
  XlScreen? screen;
  RemoteOverlay? overlay;
  Timer? retry;

  void emit() {
    final current = screen;
    if (current == null || out.isPaused) return;
    final plane = overlay;
    try {
      out.add(
        plane == null
            ? current
            : current.withOverlay(
                plane.plane,
                x: plane.x,
                y: plane.y,
                panelLandscape: plane.panelLandscape,
                key61Rotation: plane.key61Rotation,
              ),
      );
    } on CoreError catch (error) {
      StudioLog.warn('remote', 'Plugin graphics could not be drawn: $error');
      overlay = null;
      out.add(current);
    }
  }

  // A failed read hides the graphics only, and is tried again: a page change or an MPC
  // restart can take the display planes away for a while.
  void watch() {
    top = overlays().listen(
      (next) {
        if (identical(next?.plane, overlay?.plane)) return;
        overlay = next;
        onShown?.call(next != null);
        emit();
      },
      onError: (Object error) {
        StudioLog.warn('remote', 'Plugin graphics are unavailable: $error');
        overlay = null;
        onShown?.call(false);
        emit();
      },
      onDone: () => retry = Timer(const Duration(seconds: 5), watch),
    );
    if (out.isPaused) top?.pause();
  }

  out = StreamController<XlScreen>(
    onListen: () {
      base = screens.listen(
        (next) {
          screen = next;
          emit();
        },
        onError: out.addError,
        onDone: out.close,
      );
      watch();
    },
    onPause: () {
      base?.pause();
      top?.pause();
    },
    onResume: () {
      base?.resume();
      top?.resume();
    },
    onCancel: () async {
      retry?.cancel();
      await Future.wait([?base?.cancel(), ?top?.cancel()]);
    },
  );
  return out.stream;
}
