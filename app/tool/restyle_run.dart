// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Runs the restyle agent on a skin with a model behind a command line tool, and writes the result and a step log.
// The engine's drawing is needed, so it runs under flutter:
//
//   RESTYLE_SKIN=<skin folder> RESTYLE_OUT=<new folder> RESTYLE_BRIEF=<brief.json> \
//   RESTYLE_MODEL='<command that reads a prompt on stdin and prints the reply>' \
//   flutter test tool/restyle_run.dart
//
// brief.json (paths relative to it): {"request": text, "faults": [text], "references": [picture path],
//              "themePairs": [[ink token, ground token, label]], "spec": earlier spec.json path}
import 'dart:convert';
import 'dart:io';

import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:tuiskindeck/core/scene/restyle.dart';
import 'package:tuiskindeck/core/scene/restyle_agent.dart';
import 'package:tuiskindeck/scene/restyle_renderer.dart';
import 'package:tuiskindeck/scene/scene_elements.dart';

String _env(String name) =>
    Platform.environment[name] ??
    (throw StateError('Set $name; see the head of tool/restyle_run.dart'));

/// The conversation as one prompt; pictures are files the tool is told to open.
Future<String> _ask(List<Map<String, dynamic>> messages, Directory work, String command) async {
  final prompt = StringBuffer();
  for (final message in messages) {
    prompt.writeln('## ${message['role']}\n${message['content']}\n');
  }
  final process = await Process.start('/bin/sh', ['-c', command], workingDirectory: work.path);
  process.stdin.write(prompt);
  await process.stdin.close();
  final reply = process.stdout.transform(utf8.decoder).join();
  final errors = process.stderr.transform(utf8.decoder).join();
  if (await process.exitCode != 0) throw StateError('The model command failed: ${await errors}');
  return reply;
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  testWidgets('restyle', (tester) async {
    await tester.runAsync(() async {
      final loader = FontLoader(sceneFont);
      for (final weight in ['Regular', 'Bold']) {
        final bytes = File('assets/fonts/TitilliumWeb-$weight.ttf').readAsBytesSync();
        loader.addFont(Future.value(ByteData.sublistView(bytes)));
      }
      await loader.load();

      final skin = Directory(_env('RESTYLE_SKIN'));
      final out = Directory(_env('RESTYLE_OUT'));
      if (out.existsSync()) throw StateError('${out.path} already exists');
      final log = Directory('${out.path}/log')..createSync(recursive: true);
      final files = <String, Uint8List>{
        for (final file in skin.listSync(recursive: true).whereType<File>())
          file.path.substring(skin.path.length + 1).replaceAll(r'\', '/'): file.readAsBytesSync(),
      };
      final briefFile = File(_env('RESTYLE_BRIEF')).absolute;
      final brief = jsonDecode(briefFile.readAsStringSync()) as Map<String, dynamic>;
      File beside(String path) => File.fromUri(briefFile.uri.resolve(path));
      final command = _env('RESTYLE_MODEL');

      var pictures = 0, step = 0;
      final spec = brief['spec'] as String?;
      final agent = RestyleAgent(
        model: (messages, _) => _ask(messages, log, command),
        decode: restylePixels,
        repaint: (files, spec) =>
            repaintSkin(files, spec, File('assets/scene/scene.schema.json').readAsStringSync()),
        render: (files, {only}) => restylePages(files, only: only),
        imageMessage: (text, png) {
          final name = 'picture-${pictures++}.png';
          File('${log.path}/$name').writeAsBytesSync(png);
          return {'role': 'user', 'content': '$text: open the image file $name'};
        },
        log: (entry) {
          final name = '${log.path}/step-${step++}';
          File('$name.json').writeAsStringSync(
            const JsonEncoder.withIndent(' ').convert({
              'step': entry.step,
              'sent': entry.sent,
              'reply': entry.reply,
              'findings': entry.findings,
            }),
          );
          if (entry.picture != null) File('$name.png').writeAsBytesSync(entry.picture!);
          // ignore: avoid_print
          print('step $step ${entry.step}: ${entry.findings.length} findings');
        },
      );
      final result = await agent.run(
        files,
        RestyleJob(
          request: brief['request'] as String,
          faults: [...?(brief['faults'] as List?)?.cast<String>()],
          references: [
            for (final path in (brief['references'] as List? ?? const []))
              beside(path as String).readAsBytesSync(),
          ],
          pairs: [
            for (final pair in (brief['themePairs'] as List? ?? const []))
              ThemePair(pair[0] as String, pair[1] as String, pair[2] as String),
          ],
          materials: restyleMaterials,
          spec: spec == null ? null : beside(spec).readAsStringSync(),
        ),
      );

      for (final e in result.files.entries) {
        File('${out.path}/skin/${e.key}')
          ..createSync(recursive: true)
          ..writeAsBytesSync(e.value);
      }
      File('${out.path}/spec.json').writeAsStringSync(result.spec);
      File('${out.path}/findings.txt').writeAsStringSync(
        '${result.note}\n\n${result.findings.isEmpty ? 'No findings.' : result.findings.join('\n')}\n',
      );
      for (final (number, (_, png)) in (await restylePages(result.files, limit: 99)).indexed) {
        File('${out.path}/page-$number.png').writeAsBytesSync(png);
      }
    });
  }, timeout: const Timeout(Duration(minutes: 60)));
}
