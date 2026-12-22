// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';

import 'package:path/path.dart' as p;

/// Only the installed editor or its development checkout can supply reference
/// data and native executables. Paths from an open skin are never consulted.
class StudioRuntime {
  StudioRuntime._(this.referenceRoot, this.renderer);
  final String? referenceRoot;
  final String? renderer;

  factory StudioRuntime.discover() {
    final executable = p.dirname(Platform.resolvedExecutable);
    final runtimes = [
      if (Platform.isMacOS) p.join(executable, '..', 'Resources', 'studio-runtime'),
      p.join(executable, 'studio-runtime'),
    ];
    final rendererName = 'synthyboy_skin_preview${Platform.isWindows ? '.exe' : ''}';
    bool reference(String root) => File(p.join(root, 'REFERENCE_SOURCE')).existsSync();
    String? rendererAt(String? path) =>
        path != null && File(path).existsSync() ? p.absolute(path) : null;

    for (final runtime in runtimes) {
      final root = p.normalize(p.join(runtime, 'repo'));
      if (reference(root)) {
        return StudioRuntime._(root, rendererAt(p.join(runtime, rendererName)));
      }
    }

    for (final start in [Directory.current.path, executable]) {
      var root = p.absolute(start);
      while (true) {
        if (reference(root)) {
          return StudioRuntime._(
            root,
            rendererAt(Platform.environment['SYNTHYBOY_GPU_PREVIEW']) ??
                rendererAt(p.join(root, 'build-studio', 'native', 'preview', rendererName)),
          );
        }
        final parent = p.dirname(root);
        if (parent == root) break;
        root = parent;
      }
    }
    return StudioRuntime._(null, null);
  }
}
