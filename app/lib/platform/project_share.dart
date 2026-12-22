// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';
import 'package:share_plus/share_plus.dart';

import 'project_share_stub.dart' if (dart.library.io) 'project_share_io.dart' as implementation;

const _channel = MethodChannel('org.synthyboy.skin_studio/project_share');
const maxSharedArchiveBytes = 256 * 1024 * 1024;

bool get supportsProjectSharing =>
    !kIsWeb &&
    (defaultTargetPlatform == TargetPlatform.iOS ||
        defaultTargetPlatform == TargetPlatform.android);

bool get supportsReceivingProjects =>
    supportsProjectSharing || (!kIsWeb && defaultTargetPlatform == TargetPlatform.macOS);

bool isSharedProjectName(String name) =>
    name.isNotEmpty &&
    !name.contains(RegExp(r'[\\/\x00-\x1f]')) &&
    RegExp(r'^.+\.zip$', caseSensitive: false).hasMatch(name);

Future<bool> shareProjectArchive(Uint8List bytes, String name, {Rect? origin}) async {
  if (!supportsProjectSharing) return false;
  if (!isSharedProjectName(name) || bytes.isEmpty || bytes.length > maxSharedArchiveBytes) {
    throw ArgumentError('Choose a nonempty ZIP archive up to 256 MB.');
  }
  final result = await SharePlus.instance.share(
    ShareParams(
      files: [XFile.fromData(bytes, mimeType: 'application/zip')],
      fileNameOverrides: [name],
      sharePositionOrigin: origin,
    ),
  );
  return result.status != ShareResultStatus.dismissed;
}

typedef SharedProjectHandler = Future<void> Function(String name, Uint8List bytes);

/// Handles an existing cold-launch share and subsequent foreground shares.
/// The caller uses the normal archive import workflow and any confirmation UI.
VoidCallback listenForSharedProjects(
  SharedProjectHandler onArchive, {
  required void Function(Object error) onError,
}) {
  if (!supportsReceivingProjects) return () {};
  var closed = false, draining = false, notified = false;
  Future<void> drain() async {
    notified = true;
    if (draining || closed) return;
    draining = true;
    try {
      while (notified && !closed) {
        notified = false;
        while (!closed) {
          final item = await _channel.invokeMapMethod<String, String>('take');
          if (item == null) break;
          final id = item['id'];
          var shouldRelease = false;
          try {
            if (item['error'] case final String error) {
              shouldRelease = true;
              throw StateError(error);
            }
            final name = item['name'], path = item['path'];
            if (name == null || path == null || !isSharedProjectName(name)) {
              shouldRelease = true;
              throw const FormatException('Choose a ZIP archive.');
            }
            if (!closed) {
              final bytes = await implementation.readSharedProject(path, maxSharedArchiveBytes);
              if (!closed) {
                shouldRelease = true;
                await onArchive(name, bytes);
              }
            }
          } catch (error) {
            shouldRelease = true;
            if (!closed) onError(error);
          } finally {
            if (id != null && shouldRelease) await _channel.invokeMethod<void>('release', id);
          }
        }
      }
    } catch (error) {
      if (!closed) onError(error);
    } finally {
      draining = false;
    }
  }

  _channel.setMethodCallHandler((call) async {
    if (call.method == 'available') unawaited(drain());
  });
  unawaited(drain());
  return () {
    closed = true;
    _channel.setMethodCallHandler(null);
  };
}
