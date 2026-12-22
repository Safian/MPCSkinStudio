// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:io';
import 'dart:typed_data';

Future<Uint8List> readSharedProject(String path, int maximum) async {
  final file = File(path);
  final length = await file.length();
  if (length <= 0 || length > maximum) {
    throw const FormatException('Choose a nonempty archive up to 256 MB.');
  }
  return file.readAsBytes();
}
