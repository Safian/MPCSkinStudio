// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter/foundation.dart';

/// True on macOS, Windows and Linux: folder pickers and other desktop actions exist there.
bool get isDesktop =>
    !kIsWeb &&
    (defaultTargetPlatform == TargetPlatform.macOS ||
        defaultTargetPlatform == TargetPlatform.windows ||
        defaultTargetPlatform == TargetPlatform.linux);

bool get isMacOs => !kIsWeb && defaultTargetPlatform == TargetPlatform.macOS;

/// The iOS app has its own project folder picker.
bool get isIos => !kIsWeb && defaultTargetPlatform == TargetPlatform.iOS;
