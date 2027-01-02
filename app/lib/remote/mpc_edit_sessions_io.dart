// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:crypto/crypto.dart' show sha256;
import 'package:flutter/foundation.dart';
import 'package:path/path.dart' as p;
import 'package:path_provider/path_provider.dart';

import '../core/lossless_json.dart' show CoreError;
import '../core/studio_log.dart';
import '../mpc/mpc_remote_models.dart';
import '../mpc/mpc_remote_stub.dart'
    if (dart.library.io) '../mpc/mpc_remote_projects.dart'
    as remote_mpc;
import 'commander_host_bridge_io.dart';

const _audioExtensions = {'.wav', '.aif', '.aiff', '.mp3', '.m4a', '.flac', '.ogg', '.caf'};

bool isMpcAudioFile(String name) => _audioExtensions.contains(p.extension(name).toLowerCase());

/// One MPC file that was downloaded, opened in a local program and is kept in
/// sync with the MPC every time the program saves it.
class MpcEditSession {
  MpcEditSession._({
    required this.id,
    required this.endpoint,
    required this.remotePath,
    required this.localDir,
    required this.localFilePath,
    required this.backupFilePath,
  });

  final String id;
  final String endpoint;
  String remotePath;
  final String localDir;
  final String localFilePath;
  final String backupFilePath;

  MpcEditSessionStatus status = MpcEditSessionStatus.downloading;
  String? message;
  bool autoSync = true;
  double? uploadFraction;
  DateTime? lastSyncedAt;
  String? appPath;

  int _remoteSize = 0;
  int _remoteMtime = 0;
  String _lastSyncedSha = '';
  int _seenSize = -1;
  int _seenMtimeMs = -1;
  bool _busy = false;
  bool _closed = false;
  StreamSubscription<FileSystemEvent>? _watch;
  Timer? _poll;
  Timer? _debounce;

  String get remoteName => p.posix.basename(remotePath);
}

class MpcEditSessionManager extends ChangeNotifier {
  final List<MpcEditSession> _sessions = [];
  String? _preferred;
  bool _systemDefault = false;
  bool _loaded = false;

  List<MpcEditSession> get sessions => List.unmodifiable(_sessions);
  String? get preferredEditorPath => _preferred;
  bool get preferSystemDefault => _systemDefault;

  // -- Preferences ----------------------------------------------------------

  Future<File> _prefsFile() async {
    final dir = await getApplicationSupportDirectory();
    return File(p.join(dir.path, 'commander_prefs.json'));
  }

  Future<void> loadPreferences() async {
    if (_loaded) return;
    _loaded = true;
    unawaited(_cleanupStaleEditDirs());
    try {
      final file = await _prefsFile();
      if (!await file.exists()) return;
      final map = jsonDecode(await file.readAsString()) as Map<String, dynamic>;
      final value = map['preferredEditor'] as String?;
      _systemDefault = value == 'system';
      _preferred = value == null || value == 'system' ? null : value;
      notifyListeners();
    } catch (error) {
      StudioLog.warn('remote', 'Could not read commander preferences: $error');
    }
  }

  Future<void> _cleanupStaleEditDirs() async {
    try {
      final base = await getTemporaryDirectory();
      final root = Directory(p.join(base.path, 'tuiskindeck_edits'));
      if (!await root.exists()) return;
      final activeDirs = <String>{
        for (final s in _sessions) ...[
          p.canonicalize(s.localDir),
          p.canonicalize(p.dirname(s.backupFilePath)),
        ],
      };
      final cutoff = DateTime.now().subtract(const Duration(hours: 24));
      await for (final entity in root.list(followLinks: false)) {
        if (entity is! Directory) continue;
        if (activeDirs.contains(p.canonicalize(entity.path))) continue;
        try {
          final stat = await entity.stat();
          if (stat.modified.isBefore(cutoff)) {
            await entity.delete(recursive: true);
          }
        } catch (_) {}
      }
    } catch (_) {}
  }

  /// `null` selects the system default application.
  Future<void> setPreferredEditor(String? path) async {
    _preferred = path;
    _systemDefault = path == null;
    notifyListeners();
    try {
      final file = await _prefsFile();
      await file.parent.create(recursive: true);
      await file.writeAsString(jsonEncode({'preferredEditor': path ?? 'system'}));
    } catch (error) {
      StudioLog.warn('remote', 'Could not save commander preferences: $error');
    }
  }

  /// Chosen program for [fileName]: the remembered one, otherwise Akai MPC
  /// software when installed, otherwise the built-in macOS trimmer.
  /// Non-audio files always use the system default.
  Future<String?> defaultEditorPathFor(String fileName) async {
    await loadPreferences();
    if (!isMpcAudioFile(fileName)) return null;
    if (_systemDefault) return null;
    if (_preferred != null && await Directory(_preferred!).exists()) return _preferred;
    final editors = await commanderBridge.listAudioEditors();
    for (final app in editors) {
      if (app.isAkaiMpc && app.path != null) return app.path;
    }
    for (final app in editors) {
      if (app.isBuiltInTrimmer && app.path != null) return app.path;
    }
    return null;
  }

  // -- Sessions -------------------------------------------------------------

  MpcEditSession? _find(String id) => _sessions.where((s) => s.id == id).firstOrNull;

  Future<MpcEditSession> openForEdit({
    required String endpoint,
    required MpcFileEntry entry,
    String? appPath,
  }) async {
    final resolvedApp = appPath ?? await defaultEditorPathFor(entry.name);
    final existing = _sessions
        .where((s) => s.endpoint == endpoint && s.remotePath == entry.remotePath && !s._closed)
        .firstOrNull;
    if (existing != null) {
      await _launch(existing, resolvedApp);
      return existing;
    }

    final base = await getTemporaryDirectory();
    final id = DateTime.now().microsecondsSinceEpoch.toString();
    final dir = p.join(base.path, 'tuiskindeck_edits', id);
    final backupDir = p.join(base.path, 'tuiskindeck_edits', '${id}_orig');
    await Directory(dir).create(recursive: true);
    await Directory(backupDir).create(recursive: true);
    final session = MpcEditSession._(
      id: id,
      endpoint: endpoint,
      remotePath: entry.remotePath,
      localDir: dir,
      localFilePath: p.join(dir, entry.name),
      backupFilePath: p.join(backupDir, entry.name),
    );
    session.appPath = resolvedApp;
    _sessions.add(session);
    notifyListeners();

    try {
      await remote_mpc.downloadMpcFileToLocal(
        endpoint: endpoint,
        entry: entry,
        localPath: session.localFilePath,
        onProgress: (progress) {
          session.uploadFraction = progress.fraction;
          notifyListeners();
        },
      );
      session.uploadFraction = null;
      await File(session.localFilePath).copy(session.backupFilePath);
      final remote = await remote_mpc.statMpcEntry(endpoint, entry.remotePath);
      session._remoteSize = remote?.sizeBytes ?? entry.sizeBytes;
      session._remoteMtime = remote?.modifiedEpochSec ?? entry.modifiedEpochSec;
      session._lastSyncedSha = await _sha(session.localFilePath);
      final stat = await File(session.localFilePath).stat();
      session._seenSize = stat.size;
      session._seenMtimeMs = stat.modified.millisecondsSinceEpoch;
      session.status = MpcEditSessionStatus.watching;
      session.message = 'Save in the editor and the change goes straight back to the MPC.';
      _startWatching(session);
      notifyListeners();
      await _launch(session, resolvedApp);
    } catch (error) {
      session.status = MpcEditSessionStatus.error;
      session.message = error.toString();
      notifyListeners();
      await _dispose(session, deleteFiles: true);
      _sessions.remove(session);
      notifyListeners();
      rethrow;
    }
    return session;
  }

  Future<void> _launch(MpcEditSession session, String? appPath) async {
    final ok = await commanderBridge.openFileWithApp(session.localFilePath, appPath: appPath);
    if (!ok) {
      throw CoreError(
        'Could not open "${session.remoteName}" in the chosen program. Pick another program with "Open With…".',
      );
    }
  }

  Future<void> reopenSession(String id, {String? appPath}) async {
    final s = _find(id);
    if (s == null) return;
    await _launch(s, appPath ?? s.appPath);
  }

  void setAutoSync(String id, bool value) {
    final s = _find(id);
    if (s == null) return;
    s.autoSync = value;
    notifyListeners();
    if (value && s.status == MpcEditSessionStatus.modifiedPending) {
      unawaited(syncSession(id));
    }
  }

  // -- Watching ---------------------------------------------------------------

  void _startWatching(MpcEditSession s) {
    try {
      s._watch = Directory(s.localDir).watch().listen((_) => _schedule(s), onError: (_) {});
    } catch (_) {}
    s._poll = Timer.periodic(const Duration(milliseconds: 1500), (_) => _schedule(s));
  }

  void _schedule(MpcEditSession s) {
    if (s._closed || s._busy) return;
    s._debounce?.cancel();
    s._debounce = Timer(const Duration(milliseconds: 700), () => unawaited(_check(s)));
  }

  Future<String> _sha(String path) async => (await sha256.bind(File(path).openRead()).first).toString();

  Future<bool> _looksComplete(String path) async {
    if (!path.toLowerCase().endsWith('.wav')) return true;
    final raf = await File(path).open();
    try {
      final head = await raf.read(12);
      return head.length >= 12 &&
          ascii.decode(head.sublist(0, 4), allowInvalid: true) == 'RIFF' &&
          ascii.decode(head.sublist(8, 12), allowInvalid: true) == 'WAVE' &&
          await raf.length() >= 44;
    } finally {
      await raf.close();
    }
  }

  Future<void> _check(MpcEditSession s) async {
    if (s._closed || s._busy) return;
    final file = File(s.localFilePath);
    FileStat first;
    try {
      first = await file.stat();
      if (first.type != FileSystemEntityType.file) return;
    } catch (_) {
      return;
    }
    final mtimeMs = first.modified.millisecondsSinceEpoch;
    if (first.size == s._seenSize && mtimeMs == s._seenMtimeMs) return;

    // Wait until the editor has finished writing.
    await Future<void>.delayed(const Duration(milliseconds: 250));
    if (s._closed || s._busy) return;
    FileStat second;
    try {
      second = await file.stat();
    } catch (_) {
      _schedule(s);
      return;
    }
    if (second.type != FileSystemEntityType.file ||
        second.size != first.size ||
        second.modified != first.modified) {
      _schedule(s);
      return;
    }
    bool complete;
    try {
      complete = await _looksComplete(s.localFilePath);
    } catch (_) {
      _schedule(s);
      return;
    }
    if (!complete) return;

    String sha;
    try {
      sha = await _sha(s.localFilePath);
    } catch (_) {
      _schedule(s);
      return;
    }
    s._seenSize = second.size;
    s._seenMtimeMs = second.modified.millisecondsSinceEpoch;
    if (s._closed || sha == s._lastSyncedSha) return;

    if (s.autoSync) {
      await syncSession(s.id);
    } else {
      s.status = MpcEditSessionStatus.modifiedPending;
      s.message = 'Changed locally. Press Sync to send it to the MPC.';
      notifyListeners();
    }
  }

  // -- Syncing ----------------------------------------------------------------

  Future<void> syncSession(String id, {bool forceOverwrite = false}) async {
    final s = _find(id);
    if (s == null || s._busy || s._closed) return;
    s._busy = true;
    s.status = MpcEditSessionStatus.uploading;
    s.uploadFraction = 0;
    s.message = null;
    notifyListeners();
    try {
      if (!forceOverwrite) {
        final remote = await remote_mpc.statMpcEntry(s.endpoint, s.remotePath);
        if (remote != null &&
            (remote.sizeBytes != s._remoteSize || remote.modifiedEpochSec != s._remoteMtime)) {
          s.status = MpcEditSessionStatus.conflict;
          s.message =
              '"${s.remoteName}" changed on the MPC after you opened it. Choose what should win.';
          return;
        }
      }
      final sha = await _sha(s.localFilePath);
      await remote_mpc.uploadLocalFileToMpc(
        endpoint: s.endpoint,
        localPath: s.localFilePath,
        remotePath: s.remotePath,
        onProgress: (progress) {
          s.uploadFraction = progress.fraction;
          notifyListeners();
        },
      );
      final remote = await remote_mpc.statMpcEntry(s.endpoint, s.remotePath);
      s._remoteSize = remote?.sizeBytes ?? s._remoteSize;
      s._remoteMtime = remote?.modifiedEpochSec ?? s._remoteMtime;
      s._lastSyncedSha = sha;
      s.lastSyncedAt = DateTime.now();
      s.status = MpcEditSessionStatus.synced;
      s.message = null;
    } catch (error) {
      final text = error.toString();
      final offline = text.contains('not connected') || text.contains('not reachable');
      s.status = offline ? MpcEditSessionStatus.offlinePending : MpcEditSessionStatus.error;
      s.message = offline
          ? '$text Your edited file is kept on this computer; press Sync once the MPC is back.'
          : text;
      StudioLog.warn('remote', 'Edit sync failed: $text');
    } finally {
      s.uploadFraction = null;
      s._busy = false;
      notifyListeners();
    }
  }

  Future<void> saveSessionAsCopy(String id, String newFileName) async {
    final s = _find(id);
    if (s == null || s._busy) return;
    remote_mpc.validateMpcName(newFileName);
    final target = p.posix.join(p.posix.dirname(s.remotePath), newFileName.trim());
    s._busy = true;
    s.status = MpcEditSessionStatus.uploading;
    notifyListeners();
    try {
      final existing = await remote_mpc.statMpcEntry(s.endpoint, target);
      if (existing != null) {
        throw CoreError('"${newFileName.trim()}" already exists on the MPC. Choose another name.');
      }
      final sha = await _sha(s.localFilePath);
      await remote_mpc.uploadLocalFileToMpc(
        endpoint: s.endpoint,
        localPath: s.localFilePath,
        remotePath: target,
      );
      final remote = await remote_mpc.statMpcEntry(s.endpoint, target);
      s.remotePath = target;
      s._remoteSize = remote?.sizeBytes ?? 0;
      s._remoteMtime = remote?.modifiedEpochSec ?? 0;
      s._lastSyncedSha = sha;
      s.lastSyncedAt = DateTime.now();
      s.status = MpcEditSessionStatus.synced;
      s.message = 'Saved as a copy. Further saves go to "${s.remoteName}".';
    } catch (error) {
      s.status = MpcEditSessionStatus.error;
      s.message = error.toString();
    } finally {
      s._busy = false;
      notifyListeners();
    }
  }

  /// Drops the local changes and takes the file as it is on the MPC now.
  Future<void> keepMpcVersion(String id) async {
    final s = _find(id);
    if (s == null || s._busy) return;
    s._busy = true;
    s.status = MpcEditSessionStatus.downloading;
    notifyListeners();
    try {
      final remote = await remote_mpc.statMpcEntry(s.endpoint, s.remotePath);
      if (remote == null) throw const CoreError('The file no longer exists on the MPC.');
      await remote_mpc.downloadMpcFileToLocal(
        endpoint: s.endpoint,
        entry: remote,
        localPath: s.localFilePath,
      );
      await File(s.localFilePath).copy(s.backupFilePath);
      s._remoteSize = remote.sizeBytes;
      s._remoteMtime = remote.modifiedEpochSec;
      s._lastSyncedSha = await _sha(s.localFilePath);
      final stat = await File(s.localFilePath).stat();
      s._seenSize = stat.size;
      s._seenMtimeMs = stat.modified.millisecondsSinceEpoch;
      s.status = MpcEditSessionStatus.watching;
      s.message = 'Reloaded the MPC version. Reopen it in your editor to continue.';
    } catch (error) {
      s.status = MpcEditSessionStatus.error;
      s.message = error.toString();
    } finally {
      s._busy = false;
      notifyListeners();
    }
  }

  Future<void> revertSession(String id) async {
    final s = _find(id);
    if (s == null || s._busy) return;
    await File(s.backupFilePath).copy(s.localFilePath);
    s._seenSize = -1;
    s._seenMtimeMs = -1;
    s.status = MpcEditSessionStatus.modifiedPending;
    notifyListeners();
    await syncSession(id, forceOverwrite: true);
  }

  /// True when the file on this computer holds changes that the MPC does not have, also when
  /// the watcher has not seen them yet or sending them failed.
  Future<bool> hasUnsyncedChanges(String id) async {
    final s = _find(id);
    if (s == null) return false;
    switch (s.status) {
      case MpcEditSessionStatus.modifiedPending ||
          MpcEditSessionStatus.offlinePending ||
          MpcEditSessionStatus.conflict ||
          MpcEditSessionStatus.uploading:
        return true;
      case MpcEditSessionStatus.downloading:
        return false;
      case MpcEditSessionStatus.watching ||
          MpcEditSessionStatus.synced ||
          MpcEditSessionStatus.error:
        final synced = s._lastSyncedSha;
        if (synced.isEmpty) return false;
        try {
          return await _sha(s.localFilePath) != synced;
        } on FileSystemException {
          return false;
        }
    }
  }

  /// The file names of the sessions with changes that the MPC does not have.
  Future<List<String>> unsyncedNames() async => [
    for (final s in sessions)
      if (await hasUnsyncedChanges(s.id)) s.remoteName,
  ];

  Future<void> closeSession(String id) async {
    final s = _find(id);
    if (s == null) return;
    _sessions.remove(s);
    notifyListeners();
    await _dispose(s, deleteFiles: true);
  }

  Future<void> _dispose(MpcEditSession s, {required bool deleteFiles}) async {
    s._closed = true;
    s._debounce?.cancel();
    s._poll?.cancel();
    await s._watch?.cancel();
    if (!deleteFiles) return;
    for (final dir in [s.localDir, p.dirname(s.backupFilePath)]) {
      try {
        await Directory(dir).delete(recursive: true);
      } catch (_) {}
    }
  }
}

final MpcEditSessionManager mpcEditSessions = MpcEditSessionManager();
