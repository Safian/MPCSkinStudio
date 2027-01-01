// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
@TestOn('linux || mac-os')
library;

import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:tuiskindeck/mpc/lan_device.dart';

void main() {
  Future<Process> sh(String command) => Process.start('sh', ['-c', endOnHangUp(command)]);

  test('the output and status of the command come through', () async {
    final process = await sh('printf hello');
    expect(await process.stdout.transform(utf8.decoder).join(), 'hello');
    expect(await process.exitCode, 0);
    final failing = await sh('false');
    expect(await failing.exitCode, 1);
  });

  test('closing the input ends a command that would run on', () async {
    final process = await sh('sleep 30');
    await process.stdin.close();
    expect(await process.exitCode.timeout(const Duration(seconds: 5)), isNot(0));
  });
}
