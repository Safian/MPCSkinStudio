// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The contract between the editor UI and whatever does its document work (the Python tools or the Dart core).
typedef Json = Map<String, dynamic>;

abstract interface class ToolBridge {
  Future<dynamic> call(String method, [Json args = const {}]);
}

/// A bridge that can serve a skin of no known plugin: bare `Parameter N` indices, no plugin catalogue or colour roles.
abstract interface class PlainAwareBridge implements ToolBridge {
  bool get plainParameters;
  set plainParameters(bool value);
}

class AiBudgetException extends BridgeException {
  const AiBudgetException() : super('AI request budget exhausted.');
}

class BridgeException implements Exception {
  const BridgeException(this.message);
  final String message;
  @override
  String toString() => message;
}
