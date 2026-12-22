// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import '../core/skin_store.dart';
import '../core/skin_store_web.dart';

Future<SkinStore> openStore() => WebSkinStore.open();
String storeRoot() => webRoot();
SkinStore? fallbackStore() => null;
