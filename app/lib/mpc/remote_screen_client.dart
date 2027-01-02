// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

/// Client of the MPC's own screen sharing (the Remote Screen preference), protocol version 2:
/// https://github.com/inmusic-software/mpc-sdk/tree/main/features/protocols/screen-sharing
///
/// The picture is the MPC software's own. Graphics that a plugin draws on a separate display
/// plane are not part of it.
library;

import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math';
import 'dart:typed_data';

import 'package:crypto/crypto.dart';

import '../core/lossless_json.dart';
import 'xl_screen.dart';

const remoteScreenPort = 7447;

const _hello = 0x01, _auth = 0x02, _authResult = 0x03, _serverInit = 0x04, _frameUpdate = 0x05;
const _frameAck = 0x06, _ping = 0x09, _pong = 0x0a, _bye = 0x0b, _input = 0x0c;
const _touchDown = 0, _touchMove = 1, _touchUp = 2;

/// Raw, LZ4 and Solid. Without JPEG and Zstandard the server uses LZ4 in their place.
const _codecMask = 0x0b;
const _maxMessage = 64 * 1024 * 1024;

class RemoteScreenClient {
  RemoteScreenClient({
    required this.host,
    required this.password,
    this.port = remoteScreenPort,
    this.silenceLimit = const Duration(seconds: 15),
    this.firstFrameLimit = const Duration(seconds: 10),
  });

  final String host, password;
  final int port;

  /// The server pings after 5 seconds without traffic, so a longer silence means a dead link.
  final Duration silenceLimit;

  /// How long a logged-in connection may take to deliver the first picture.
  final Duration firstFrameLimit;
  _Connection? _connection;

  final _open = <_Connection>{};

  /// Closes the connection now, also while it still logs in.
  void disconnect() {
    for (final connection in [..._open]) {
      connection.close();
    }
  }

  /// One connection per subscription. Emits the whole picture after a change, and once a second
  /// while the screen is still, because the server only sends what changed.
  Stream<XlScreen> frames() async* {
    final connection = _Connection();
    _open.add(connection);
    try {
      await connection.open(host, port, password);
      _connection = connection;
      final sinceLogin = Stopwatch()..start();
      while (true) {
        await connection.changed(const Duration(seconds: 1));
        if (connection.silence > silenceLimit) {
          throw const CoreError('The MPC stopped answering the screen connection.');
        }
        final picture = connection.picture();
        if (picture != null) {
          yield XlScreen(picture);
        } else if (sinceLogin.elapsed > firstFrameLimit) {
          throw const CoreError('The MPC did not send its screen.');
        }
      }
    } finally {
      if (identical(_connection, connection)) _connection = null;
      _open.remove(connection);
      connection.close();
    }
  }

  Future<void> tap(int x, int y) async {
    final connection = _ready();
    connection.touch(_touchDown, x, y);
    await Future<void>.delayed(const Duration(milliseconds: 60));
    connection.touch(_touchUp, x, y);
  }

  Future<void> drag(int x1, int y1, int x2, int y2) async {
    final connection = _ready();
    const steps = 12;
    connection.touch(_touchDown, x1, y1);
    for (var i = 1; i <= steps; i++) {
      await Future<void>.delayed(const Duration(milliseconds: 16));
      connection.touch(_touchMove, x1 + (x2 - x1) * i ~/ steps, y1 + (y2 - y1) * i ~/ steps);
    }
    await Future<void>.delayed(const Duration(milliseconds: 30));
    connection.touch(_touchUp, x2, y2);
  }

  _Connection _ready() {
    final connection = _connection;
    // Checked here too: a paused frame stream does not run the silence check of [frames].
    if (connection == null || connection.ended || connection.silence > silenceLimit) {
      throw const CoreError('The MPC screen is not connected.');
    }
    if (!connection.acceptsTouch) throw const CoreError('The MPC does not accept touch input.');
    return connection;
  }
}

class _Connection {
  Socket? _socket;
  final _buffer = _ByteQueue();
  final _ready = Completer<void>();
  final _clientNonce = Uint8List.fromList(List.generate(16, (_) => Random.secure().nextInt(256)));
  String _password = '';
  Uint8List? _key, _serverNonce;
  Uint8List? _pixels;
  Completer<void>? _signal;
  Object? _error;
  var _dirty = false;
  var _closed = false;
  var _authenticated = false;
  var acceptsTouch = false;
  final _sinceReceived = Stopwatch()..start();

  Duration get silence => _sinceReceived.elapsed;
  bool get ended => _closed || _error != null;

  Future<void> open(String host, int port, String password) async {
    _password = password;
    final Socket socket;
    try {
      socket = await Socket.connect(host, port, timeout: const Duration(seconds: 6));
    } on SocketException {
      throw CoreError(
        'No answer from $host:$port. Switch on Remote Screen on the MPC (Preferences > Enhancements).',
      );
    }
    _socket = socket;
    socket.setOption(SocketOption.tcpNoDelay, true);
    socket.listen(
      _receive,
      onError: (Object error) => _fail(CoreError('The MPC screen connection failed: $error')),
      onDone: () => _fail(const CoreError('The MPC closed the screen connection.')),
    );
    unawaited(socket.done.then<void>((_) {}, onError: (_) {}));
    await _ready.future.timeout(
      const Duration(seconds: 8),
      onTimeout: () => throw const CoreError('The MPC did not answer the screen login.'),
    );
  }

  Future<void> changed(Duration limit) async {
    if (!_dirty && _error == null) {
      final signal = _signal = Completer<void>();
      await signal.future.timeout(limit, onTimeout: () {});
    }
    if (_error case final error?) throw error;
    if (_closed) throw const CoreError('The screen connection was closed.');
  }

  Uint8List? picture() {
    final pixels = _pixels;
    if (pixels == null) return null;
    _dirty = false;
    return Uint8List.fromList(pixels);
  }

  void touch(int kind, int x, int y) {
    final payload = ByteData(9)
      ..setUint8(0, 1)
      ..setUint8(1, kind)
      ..setInt16(3, x.clamp(0, XlScreen.width - 1), Endian.little)
      ..setInt16(5, y.clamp(0, XlScreen.height - 1), Endian.little);
    _send(_input, payload.buffer.asUint8List());
  }

  void close() {
    if (_closed) return;
    _closed = true;
    _socket?.destroy();
    _wake();
  }

  void _send(int type, Uint8List payload) {
    final socket = _socket;
    if (_closed || socket == null) return;
    final header = ByteData(5)
      ..setUint8(0, type)
      ..setUint32(1, payload.length, Endian.little);
    socket.add(header.buffer.asUint8List());
    socket.add(payload);
  }

  void _wake() {
    final signal = _signal;
    _signal = null;
    if (signal != null && !signal.isCompleted) signal.complete();
  }

  void _fail(Object error) {
    if (_closed || _error != null) return;
    _error = error;
    if (!_ready.isCompleted) _ready.completeError(error);
    _wake();
    _socket?.destroy();
  }

  void _receive(Uint8List chunk) {
    if (_closed || _error != null) return;
    _sinceReceived.reset();
    try {
      _buffer.add(chunk);
      while (_buffer.length >= 5) {
        final header = ByteData.sublistView(_buffer.peek(5));
        final length = header.getUint32(1, Endian.little);
        if (length > _maxMessage) throw const CoreError('Invalid MPC screen message.');
        if (_buffer.length < 5 + length) break;
        final type = header.getUint8(0);
        _buffer.take(5);
        _handle(type, _buffer.take(length));
      }
    } on CoreError catch (error) {
      _fail(error);
    } catch (error) {
      _fail(CoreError('Invalid MPC screen data: $error'));
    }
  }

  void _handle(int type, Uint8List payload) {
    final data = ByteData.sublistView(payload);
    switch (type) {
      case _hello:
        if (data.getUint32(0, Endian.little) != 0x52435352 ||
            data.getUint16(4, Endian.little) != 2) {
          throw const CoreError('This MPC uses an unsupported screen sharing version.');
        }
        final nonce = _serverNonce = Uint8List.fromList(payload.sublist(8, 24));
        final key = _key = _deriveKey(_password);
        _send(
          _auth,
          Uint8List.fromList([
            ..._clientNonce,
            ..._proof(key, 'RSCR-client', nonce, _clientNonce),
            _codecMask,
          ]),
        );
      case _authResult:
        if (payload[0] == 0) {
          throw CoreError('The MPC refused the login: ${_shortString(payload, 1)}');
        }
        final key = _key, nonce = _serverNonce;
        if (key == null || nonce == null) throw const CoreError('Invalid MPC screen login.');
        // Without a password on the MPC there is nothing to compare the server's proof with.
        if (_password.isNotEmpty) {
          final expected = _proof(key, 'RSCR-server', nonce, _clientNonce);
          for (var i = 0; i < expected.length; i++) {
            if (payload[1 + i] != expected[i]) {
              throw const CoreError(
                'The device at this address did not prove it knows the password.',
              );
            }
          }
        }
        _authenticated = true;
      case _serverInit:
        _requireLogin();
        final width = data.getUint16(0, Endian.little), height = data.getUint16(2, Endian.little);
        final bits = payload[4];
        final nameLength = payload[11];
        final caps = 12 + nameLength;
        // 32 bits per pixel, blue green red in memory: the only format an MPC sends.
        if (bits != 32 ||
            payload[5] != 16 ||
            payload[7] != 8 ||
            payload[9] != 0 ||
            payload[caps] != 0) {
          throw const CoreError('Unsupported MPC screen format.');
        }
        if (width != XlScreen.width || height != XlScreen.height) {
          throw CoreError('Unsupported MPC screen size: $width × $height.');
        }
        acceptsTouch = payload[caps + 1] & 1 != 0;
        _pixels = null;
        if (!_ready.isCompleted) _ready.complete();
      case _frameUpdate:
        _requireLogin();
        _apply(payload, data);
      case _ping:
        _send(_pong, payload);
      case _bye:
        final reason = _shortString(payload, 0);
        throw CoreError(
          reason == 'server full'
              ? 'Another viewer is already connected to this MPC.'
              : 'The MPC ended the screen sharing: $reason',
        );
    }
  }

  /// A server that skips the login result must not pass for one that proved the password.
  void _requireLogin() {
    if (!_authenticated) throw const CoreError('Invalid MPC screen login.');
  }

  void _apply(Uint8List payload, ByteData data) {
    final count = data.getUint16(5, Endian.little);
    final pixels = _pixels ??= Uint8List(XlScreen.width * XlScreen.height * 4);
    var at = 7;
    for (var i = 0; i < count; i++) {
      final x = data.getUint16(at, Endian.little), y = data.getUint16(at + 2, Endian.little);
      final w = data.getUint16(at + 4, Endian.little), h = data.getUint16(at + 6, Endian.little);
      final codec = payload[at + 8], quantBits = payload[at + 9];
      final length = data.getUint32(at + 10, Endian.little);
      at += 14;
      if (x + w > XlScreen.width || y + h > XlScreen.height || quantBits > 7) {
        throw const CoreError('Invalid MPC screen rectangle.');
      }
      final encoded = Uint8List.sublistView(payload, at, at + length);
      at += length;
      final size = w * h * 4;
      final Uint8List raw;
      switch (codec) {
        case 0:
          if (encoded.length != size) throw const CoreError('Invalid MPC screen rectangle.');
          raw = encoded;
        case 1:
          raw = _lz4(encoded, size);
        case 3:
          if (encoded.length != 4) throw const CoreError('Invalid MPC screen rectangle.');
          raw = Uint8List(size);
          for (var p = 0; p < size; p++) {
            raw[p] = encoded[p & 3];
          }
        default:
          throw CoreError('Unsupported MPC screen codec $codec.');
      }
      final mask = (1 << quantBits) - 1;
      for (var row = 0; row < h; row++) {
        var from = row * w * 4;
        var to = ((y + row) * XlScreen.width + x) * 4;
        for (var column = 0; column < w; column++) {
          for (var c = 0; c < 3; c++) {
            var value = raw[from + c];
            if (quantBits > 0) value = (value & ~mask & 0xff) | (value >> (8 - quantBits));
            pixels[to + c] = value;
          }
          pixels[to + 3] = 255;
          from += 4;
          to += 4;
        }
      }
    }
    _send(_frameAck, Uint8List.sublistView(payload, 0, 4));
    _dirty = true;
    _wake();
  }
}

String _shortString(Uint8List payload, int at) =>
    utf8.decode(payload.sublist(at + 1, at + 1 + payload[at]), allowMalformed: true);

/// PBKDF2-HMAC-SHA256 with one 32-byte block, as the protocol's login asks for.
Uint8List _deriveKey(String password) {
  final hmac = Hmac(sha256, utf8.encode(password));
  var block = hmac.convert([...utf8.encode('remote-screen/v1'), 0, 0, 0, 1]).bytes;
  final key = Uint8List.fromList(block);
  for (var round = 1; round < 10000; round++) {
    block = hmac.convert(block).bytes;
    for (var i = 0; i < key.length; i++) {
      key[i] ^= block[i];
    }
  }
  return key;
}

List<int> _proof(Uint8List key, String label, Uint8List serverNonce, Uint8List clientNonce) =>
    Hmac(sha256, key).convert([...ascii.encode(label), ...serverNonce, ...clientNonce]).bytes;

/// One LZ4 block (not a frame) of a known decoded size.
Uint8List _lz4(Uint8List source, int size) {
  const invalid = CoreError('Invalid MPC screen compression.');
  final out = Uint8List(size);
  var from = 0, to = 0;
  int length(int base) {
    var total = base;
    if (base == 15) {
      int next;
      do {
        next = source[from++];
        total += next;
      } while (next == 255);
    }
    return total;
  }

  while (from < source.length) {
    final token = source[from++];
    final literals = length(token >> 4);
    if (to + literals > size || from + literals > source.length) throw invalid;
    out.setRange(to, to + literals, source, from);
    from += literals;
    to += literals;
    if (from == source.length) break;
    final offset = source[from] | (source[from + 1] << 8);
    from += 2;
    final match = length(token & 15) + 4;
    if (offset == 0 || offset > to || to + match > size) throw invalid;
    // Byte by byte: a match may overlap the bytes it produces.
    for (var i = 0; i < match; i++, to++) {
      out[to] = out[to - offset];
    }
  }
  if (to != size) throw invalid;
  return out;
}

/// Received bytes that are not yet a whole message.
class _ByteQueue {
  var _data = Uint8List(64 * 1024);
  var _start = 0, _end = 0;

  int get length => _end - _start;

  void add(Uint8List chunk) {
    if (_end + chunk.length > _data.length) {
      final needed = length + chunk.length;
      final next = needed > _data.length ? Uint8List(needed * 2) : _data;
      next.setRange(0, length, _data, _start);
      _end = length;
      _start = 0;
      _data = next;
    }
    _data.setRange(_end, _end + chunk.length, chunk);
    _end += chunk.length;
  }

  Uint8List peek(int count) => Uint8List.sublistView(_data, _start, _start + count);

  Uint8List take(int count) {
    final out = _data.sublist(_start, _start + count);
    _start += count;
    return out;
  }
}
