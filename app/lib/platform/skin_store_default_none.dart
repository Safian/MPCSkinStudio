// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import '../core/skin_store.dart';

Future<SkinStore> openStore() => throw UnsupportedError('No skin store on this platform');
String storeRoot() => throw UnsupportedError('No skin store on this platform');
SkinStore? fallbackStore() => null;
