// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:path/path.dart' as p;

import 'skin_store_default.dart';

/// Where the app keeps its skin projects.
String projectStore() => p.posix.join(storeRoot(), 'projects');
