// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/platform/project_share.dart';

void main() {
  test('the sharing helper accepts only project archive basenames', () {
    for (final name in ['Play.zip', 'My skin.Zip']) {
      expect(isSharedProjectName(name), isTrue);
    }
    for (final name in ['../bad.zip', r'folder\bad.zip', 'other.png', 'Patch.txt', '.zip', '']) {
      expect(isSharedProjectName(name), isFalse);
    }
  });
}
