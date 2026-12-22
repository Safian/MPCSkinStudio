// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/bridge_types.dart';
import 'package:synthyboy_skin_studio/core/parameter_catalogue.dart';
import 'package:synthyboy_skin_studio/native_host.dart';

void main() {
  test('host slots keep reserved entries and proxies in the original order', () {
    final rows = hostRows('HOST_RESERVED ()\r\nHOST_NATIVE (3)\r\nHOST_ENGINE ("master.volume")', {
      'params': [
        {'key': 'master.volume', 'name': 'Volume'},
      ],
    });
    expect(rows.map((r) => r['index']), [0, 1, 2]);
    expect(rows[1]['metadata'], isNull);
    expect(rows[2]['name'], 'Volume');
    expect(() => hostRows('HOST_NEW (0)', {'params': []}), throwsA(isA<BridgeException>()));
  });

  test('a catalogue only recognizes its own marker and host indices', () {
    final catalogue = ParameterCatalogue.fromHost({
      'name': 'Example',
      'parameters': [
        {'index': 12, 'name': 'Mode'},
      ],
      'pages': {
        'page': {'marker': 'Here', 'values': <String, dynamic>{}},
      },
    });
    final nodes = <Json>[
      {'previewParameter': 12},
    ];
    final page = <String, dynamic>{'nodes': nodes};
    expect(catalogue.pageKey(page), isNull);
    nodes.add({'name': 'Here'});
    expect(catalogue.pageKey(page), 'page');
    nodes.add({'previewParameter': 42});
    expect(catalogue.pageKey(page), isNull);
  });
}
