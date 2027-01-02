import 'dart:async';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:tuiskindeck/mpc/remote_screen_client.dart';
import 'package:tuiskindeck/mpc/shared_screen.dart';
import 'package:tuiskindeck/mpc/xl_screen.dart';

class _Client extends RemoteScreenClient {
  _Client() : super(host: 'mpc', password: '');

  var connections = 0, closed = 0;
  late StreamController<XlScreen> server;

  @override
  Stream<XlScreen> frames() {
    connections++;
    server = StreamController<XlScreen>();
    return server.stream;
  }

  @override
  void disconnect() => closed++;
}

final _picture = XlScreen(Uint8List(XlScreen.width * XlScreen.height * 4));

void main() {
  test('views share one connection, and a later view gets the picture at once', () async {
    final client = _Client();
    final screen = SharedScreen(client, linger: const Duration(milliseconds: 50));
    var first = 0, second = 0;
    final one = screen.frames().listen((_) => first++);
    client.server.add(_picture);
    await pumpEventQueue();
    final two = screen.frames().listen((_) => second++);
    await pumpEventQueue();
    expect((client.connections, first, second), (1, 1, 1));

    // One view gives way to another.
    await one.cancel();
    await two.cancel();
    final three = screen.frames().listen((_) {});
    await Future<void>.delayed(const Duration(milliseconds: 100));
    expect((client.connections, client.closed), (1, 0));

    await three.cancel();
    await Future<void>.delayed(const Duration(milliseconds: 100));
    expect(client.closed, 1);
  });

  test('an address that does not answer ends in an error, not in waiting', () async {
    final screen = SharedScreen(RemoteScreenClient(host: '192.0.2.1', password: ''));
    await expectLater(
      screen.frames(),
      emitsInOrder([emitsError(predicate((e) => '$e'.contains('No answer'))), emitsDone]),
    );
  }, timeout: const Timeout(Duration(seconds: 20)));

  test('a view that pauses for every picture it draws gets each picture once', () async {
    final client = _Client();
    final screen = SharedScreen(client);
    var drawn = 0;
    late final StreamSubscription<XlScreen> view;
    view = screen.frames().listen((_) {
      // The same picture given back would loop in microtasks, which no timer interrupts.
      if (++drawn > 50) {
        unawaited(view.cancel());
        return;
      }
      view.pause();
      scheduleMicrotask(view.resume);
    });
    client.server.add(_picture);
    await pumpEventQueue();
    expect(drawn, 1);

    // One that came while it was drawing still reaches it.
    view.pause();
    client.server.add(_picture);
    await pumpEventQueue();
    view.resume();
    await pumpEventQueue();
    expect(drawn, 2);
    screen.close();
  });

  test('a lost connection reaches every view, and the next one connects again', () async {
    final client = _Client();
    final screen = SharedScreen(client);
    final errors = <Object>[];
    screen.frames().listen((_) {}, onError: errors.add);
    screen.frames().listen((_) {}, onError: errors.add);
    client.server.addError('gone');
    await pumpEventQueue();
    expect(errors, ['gone', 'gone']);
    screen.frames().listen((_) {});
    expect(client.connections, 2);
    screen.close();
  });
}
