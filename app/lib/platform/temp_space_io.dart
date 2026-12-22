// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';

/// A fresh scratch folder for edit snapshots (the io store addresses real files by their own path).
Future<String> createTempFolder(String prefix) async =>
    (await Directory.systemTemp.createTemp(prefix)).path.replaceAll('\\', '/');
