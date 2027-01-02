// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';

import 'remote_screen_client.dart';
import 'xl_screen.dart';

/// One MPC's live picture for every view of it. The MPC takes one viewer, so the views never
/// connect by themselves: they listen here, and one connection serves them all.
class SharedScreen {
  SharedScreen(this.client, {this.linger = const Duration(seconds: 2)});

  final RemoteScreenClient client;

  /// How long the connection is kept with nobody looking, as while one view gives way to another.
  final Duration linger;

  final _viewers = <StreamController<XlScreen>>{};
  StreamSubscription<XlScreen>? _source;
  Timer? _idle;
  XlScreen? _last;

  Stream<XlScreen> frames() {
    late final StreamController<XlScreen> viewer;
    void showLast() {
      if (_last case final picture? when !viewer.isClosed) viewer.add(picture);
    }

    viewer = StreamController<XlScreen>(
      onListen: () {
        _idle?.cancel();
        _viewers.add(viewer);
        showLast();
        _source ??= client.frames().listen(_picture, onError: _ended, onDone: _ended);
      },
      // A paused view gets no pictures to pile up, only the newest one when it is back.
      onResume: showLast,
      onCancel: () {
        _viewers.remove(viewer);
        _idle?.cancel();
        if (_viewers.isEmpty) _idle = Timer(linger, close);
      },
    );
    return viewer.stream;
  }

  void _picture(XlScreen picture) {
    _last = picture;
    for (final viewer in _viewers) {
      if (!viewer.isPaused) viewer.add(picture);
    }
  }

  void _ended([Object? error, StackTrace? stack]) {
    final viewers = [..._viewers];
    _viewers.clear();
    _drop();
    for (final viewer in viewers) {
      if (error != null) viewer.addError(error, stack);
      unawaited(viewer.close());
    }
  }

  void _drop() {
    _idle?.cancel();
    final source = _source;
    _source = null;
    _last = null;
    // At once: the subscription alone ends only with the next picture.
    client.disconnect();
    if (source != null) unawaited(source.cancel().catchError((Object _) {}));
  }

  /// Ends the connection and every view's stream.
  void close() => _ended();
}
