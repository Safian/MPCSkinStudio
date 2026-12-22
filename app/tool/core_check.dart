// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Usage: dart run tool/core_check.dart PLAN.json OUT_DIR
// Runs the steps of a plan written by tools/reference/core_parity.py through DartToolBridge on real files and
// writes OUT_DIR/step-NN snapshots plus OUT_DIR/results.json. Called by core_parity.py; not meant to be run by hand.
import 'dart:convert';
import 'dart:io';

import 'package:synthyboy_skin_studio/core/dart_bridge.dart';
import 'package:synthyboy_skin_studio/core/skin_core.dart';
import 'package:synthyboy_skin_studio/core/skin_store_io.dart';

Future<void> main(List<String> args) async {
  if (args.length != 2 || args.contains('--help')) {
    stderr.writeln('Usage: dart run tool/core_check.dart PLAN.json OUT_DIR');
    exit(args.contains('--help') ? 0 : 2);
  }
  final plan = jsonDecode(File(args[0]).readAsStringSync()) as Map<String, dynamic>;
  final out = args[1];
  final kit = SdkKit.parse(File('assets/sdk_widgets.json').readAsStringSync());
  final bridge = DartToolBridge(IoSkinStore(), kit);
  final steps = (plan['steps'] as List).cast<Map<String, dynamic>>();
  final revisions = <String>[];
  var current = '';
  String folder(int n) => '$out/step-${n.toString().padLeft(2, '0')}';
  for (var n = 0; n < steps.length; n++) {
    final step = steps[n];
    final output = folder(n);
    final Map<String, dynamic> result;
    switch (step['kind']) {
      case 'blank':
        await bridge.call('blankSkin', {'output': output});
        revisions.add(await bridge.core.revision(output));
        current = output;
        continue;
      case 'edits':
        result = await bridge.call('applyEdits', {
          'source': current,
          'output': output,
          'revision': revisions.last,
          'tab': step['tab'],
          'screen': step['screen'],
          'edits': step['payload'],
        }) as Map<String, dynamic>;
      default:
        result = await bridge.call('restructurePages', {
          'source': current,
          'output': output,
          'revision': revisions.last,
          'operation': step['payload'],
        }) as Map<String, dynamic>;
    }
    revisions.add(result['revision'] as String);
    current = output;
  }
  final results = <String, dynamic>{
    'revisions': revisions,
    'kit': await bridge.call('kitCatalogue'),
    'factory': await bridge.call('componentFactory', {'source': current}),
    'audit': await bridge.call('auditLayout', {
      'source': current,
      'revision': revisions.last,
      'tab': 0,
      'screen': 0,
    }),
    'definitions': await bridge.call('definitionCatalogue', {'source': current}),
    'projection': await bridge.call('renderProjection', {'source': current, 'tab': 0, 'screen': 0}),
    'parameters': await bridge.call('resolveParameters', {
      'indices': [0, 300, 4095],
    }),
  };
  File('$out/results.json').writeAsStringSync(jsonEncode(results));
}
