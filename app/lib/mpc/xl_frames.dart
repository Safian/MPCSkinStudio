// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:isolate';
import 'dart:typed_data';

import '../core/lossless_json.dart';
import 'xl_screen.dart';

/// The shared MPC capture script sends an optional new host buffer followed
/// by the current overlay. Both buffers belong to the same scanout sample.
class XlFrames {
  XlFrames(Stream<Uint8List> stdout, {this.key61Rotation = false})
    : _chunks = StreamIterator(stdout);
  static const _maxPlane = 16384 * 1280 + 101;
  final bool key61Rotation;
  final StreamIterator<Uint8List> _chunks;
  var _chunk = Uint8List(0);
  var _offset = 0;
  Uint8List? _host;

  Future<void> close() => _chunks.cancel();

  Future<void> _refill() async {
    while (_offset == _chunk.length) {
      if (!await _chunks.moveNext()) {
        throw const CoreError('The MPC screen capture stopped.');
      }
      _chunk = _chunks.current;
      _offset = 0;
    }
  }

  Future<XlScreen?> next() async {
    final header = <int>[];
    while (true) {
      await _refill();
      final byte = _chunk[_offset++];
      if (byte == 10) break;
      if (header.length == 96) {
        throw const CoreError('Invalid MPC screen frame header.');
      }
      header.add(byte);
    }
    final fields = ascii.decode(header).split(' ').map(int.tryParse).toList();
    if ((fields.length != 4 && fields.length != 6) || fields.contains(null)) {
      throw const CoreError('Invalid MPC screen frame header.');
    }
    final length = fields[0]!, hostSize = fields[1]!, overlayId = fields[2]!;
    final overlayX = fields.length >= 6 ? fields[4]! : 0;
    final overlayY = fields.length >= 6 ? fields[5]! : 0;
    if (length == 0 && hostSize == 0 && overlayId == 0) return null;
    if (length <= 0 ||
        length > 2 * _maxPlane ||
        hostSize < 0 ||
        hostSize > _maxPlane ||
        overlayId < 0) {
      throw const CoreError('Invalid MPC screen frame size.');
    }
    final compressed = BytesBuilder(copy: false);
    while (compressed.length < length) {
      await _refill();
      final remaining = length - compressed.length;
      final end = (_offset + remaining).clamp(_offset, _chunk.length);
      compressed.add(Uint8List.sublistView(_chunk, _offset, end));
      _offset = end;
    }
    final compressedBytes = compressed.takeBytes();
    final bytes = await Isolate.run(() {
      final raw = gzip.decode(compressedBytes);
      if (raw.length > 2 * _maxPlane) {
        throw const CoreError('The MPC screen frame exceeds the transfer limit.');
      }
      return raw is Uint8List ? raw : Uint8List.fromList(raw);
    });
    if (hostSize > bytes.length ||
        bytes.length - hostSize > _maxPlane ||
        (overlayId == 0) != (hostSize == bytes.length)) {
      throw const CoreError('Incomplete MPC screen planes.');
    }
    if (hostSize != 0) _host = Uint8List.fromList(Uint8List.sublistView(bytes, 0, hostSize));
    final host = _host;
    if (host == null) throw const CoreError('The MPC primary frame is missing.');
    final overlayBytes = overlayId == 0
        ? null
        : Uint8List.fromList(Uint8List.sublistView(bytes, hostSize));
    final rotate = key61Rotation;
    final pixels = await Isolate.run(
      () => XlScreen.decode(
        host,
        overlay: overlayBytes,
        key61Rotation: rotate,
        overlayX: overlayX,
        overlayY: overlayY,
      ).pixels,
    );
    return XlScreen(pixels);
  }
}
