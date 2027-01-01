// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import '../tool_bridge.dart';
import 'agent_cli.dart';
import 'ai_http.dart' show AiHttpCancel;

bool get supportsAgentCli => false;

const _unavailable = BridgeException('Command line agents need the desktop app.');

String? findAgentCli(AgentCli cli, {Map<String, String>? environment}) => null;

Future<String?> agentCliProblem(AgentCli cli, {Map<String, String>? environment}) async =>
    _unavailable.message;

Future<String> runAgentCli(
  AgentCli cli,
  List<Json> messages, {
  required AiHttpCancel cancel,
  String? model,
  String? effort,
  Map<String, String>? environment,
}) async => throw _unavailable;
