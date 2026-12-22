// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:typed_data';

import 'package:archive/archive.dart';
import 'package:flutter/foundation.dart' show mapEquals, ValueNotifier;

import 'package:synthyboy_skin_studio/core/bridge_types.dart';
import 'package:synthyboy_skin_studio/core/lossless_json.dart';
import 'package:synthyboy_skin_studio/core/plugin_export_layout.dart';
import 'package:synthyboy_skin_studio/core/skin_projects.dart';
import 'package:synthyboy_skin_studio/core/skin_store.dart';
import 'package:synthyboy_skin_studio/platform/skin_store_default.dart';

import 'xl_device.dart';

import 'package:synthyboy_skin_studio/mpc/xl_plan.dart';

class XlConflict implements Exception {
  XlConflict(this.path, this.previous);
  final String path;
  final Uint8List previous;
  Future<void> archiveJournal() async {
    final bytes = await appStore.read(path);
    if (bytes == null || digest(bytes) != digest(previous)) {
      throw const CoreError('The session has changed. Reconnect.');
    }
    await appStore.writeNew('$path.${DateTime.now().microsecondsSinceEpoch}', bytes);
    await appStore.delete(path);
  }
}

final xlLinked = ValueNotifier<bool>(false);
XlSession? currentSession;

String treeId(Map<String, String> files) => digest(
  utf8.encode(jsonEncode({for (final name in files.keys.toList()..sort()) name: files[name]})),
);

Map<String, String> hashes(PluginFiles files) => {
  for (final e in files.entries)
    if (deviceName(e.key)) e.key: digest(e.value),
};

/// The baseline is independent of working projects, autosave and the rolling
/// device backup. Journal both possible outcomes before the directory swap.
class XlSession {
  XlSession(this.directory, this.original, this.installed, this.state);
  final String directory;
  final PluginFiles original;
  final String installed;
  final Json state;
  String get journal => storeJoin(directory, 'session.json');
  String get archive => storeJoin(directory, state['archive'] as String);
  bool get preview => state['preview'] == true;
  bool get changed => installed != treeId(hashes(original));

  static Future<XlSession> connect(XlDevice xl) async {
    final deviceKey = await xl.identity();
    final dir = storeJoin(storeRoot(), 'mpc-backups/$deviceKey');
    if (currentSession != null && currentSession!.directory != dir) {
      throw const CoreError('Disconnect the previous XL first.');
    }
    await xl.recover();
    final journal = storeJoin(dir, 'session.json');
    final active = await xl.active();
    final id = treeId(active);
    final existing = await appStore.read(journal);
    final Json record;
    if (existing == null) {
      xl.progress('Saving the original XL skin before editing…');
      final files = await checkedDownload(xl, active);
      final archive = Archive();
      for (final e in files.entries) {
        archive.add(ArchiveFile.bytes('Plugin Skins/${e.key}', e.value));
      }
      final bytes = ZipEncoder().encodeBytes(archive);
      final name = 'SynthyBoy-${DateTime.now().microsecondsSinceEpoch}.zip';
      final path = storeJoin(dir, name);
      await appStore.writeNew(path, bytes);
      if (digest((await appStore.read(path))!) != digest(bytes)) {
        throw const CoreError('Local backup verification failed.');
      }
      record = {
        'archive': name,
        'sha': digest(bytes),
        'original': id,
        'active': id,
        'preview': false,
      };
      await appStore.writeNew(journal, utf8.encode(jsonEncode(record)));
    } else {
      record = jsonDecode(utf8.decode(existing)) as Json;
      if (record['pending'] == id) {
        record['active'] = id;
        record['preview'] = record['nextPreview'];
      } else if (record['active'] != id) {
        if (currentSession == null) throw XlConflict(journal, existing);
        throw const CoreError(
          'XL changed outside Studio. Save an MPC backup, then disconnect and keep the installed skin to start a new session.',
        );
      }
      record.remove('pending');
      record.remove('nextPreview');
    }
    final name = record['archive'];
    if (name is! String || !RegExp(r'^SynthyBoy-[0-9]+\.zip$').hasMatch(name)) {
      throw const CoreError('Invalid XL backup record.');
    }
    final saved = await appStore.read(storeJoin(dir, name));
    if (saved == null || digest(saved) != record['sha']) {
      throw const CoreError('The original XL backup is missing or damaged. No changes made.');
    }
    final original = <String, Uint8List>{};
    for (final f in ZipDecoder().decodeBytes(saved)) {
      final path = f.name;
      if (!path.startsWith('Plugin Skins/')) throw const CoreError('Invalid XL archive.');
      original[path.substring('Plugin Skins/'.length)] = f.readBytes()!;
    }
    if (treeId(hashes(original)) != record['original']) {
      throw const CoreError('Original XL resources failed verification.');
    }
    final session = XlSession(dir, original, id, record);
    currentSession = session;
    xlLinked.value = true;
    return session;
  }

  Future<void> prepare(Map<String, String> expected, bool temporary) async {
    state['pending'] = treeId(expected);
    state['nextPreview'] = temporary;
    await appStore.write(journal, utf8.encode(jsonEncode(state)));
  }

  Future<void> complete(Map<String, String> active, bool temporary) async {
    final id = treeId(active);
    state.remove('pending');
    state.remove('nextPreview');
    state['active'] = id;
    state['preview'] = temporary;
    await appStore.write(journal, utf8.encode(jsonEncode(state)));
    currentSession = XlSession(directory, original, id, state);
  }

  Future<void> disconnect() async {
    await appStore.delete(journal);
    currentSession = null;
    xlLinked.value = false;
  }
}

Future<Json> saveXlProject(PluginFiles files, {required bool backup}) async {
  final title =
      'SynthyBoy XL${backup ? " backup" : ""} · ${DateTime.now().toString().substring(0, 19)}';
  return importSkinFiles(
    appStore,
    storeJoin(storeRoot(), 'projects'),
    files,
    skins: const [''],
    source: '',
    kind: 'folder',
    fallback: title,
    studio: true,
  );
}

Future<PluginFiles> checkedDownload(XlDevice xl, Map<String, String> active) async {
  final files = await xl.readResources();
  if (!mapEquals(hashes(files), active) || !mapEquals(await xl.active(), active)) {
    throw const CoreError('XL changed during backup. Reconnect and try again.');
  }
  return files;
}
