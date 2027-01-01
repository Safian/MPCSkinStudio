// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:tuiskindeck/mpc/mpc_file_transport.dart';

Future<ProcessResult> _run(String script) async {
  final shell = await Process.start('sh', ['-s']);
  shell.stdin.write(script);
  await shell.stdin.close();
  final out = await shell.stdout.transform(utf8.decoder).join();
  final err = await shell.stderr.transform(utf8.decoder).join();
  return ProcessResult(shell.pid, await shell.exitCode, out, err);
}

void main() {
  test('an original is copied under a free name and nothing is overwritten', () async {
    final dir = await Directory.systemTemp.createTemp('originals_');
    addTearDown(() => dir.delete(recursive: true));
    final source = File("${dir.path}/it's a kick.wav")..writeAsStringSync('audio');
    final taken = File("${dir.path}/it's a kick_original.wav")..writeAsStringSync('older copy');

    final result = await _run(keepOriginalScript(source.path));

    expect(result.exitCode, 0, reason: '${result.stderr}');
    expect((result.stdout as String).trim(), "${dir.path}/it's a kick_original_2.wav");
    expect(File("${dir.path}/it's a kick_original_2.wav").readAsStringSync(), 'audio');
    expect(taken.readAsStringSync(), 'older copy');
    expect(source.readAsStringSync(), 'audio');

    final missing = await _run(keepOriginalScript('${dir.path}/gone.wav'));
    expect(missing.exitCode, isNot(0));
    expect(File('${dir.path}/gone_original.wav').existsSync(), isFalse);
  }, testOn: '!windows');
}
