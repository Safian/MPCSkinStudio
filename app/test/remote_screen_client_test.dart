// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
@TestOn('vm')
library;

import 'dart:io';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:tuiskindeck/core/lossless_json.dart';
import 'package:tuiskindeck/mpc/remote_screen_client.dart';
import 'package:tuiskindeck/mpc/xl_screen.dart';

List<int> _message(int type, List<int> payload) {
  final header = ByteData(5)
    ..setUint8(0, type)
    ..setUint32(1, payload.length, Endian.little);
  return [...header.buffer.asUint8List(), ...payload];
}

final _hello = _message(0x01, [0x52, 0x53, 0x43, 0x52, 2, 0, 0, 0, ...List.filled(16, 7)]);
final _loginAccepted = _message(0x03, [1, ...List.filled(32, 0)]);
final _serverInit = _message(0x04, [
  XlScreen.width & 255, XlScreen.width >> 8, XlScreen.height & 255, XlScreen.height >> 8,
  32, 16, 0, 8, 0, 0, 0, 0, // bit depth, channel shifts and an empty name
  0, 1, // capabilities: touch accepted
]);

/// A server that says its lines as soon as a viewer connects and then stays silent.
Future<ServerSocket> _serve(List<List<int>> messages) async {
  final server = await ServerSocket.bind(InternetAddress.loopbackIPv4, 0);
  server.listen((socket) {
    socket.listen((_) {}, onError: (_) {});
    for (final message in messages) {
      socket.add(message);
    }
  });
  addTearDown(server.close);
  return server;
}

RemoteScreenClient _client(ServerSocket server, {int silence = 2, int firstFrame = 5}) =>
    RemoteScreenClient(
      host: server.address.address,
      port: server.port,
      password: '',
      silenceLimit: Duration(seconds: silence),
      firstFrameLimit: Duration(seconds: firstFrame),
    );

Matcher _error(String text) =>
    throwsA(isA<CoreError>().having((error) => '$error', 'message', contains(text)));

void main() {
  test('a silent link ends the stream instead of repeating the last picture', () async {
    final emptyUpdate = _message(0x05, [0, 0, 0, 0, 0, 0, 0]);
    final server = await _serve([_hello, _loginAccepted, _serverInit, emptyUpdate]);

    await expectLater(_client(server).frames().drain<void>(), _error('stopped answering'));
  });

  test('a login without any picture ends the stream', () async {
    final server = await _serve([_hello, _loginAccepted, _serverInit]);

    final client = _client(server, silence: 30, firstFrame: 1);

    await expectLater(client.frames().drain<void>(), _error('did not send'));
  });

  test('a server cannot skip the login result', () async {
    final server = await _serve([_hello, _serverInit]);

    await expectLater(_client(server).frames().drain<void>(), _error('Invalid MPC screen login'));
  });
}
