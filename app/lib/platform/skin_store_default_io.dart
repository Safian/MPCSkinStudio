// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';

import 'package:path_provider/path_provider.dart';

import '../core/skin_store.dart';
import '../core/skin_store_io.dart';

String _root = '';

/// Desktop: `~/.synthyboy-skin-studio` (the existing projects folder). Android and iOS: private app storage.
Future<SkinStore> openStore() async {
  _root = Platform.isIOS || Platform.isAndroid
      ? '${(await getApplicationSupportDirectory()).path}/synthyboy-skin-studio'
      : desktopRoot();
  return IoSkinStore();
}

String storeRoot() => _root;

/// Without openDefaultStore (widget tests) real files are addressed by their own path.
SkinStore? fallbackStore() => IoSkinStore();
