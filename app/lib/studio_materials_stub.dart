// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:typed_data';

const dialFrames = 41;

Future<Uint8List> dialArtwork(int body, int accent, int ticks, Uint8List? face) =>
    throw UnsupportedError('Native control artwork requires a native platform.');

Future<Uint8List> switchArtwork(int width, int height, int body, int accent, bool active) =>
    throw UnsupportedError('Native control artwork requires a native platform.');
