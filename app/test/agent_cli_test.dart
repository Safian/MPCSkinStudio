// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
@TestOn('mac-os || linux')
library;

import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:tuiskindeck/platform/agent_cli.dart';
import 'package:tuiskindeck/platform/ai_http.dart';
import 'package:tuiskindeck/tool_bridge.dart';

void main() {
  late Directory home;

  /// A stand-in for `agy` that prints [output] for a request.
  Map<String, String> fake(String output, {int status = 0}) {
    final program = File('${home.path}/agy')
      ..writeAsStringSync(
        '#!/bin/sh\n'
        'if [ "\$1" = login ]; then exit $status; fi\n'
        '$output\n',
      );
    Process.runSync('chmod', ['+x', program.path]);
    return {'HOME': home.path, 'PATH': home.path};
  }

  Future<String> ask(Map<String, String> environment, {AiHttpCancel? cancel}) => runAgentCli(
    AgentCli.antigravity,
    const [
      {'role': 'user', 'content': 'Hello'},
    ],
    cancel: cancel ?? AiHttpCancel(),
    environment: environment,
  );

  Matcher fails(String text) =>
      throwsA(isA<BridgeException>().having((error) => error.message, 'message', contains(text)));

  String line(String json) => "cat >/dev/null; printf '%s\\n' '$json'";

  setUp(() => home = Directory.systemTemp.createTempSync('agent-cli-test'));
  tearDown(() => home.deleteSync(recursive: true));

  test('returns the answer of a successful run', () async {
    final env = fake(line('{"event":"result","result":{"status":"SUCCESS","response":"Hi"}}'));
    expect(await ask(env), 'Hi');
    expect(await agentCliProblem(AgentCli.antigravity, environment: env), isNull);
  });

  test('names a missing sign-in', () async {
    final env = fake('echo "authentication required" >&2; exit 1', status: 1);
    await expectLater(ask(env), fails('not signed in'));
    expect(await agentCliProblem(AgentCli.antigravity, environment: env), contains('agy login'));
  });

  test('stops a run that used a tool', () async {
    final env = fake(
      line(
        '{"event":"step_update","step_update":{"step_type":"tool","state":"DONE",'
        '"tool_name":"run_command"}}',
      ),
    );
    await expectLater(ask(env), fails('tried to use a tool'));
  });

  test('cancel ends a running request', () async {
    final env = fake('exec sleep 30');
    final cancel = AiHttpCancel();
    final run = expectLater(ask(env, cancel: cancel), fails('Cancelled'));
    await Future<void>.delayed(const Duration(milliseconds: 300));
    cancel.cancel();
    await run;
  }, timeout: const Timeout(Duration(seconds: 20)));
}
