// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

/// The web build has no local file system to protect.
Future<void> requireAgentLocalPath(String path, {Map<String, String>? environment}) async {}
Future<void> requireInsideLocalFolder(String folder, String path) async {}
