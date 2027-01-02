// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

bool get inFlutterTest => false;

bool desktopFileVaultEnabled({String? pathOverride}) => false;

String? desktopVaultPath({String? pathOverride}) => null;

Future<Map<String, String>?> readVaultFile({String? pathOverride}) async => null;

Future<bool> writeVaultFile(Map<String, String> data, {String? pathOverride}) async => false;

Future<bool> secureStoreUsable() async => false;
