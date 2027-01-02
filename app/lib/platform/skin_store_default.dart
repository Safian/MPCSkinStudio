// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The skin store of this platform: real files on desktop and iOS, the browser's IndexedDB on the web.
import 'package:flutter/foundation.dart' show visibleForTesting;

import '../core/skin_store.dart';
import 'skin_store_default_none.dart'
    if (dart.library.io) 'skin_store_default_io.dart'
    if (dart.library.js_interop) 'skin_store_default_web.dart'
    as impl;

SkinStore? _store;

/// Opens the platform's store once; later calls return the same store.
Future<SkinStore> openDefaultStore() async => _store ??= await impl.openStore();

/// The folder the Studio keeps its projects under (`<root>/projects`); valid after [openDefaultStore].
String storeRoot() => impl.storeRoot();

/// Lets a harness without a file system, such as tool/render_screens.dart, supply the store.
@visibleForTesting
void useStore(SkinStore store) => _store = store;

/// The store opened by [openDefaultStore].
SkinStore get appStore =>
    _store ?? impl.fallbackStore() ?? (throw StateError('The skin store is not open yet'));
