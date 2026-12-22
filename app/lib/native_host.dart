// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';
import 'dart:isolate';

import 'package:path/path.dart' as p;

import 'core/bridge_types.dart';
import 'core/lossless_json.dart' show CoreError;
import 'core/skin_document.dart' show resolveParameters;

/// The host table includes UI proxies and reserved slots. Never renumber them
/// by filtering down to DSP entries or by ordering the metadata instead.
List<Json> hostRows(String table, Json parameters) {
  final entries = parameters['params'];
  if (entries is! List) throw const BridgeException('Missing engine metadata.');
  final engine = {for (final row in entries.whereType<Json>()) row['key']: row};
  final pattern = RegExp(r'^HOST_(ENGINE|NATIVE|PLAY|Q|PAD|OVERLAY|RESERVED) \((.*)\)$');
  final rows = <Json>[];
  for (final line in const LineSplitter().convert(table)) {
    if (!line.trimLeft().startsWith('HOST_')) continue;
    final match = pattern.firstMatch(line.trim());
    if (match == null) {
      throw const BridgeException('Unsupported host entry. Check the bundled host table.');
    }
    final symbol = match[2]!.replaceAll(RegExp(r'^"|"$'), '');
    final data = engine[symbol];
    rows.add({
      'index': rows.length,
      'block': match[1]!.toLowerCase(),
      'symbol': symbol,
      'name': data?['name'] ?? symbol,
      'metadata': data,
    });
  }
  if (rows.isEmpty) throw const BridgeException('The bundled host table is empty.');
  return rows;
}

Future<List<Json>> nativeHostParameters(String? root, Json args) async {
  if (root == null) throw const BridgeException('No bundled host table.');
  try {
    final rows = await Isolate.run(() {
      final table = File(p.join(root, 'shell-mpc', 'host_list.inc')).readAsStringSync();
      final data = jsonDecode(File(p.join(root, 'docs', 'params.json')).readAsStringSync());
      if (data is! Json) throw const BridgeException('Invalid engine metadata.');
      return hostRows(table, data);
    });
    return resolveParameters(args, rows);
  } on CoreError catch (e) {
    throw BridgeException(e.message);
  } on FileSystemException catch (e) {
    throw BridgeException(e.toString());
  } on FormatException catch (e) {
    throw BridgeException(e.message);
  }
}
