// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:typed_data';

import 'package:archive/archive.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/github_exchange.dart';
import 'package:synthyboy_skin_studio/core/skin_projects.dart';
import 'package:synthyboy_skin_studio/core/dart_bridge.dart';
import 'package:synthyboy_skin_studio/core/skin_core.dart';

GitHubResponse response(Object? body, {int status = 200, Map<String, String> headers = const {}}) =>
    (status: status, headers: headers, body: Uint8List.fromList(utf8.encode(jsonEncode(body))));

void main() {
  test('private archive requests only send their token to the API host', () async {
    final client = GitHubExchange(
      GitHubRepository.parse('https://github.com/Test/Skins.git'),
      token: 'example',
      request: (method, uri, headers, body, limit) async {
        if (uri.host == 'api.github.com') {
          expect(uri.pathSegments, ['repos', 'Test', 'Skins', 'zipball', 'test/branch']);
          expect(headers['Authorization'], 'Bearer example');
          return response(
            null,
            status: 302,
            headers: {'location': 'https://codeload.github.com/Test/Skins/zip/token'},
          );
        }
        expect(uri.host, 'codeload.github.com');
        expect(headers.containsKey('Authorization'), isFalse);
        return (status: 200, headers: <String, String>{}, body: Uint8List.fromList([1, 2, 3]));
      },
    );
    expect(await client.archive('test/branch'), [1, 2, 3]);
  });

  test('imports only the chosen native skin from a repository archive', () async {
    final store = MemorySkinStore();
    await DartToolBridge(store, SdkKit([])).call('blankSkin', {'output': 'input'});
    final archive = Archive()
      ..add(ArchiveFile.bytes('Skins-ref/one/TUI.json', store.files['input/TUI.json']!))
      ..add(ArchiveFile.bytes('Skins-ref/two/TUI.json', store.files['input/TUI.json']!))
      ..add(ArchiveFile.bytes('Skins-ref/two/Q-Links.json', store.files['input/Q-Links.json']!))
      ..add(ArchiveFile.bytes('Skins-ref/README.md', utf8.encode('Other repository data')));
    final selection = RepositorySkinArchive(ZipEncoder().encodeBytes(archive));
    expect(selection.folders, ['one', 'two']);
    final project = await selection.importProject(
      store,
      'projects',
      'two',
      Uri.parse('https://github.com/Test/Skins'),
      'Skins',
    );
    expect(store.files['${project['path']}/Q-Links.json'], store.files['input/Q-Links.json']);
    expect(store.files['${project['path']}/README.md'], isNull);
  });

  test('publishes the new commit to a separate branch and opens a pull request', () async {
    final writes = <(String, Map<String, dynamic>)>[];
    final client = GitHubExchange(
      GitHubRepository.parse('Test/Skins'),
      token: 'example',
      request: (method, uri, headers, body, limit) async {
        const base = '/repos/Test/Skins';
        if (method == 'GET') {
          return response(switch (uri.path) {
            '$base/branches/develop' => {
              'commit': {'sha': 'parent'},
            },
            '$base/git/commits/parent' => {
              'tree': {'sha': 'old-tree'},
            },
            '$base/git/trees/old-tree' => {'tree': [], 'truncated': false},
            _ => throw StateError('Unexpected read: ${uri.path}'),
          });
        }
        writes.add((uri.path, jsonDecode(utf8.decode(body!)) as Map<String, dynamic>));
        return response(switch (uri.path) {
          '$base/git/blobs' => {'sha': 'ce013625030ba8dba906f756967f9e9ca394464a'},
          '$base/git/trees' => {'sha': 'new-tree'},
          '$base/git/commits' => {'sha': 'new-commit'},
          '$base/git/refs' => {},
          '$base/pulls' => {'number': 4},
          _ => throw StateError('Unexpected write: ${uri.path}'),
        });
      },
    );
    final result = await client.propose(
      base: 'develop',
      folder: 'skin',
      files: {'TUI.json': Uint8List.fromList(utf8.encode('hello\n'))},
      modular: false,
    );
    expect(result?.url.toString(), 'https://github.com/Test/Skins/pull/4');
    expect(writes[1].$2['base_tree'], 'old-tree');
    expect((writes[1].$2['tree'] as List).single['path'], 'skin/TUI.json');
    expect(writes[2].$2['parents'], ['parent']);
    final ref = writes[3].$2['ref'] as String;
    expect(ref, startsWith('refs/heads/mpc-skin-'));
    expect(writes[4].$2['head'], ref.substring('refs/heads/'.length));
    expect(writes[4].$2['base'], 'develop');
  });
}
