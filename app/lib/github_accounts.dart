// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:convert';

import 'package:flutter_secure_storage/flutter_secure_storage.dart';

const _gitHubSecureStorage = FlutterSecureStorage(
  mOptions: MacOsOptions(useDataProtectionKeyChain: false),
);

const _savedReposSlot = 'studio.github-repos.v1';
const _defaultTokenSlot = 'studio.github-token.default';

String _repoTokenSlot(String id) => 'studio.github-token.repo.${id.trim().toLowerCase()}';

String _normalizeAuthMode(String mode) => switch (mode) {
  'pat' || 'web' => mode,
  _ => 'public',
};

class SavedGitHubRepo {
  const SavedGitHubRepo({
    required this.owner,
    required this.name,
    this.branch = '',
    this.folder = '',
    this.authMode = 'public',
    this.lastUsedIso,
  });

  final String owner;
  final String name;
  final String branch;
  final String folder;
  final String authMode;
  final String? lastUsedIso;

  String get fullName => '$owner/$name';
  String get id => '${fullName.toLowerCase()}@${branch.toLowerCase()}';

  SavedGitHubRepo copyWith({
    String? owner,
    String? name,
    String? branch,
    String? folder,
    String? authMode,
    String? lastUsedIso,
  }) => SavedGitHubRepo(
    owner: owner ?? this.owner,
    name: name ?? this.name,
    branch: branch ?? this.branch,
    folder: folder ?? this.folder,
    authMode: authMode ?? this.authMode,
    lastUsedIso: lastUsedIso ?? this.lastUsedIso,
  );

  Map<String, dynamic> toJson() => {
    'owner': owner,
    'name': name,
    'branch': branch,
    'folder': folder,
    'authMode': _normalizeAuthMode(authMode),
    if (lastUsedIso != null) 'lastUsedIso': lastUsedIso,
  };

  factory SavedGitHubRepo.fromJson(Map<String, dynamic> json) => SavedGitHubRepo(
    owner: (json['owner'] as String? ?? '').trim(),
    name: (json['name'] as String? ?? '').trim(),
    branch: (json['branch'] as String? ?? '').trim(),
    folder: (json['folder'] as String? ?? '').trim(),
    authMode: _normalizeAuthMode((json['authMode'] as String? ?? 'public').trim()),
    lastUsedIso: (json['lastUsedIso'] as String?)?.trim(),
  );
}

Future<List<SavedGitHubRepo>> listSavedGitHubRepos() async {
  try {
    final raw = await _gitHubSecureStorage.read(key: _savedReposSlot);
    if (raw == null || raw.trim().isEmpty) return [];
    final decoded = jsonDecode(raw);
    if (decoded is! List) return [];
    final repos = <SavedGitHubRepo>[];
    for (final entry in decoded) {
      if (entry is! Map) continue;
      final repo = SavedGitHubRepo.fromJson(Map<String, dynamic>.from(entry));
      if (repo.owner.isEmpty || repo.name.isEmpty) continue;
      repos.add(repo);
    }
    repos.sort((a, b) {
      final aIso = a.lastUsedIso ?? '';
      final bIso = b.lastUsedIso ?? '';
      final byDate = bIso.compareTo(aIso);
      return byDate != 0 ? byDate : a.fullName.toLowerCase().compareTo(b.fullName.toLowerCase());
    });
    return repos;
  } catch (_) {
    return [];
  }
}

Future<void> saveGitHubRepo(SavedGitHubRepo repo, {String? token}) async {
  final normalized = SavedGitHubRepo(
    owner: repo.owner.trim(),
    name: repo.name.trim(),
    branch: repo.branch.trim(),
    folder: repo.folder.trim(),
    authMode: _normalizeAuthMode(repo.authMode.trim()),
    lastUsedIso: repo.lastUsedIso?.trim().isNotEmpty == true
        ? repo.lastUsedIso!.trim()
        : DateTime.now().toUtc().toIso8601String(),
  );
  if (normalized.owner.isEmpty || normalized.name.isEmpty) {
    throw const FormatException('Enter a GitHub repository.');
  }
  final repos = await listSavedGitHubRepos();
  final updated = [normalized, for (final existing in repos) if (existing.id != normalized.id) existing];
  await _gitHubSecureStorage.write(
    key: _savedReposSlot,
    value: jsonEncode([for (final item in updated) item.toJson()]),
  );

  final tokenKey = _repoTokenSlot(normalized.id);
  if (normalized.authMode == 'public') {
    await _gitHubSecureStorage.delete(key: tokenKey);
  } else if (token != null) {
    final trimmed = token.trim();
    if (trimmed.isNotEmpty) {
      await _gitHubSecureStorage.write(key: tokenKey, value: trimmed);
    } else {
      await _gitHubSecureStorage.delete(key: tokenKey);
    }
  }
}

Future<void> removeSavedGitHubRepo(String id) async {
  final target = id.trim().toLowerCase();
  if (target.isEmpty) return;
  final repos = await listSavedGitHubRepos();
  final remaining = [for (final repo in repos) if (repo.id != target) repo];
  if (remaining.isEmpty) {
    await _gitHubSecureStorage.delete(key: _savedReposSlot);
  } else {
    await _gitHubSecureStorage.write(
      key: _savedReposSlot,
      value: jsonEncode([for (final item in remaining) item.toJson()]),
    );
  }
  await _gitHubSecureStorage.delete(key: _repoTokenSlot(target));
}

Future<String?> readGitHubToken({String? repoId}) async {
  final id = repoId?.trim().toLowerCase();
  if (id != null && id.isNotEmpty) {
    final perRepo = await _gitHubSecureStorage.read(key: _repoTokenSlot(id));
    if (perRepo != null && perRepo.trim().isNotEmpty) {
      return perRepo.trim();
    }
  }
  final fallback = await _gitHubSecureStorage.read(key: _defaultTokenSlot);
  if (fallback != null && fallback.trim().isNotEmpty) {
    return fallback.trim();
  }
  return null;
}

Future<void> saveDefaultGitHubToken(String token) async {
  final trimmed = token.trim();
  if (trimmed.isEmpty) {
    throw const FormatException('Enter a GitHub token.');
  }
  await _gitHubSecureStorage.write(key: _defaultTokenSlot, value: trimmed);
}

Future<void> clearDefaultGitHubToken() => _gitHubSecureStorage.delete(key: _defaultTokenSlot);

Future<int> savedGitHubRepoCount() async => (await listSavedGitHubRepos()).length;
