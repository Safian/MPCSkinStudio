// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Command line agents the user has installed and signed in to, used as answer-only AI providers.
// The app runs the unmodified program and never reads or stores its login.

export 'agent_cli_io.dart'
    if (dart.library.js_interop) 'agent_cli_stub.dart'
    show supportsAgentCli, findAgentCli, agentCliProblem, runAgentCli;

enum AgentCli {
  antigravity(
    'agy',
    'Gemini (Antigravity CLI)',
    'agy login',
    'https://antigravity.google/docs/getting-started/',
  ),
  claudeCode('claude', 'Claude Code', 'claude auth login', 'https://code.claude.com/docs/en/setup'),
  codex('codex', 'Codex CLI', 'codex login', 'https://learn.chatgpt.com/docs/codex/cli');

  const AgentCli(this.executable, this.label, this.signInCommand, this.installUrl);
  final String executable, label, signInCommand, installUrl;

  String get notInstalled => '$label is not installed ($executable was not found). See $installUrl';
  String get notSignedIn => '$label is not signed in. Run `$signInCommand` in a terminal.';
}
