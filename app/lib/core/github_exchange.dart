// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:math';
import 'dart:typed_data';

import 'package:crypto/crypto.dart';

import 'github_transport_stub.dart' if (dart.library.io) 'github_transport_io.dart' as transport;
import 'plugin_export_layout.dart';

final class GitHubRepository {
  const GitHubRepository._(this.owner, this.name);
  final String owner, name;

  factory GitHubRepository.parse(String input) {
    final text = input.trim();
    final uri = Uri.tryParse(text.contains('://') ? text : 'https://github.com/$text');
    final parts = uri?.pathSegments.where((part) => part.isNotEmpty).toList();
    if (uri == null ||
        uri.scheme != 'https' ||
        uri.host != 'github.com' ||
        uri.hasPort ||
        uri.userInfo.isNotEmpty ||
        uri.hasQuery ||
        uri.hasFragment ||
        parts == null ||
        parts.length != 2 ||
        !RegExp(r'^[A-Za-z0-9][A-Za-z0-9-]{0,38}$').hasMatch(parts[0]) ||
        !RegExp(r'^[A-Za-z0-9_.-]{1,100}$').hasMatch(parts[1])) {
      throw const FormatException('Enter a GitHub repository link or owner/repository.');
    }
    final name = parts[1].replaceFirst(RegExp(r'\.git$'), '');
    if (name.isEmpty || name == '.' || name == '..') {
      throw const FormatException('Enter a repository name.');
    }
    return GitHubRepository._(parts[0], name);
  }

  Uri get url => Uri.https('github.com', '/$owner/$name');
}

String githubFolder(String input) {
  final folder = input.trim();
  if (folder.isEmpty || folder == '.') return folder;
  if (folder
      .split('/')
      .any(
        (part) =>
            part.isEmpty ||
            part.startsWith('.') ||
            part.toLowerCase() == '.git' ||
            RegExp(r'[\\:\x00-\x1f]').hasMatch(part),
      )) {
    throw const FormatException('Enter a folder path relative to the repository.');
  }
  return folder;
}

String _gitBlobId(Uint8List bytes) {
  final object = BytesBuilder(copy: false)
    ..add(ascii.encode('blob ${bytes.length}\x00'))
    ..add(bytes);
  return sha1.convert(object.takeBytes()).toString();
}

typedef GitHubResponse = ({int status, Map<String, String> headers, Uint8List body});
typedef GitHubRequest = Future<GitHubResponse> Function(
  String method,
  Uri uri,
  Map<String, String> headers,
  List<int>? body,
  int byteLimit,
);

class GitHubExchange {
  GitHubExchange(this.repository, {String token = '', GitHubRequest? request})
    : _token = token.trim(),
      _request = request ?? transport.githubRequest;

  final GitHubRepository repository;
  final String _token;
  final GitHubRequest _request;
  static const _jsonLimit = 12 * 1024 * 1024;
  static const _archiveLimit = 160 * 1024 * 1024;

  Uri _endpoint(List<String> tail, [Map<String, String>? query]) => Uri(
    scheme: 'https',
    host: 'api.github.com',
    pathSegments: ['repos', repository.owner, repository.name, ...tail],
    queryParameters: query,
  );

  Map<String, String> get _headers => {
    'Accept': 'application/vnd.github+json',
    'X-GitHub-Api-Version': '2022-11-28',
    'User-Agent': 'MPC-Skin-Studio',
    if (_token.isNotEmpty) 'Authorization': 'Bearer $_token',
  };

  Never _fail(String action, GitHubResponse response) {
    final status = response.status;
    final detail = switch (status) {
      401 => 'Check the GitHub token.',
      403 || 429 => 'Check token permissions and GitHub rate limits.',
      404 => 'Check the repository, branch and token access.',
      409 || 422 => 'Check the branch, repository rules and existing pull requests.',
      _ => 'Try again after checking GitHub availability.',
    };
    throw StateError('$action failed (GitHub HTTP $status). $detail');
  }

  Future<Map<String, dynamic>> _json(
    List<String> path, {
    Map<String, Object?>? data,
    Map<String, String>? query,
  }) async {
    final response = await _request(
      data == null ? 'GET' : 'POST',
      _endpoint(path, query),
      {..._headers, if (data != null) 'Content-Type': 'application/json'},
      data == null ? null : utf8.encode(jsonEncode(data)),
      _jsonLimit,
    );
    if (response.status < 200 || response.status >= 300) _fail('Repository request', response);
    return jsonDecode(utf8.decode(response.body)) as Map<String, dynamic>;
  }

  Future<String> resolveRef(String ref) async =>
      ref.trim().isEmpty ? (await _json([]))['default_branch'] as String : ref.trim();

  Future<Uint8List> archive(String ref) async {
    final response = await _request(
      'GET',
      _endpoint(['zipball', if (ref.trim().isNotEmpty) ref.trim()]),
      _headers,
      null,
      _jsonLimit,
    );
    if (response.status != 302 && response.status != 307) _fail('Repository download', response);
    final location = Uri.tryParse(response.headers['location'] ?? '');
    if (location == null ||
        location.scheme != 'https' ||
        location.host != 'codeload.github.com' ||
        location.userInfo.isNotEmpty ||
        location.hasPort) {
      throw StateError('GitHub returned an unexpected download link.');
    }
    final zip = await _request(
      'GET',
      location,
      {'User-Agent': 'MPC-Skin-Studio'},
      null,
      _archiveLimit,
    );
    if (zip.status != 200) _fail('Archive download', zip);
    return zip.body;
  }

  Future<({Uri url, bool opened})?> propose({
    required String base,
    required String folder,
    required PluginFiles files,
    required bool modular,
    bool openPullRequest = true,
  }) async {
    if (_token.isEmpty) throw const FormatException('Enter a GitHub token to export.');
    final target = githubFolder(folder);
    if (target.isEmpty) throw const FormatException('Choose a destination folder.');
    final branch = await resolveRef(base);
    final head = await _json(['branches', branch]);
    final parent = (head['commit'] as Map)['sha'] as String;
    final commit = await _json(['git', 'commits', parent]);
    final rootTree = (commit['tree'] as Map)['sha'] as String;
    final tree = await _json(['git', 'trees', rootTree], query: {'recursive': '1'});
    if (tree['truncated'] == true) {
      throw StateError('GitHub truncated the repository file list. Choose a smaller repository.');
    }
    final prefix = target == '.' ? '' : '$target/';
    final entries = {
      for (final item in (tree['tree'] as List).cast<Map>()) item['path'] as String: item,
    };
    final layout = entries['${prefix}layout.json'] != null;
    final native = entries['${prefix}TUI.json'] != null;
    if (target == '.' && !layout && !native) {
      throw StateError('The repository root has no skin. Choose a destination folder.');
    }
    if ((modular && native) || (!modular && layout)) {
      throw StateError(
        'The destination uses a different skin format. Choose its format or a different folder.',
      );
    }
    final incoming = {for (final entry in files.entries) '$prefix${entry.key}': entry.value};
    for (final path in incoming.keys) {
      final parts = path.split('/');
      for (var i = 1; i < parts.length; i++) {
        final existing = entries[parts.take(i).join('/')];
        if (existing != null && existing['type'] != 'tree') {
          throw StateError('A destination folder conflicts with an existing file.');
        }
      }
      final existing = entries[path];
      if (existing != null && existing['mode'] != '100644') {
        throw StateError('A skin file would replace a folder, link or executable: $path');
      }
    }
    final changes = <Map<String, Object?>>[];
    if (modular) {
      for (final path in entries.keys) {
        if (path.startsWith(prefix) &&
            modularScreen.hasMatch(path.substring(prefix.length)) &&
            !incoming.containsKey(path) &&
            entries[path]?['mode'] == '100644') {
          changes.add({'path': path, 'mode': '100644', 'type': 'blob', 'sha': null});
        }
      }
    }
    final uploaded = <String>{};
    for (final entry in incoming.entries) {
      final id = _gitBlobId(entry.value);
      if (entries[entry.key]?['sha'] == id) continue;
      if (uploaded.add(id)) {
        final blob = await _json(
          ['git', 'blobs'],
          data: {'content': base64Encode(entry.value), 'encoding': 'base64'},
        );
        if (blob['sha'] != id) throw StateError('GitHub returned a different file identity.');
      }
      changes.add({'path': entry.key, 'mode': '100644', 'type': 'blob', 'sha': id});
    }
    if (changes.isEmpty) return null;
    final updated = await _json(['git', 'trees'], data: {'base_tree': rootTree, 'tree': changes});
    final saved = await _json(
      ['git', 'commits'],
      data: {
        'tree': updated['sha'],
        'message': 'Export MPC skin',
        'parents': [parent],
      },
    );
    final stamp = DateTime.now().toUtc().millisecondsSinceEpoch;
    final ready = 'mpc-skin-$stamp-${Random.secure().nextInt(1 << 20).toRadixString(16)}';
    try {
      await _json(['git', 'refs'], data: {'ref': 'refs/heads/$ready', 'sha': saved['sha']});
    } on StateError {
      rethrow;
    } catch (_) {
      throw StateError(
        'Branch creation could not be confirmed. Check GitHub for $ready before retrying.',
      );
    }
    if (!openPullRequest) {
      final url = repository.url.replace(
        pathSegments: [repository.owner, repository.name, 'tree', ready],
      );
      return (url: url, opened: false);
    }
    final compare = repository.url.replace(
      pathSegments: [repository.owner, repository.name, 'compare', '$branch...$ready'],
      queryParameters: {'expand': '1'},
    );
    try {
      final pr = await _json(
        ['pulls'],
        data: {
          'base': branch,
          'head': ready,
          'title': 'Export MPC skin',
          'body': 'Update the MPC skin in `$target/` using MPC Skin Studio.',
        },
      );
      final number = pr['number'];
      if (number is int && number > 0) {
        return (
          url: repository.url.replace(
            pathSegments: [repository.owner, repository.name, 'pull', '$number'],
          ),
          opened: true,
        );
      }
    } catch (_) {
      // The branch is reviewable even if the token or repository disallows automatic PR creation.
    }
    return (url: compare, opened: false);
  }
}
