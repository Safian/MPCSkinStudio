// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Each run happens in a new empty directory, with the program's tools denied. Everything that varies
// goes through stdin or files named relative to that directory, so nothing needs shell quoting.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import '../tool_bridge.dart';
import 'agent_cli.dart';
import 'ai_http.dart' show AiHttpCancel;

bool get supportsAgentCli => Platform.isMacOS || Platform.isLinux || Platform.isWindows;

const _runTimeout = Duration(minutes: 15);
const _maxOutput = 16 * 1024 * 1024;

/// An app started from the Finder or a launcher does not get the shell's PATH.
List<String> _searchPath(Map<String, String> env) {
  final home = env[Platform.isWindows ? 'USERPROFILE' : 'HOME'] ?? '';
  final listed = (env['PATH'] ?? env['Path'] ?? '').split(Platform.isWindows ? ';' : ':');
  final usual = Platform.isWindows
      ? [
          '${env['LOCALAPPDATA']}\\agy\\bin',
          '$home\\.local\\bin',
          '${env['APPDATA']}\\npm',
          '${env['LOCALAPPDATA']}\\Microsoft\\WinGet\\Links',
        ]
      : [
          '$home/.local/bin',
          '/opt/homebrew/bin',
          '/usr/local/bin',
          '$home/.npm-global/bin',
          '$home/.volta/bin',
          '$home/.bun/bin',
          '$home/bin',
          '/usr/bin',
          '/bin',
        ];
  return [...listed, ...usual].where((dir) => dir.isNotEmpty).toSet().toList();
}

String? findAgentCli(AgentCli cli, {Map<String, String>? environment}) {
  final env = environment ?? Platform.environment;
  final names = Platform.isWindows
      ? ['${cli.executable}.exe', '${cli.executable}.cmd']
      : [cli.executable];
  for (final dir in _searchPath(env)) {
    for (final name in names) {
      final path = '$dir${Platform.pathSeparator}$name';
      if (FileSystemEntity.typeSync(path) == FileSystemEntityType.file) return path;
    }
  }
  return null;
}

Future<Process> _start(
  String program,
  List<String> arguments,
  Map<String, String>? environment, {
  String? directory,
}) => Process.start(
  program,
  arguments,
  workingDirectory: directory,
  // Script launchers (npm) look up their own interpreter on PATH.
  environment: {
    ...?environment,
    'PATH': _searchPath(environment ?? Platform.environment).join(Platform.isWindows ? ';' : ':'),
  },
  runInShell: program.endsWith('.cmd'),
);

void _kill(Process process) {
  // A .cmd launcher runs the agent as a child that would outlive it.
  if (Platform.isWindows) {
    unawaited(Process.run('taskkill', ['/T', '/F', '/PID', '${process.pid}']));
  } else {
    process.kill();
  }
}

/// Why [cli] cannot be used now, or null when it is installed and signed in.
Future<String?> agentCliProblem(AgentCli cli, {Map<String, String>? environment}) async {
  if (!supportsAgentCli) return 'Command line agents need the desktop app.';
  final program = findAgentCli(cli, environment: environment);
  if (program == null) return cli.notInstalled;
  try {
    final process = await _start(program, switch (cli) {
      AgentCli.antigravity => ['login', '--status'],
      AgentCli.claudeCode => ['auth', 'status'],
      AgentCli.codex => ['login', 'status'],
    }, environment);
    unawaited(process.stdin.close());
    unawaited(process.stdout.drain<void>());
    unawaited(process.stderr.drain<void>());
    final code = await process.exitCode.timeout(
      const Duration(seconds: 30),
      onTimeout: () {
        _kill(process);
        return -1;
      },
    );
    return switch (code) {
      0 => null,
      -1 => '${cli.label} did not answer its sign-in check.',
      _ => cli.notSignedIn,
    };
  } on ProcessException {
    return '${cli.label} could not be started.';
  }
}

/// The conversation as one prompt, and the pictures it carried.
(String, String, List<Uint8List>) _transcript(List<Json> messages) {
  final system = <String>[];
  final turns = <(String, String)>[];
  final images = <Uint8List>[];
  for (final message in messages) {
    final content = message['content'];
    final text = StringBuffer();
    if (content is String) {
      text.write(content);
    } else if (content is List) {
      for (final part in content.whereType<Json>()) {
        if (part['type'] == 'text') {
          text.writeln(part['text']);
        } else if (part['type'] == 'image_url') {
          final url = (part['image_url'] as Json)['url'] as String;
          images.add(base64Decode(url.substring(url.indexOf(',') + 1)));
          text.writeln('[Attached picture ${images.length}]');
        }
      }
    }
    if (message['role'] == 'system') {
      system.add('$text');
    } else {
      turns.add((message['role'] as String, '$text'));
    }
  }
  final prompt = turns.length == 1
      ? turns.single.$2
      : 'The conversation so far follows. Reply to the last user message.\n\n'
            '${turns.map((turn) => '[${turn.$1}]\n${turn.$2}').join('\n\n')}';
  return (system.join('\n'), prompt, images);
}

const _answerOnly =
    'You are used as a text model inside an application. Reply with the answer itself. Do not run '
    'commands, change files, browse or start other agents.';

/// One answer from [cli]. The tools it is denied are also watched: a run that uses one is stopped.
Future<String> runAgentCli(
  AgentCli cli,
  List<Json> messages, {
  required AiHttpCancel cancel,
  String? model,
  String? effort,
  Map<String, String>? environment,
}) async {
  void ensureActive() {
    if (cancel.isCancelled) throw const BridgeException('Cancelled');
  }

  ensureActive();
  final program = findAgentCli(cli, environment: environment);
  if (program == null) throw BridgeException(cli.notInstalled);
  final temporary = await Directory.systemTemp.createTemp('tuiskindeck-agent-');
  try {
    final directory = await temporary.resolveSymbolicLinks();
    Future<void> write(String name, List<int> bytes) =>
        File('$directory${Platform.pathSeparator}$name').writeAsBytes(bytes);

    final (system, prompt, images) = _transcript(messages);
    final names = [for (var i = 0; i < images.length; i++) 'picture-${i + 1}.png'];
    for (var i = 0; i < images.length; i++) {
      await write(names[i], images[i]);
    }

    final List<String> arguments;
    final String input;
    switch (cli) {
      case AgentCli.antigravity:
        // Pictures can only reach it as files, so reading stays open for this empty directory.
        // Anything outside it needs an approval that a headless run cannot give.
        await write(
          'settings.json',
          utf8.encode(
            jsonEncode({
              'permissions': {
                'deny': [
                  if (images.isEmpty) 'read_file(*)',
                  'write_file(*)',
                  'command(*)',
                  'read_url(*)',
                  'execute_url(*)',
                  'mcp(*)',
                ],
              },
              'toolPermission': 'request-review',
              'agentMode': '',
              'allowNonWorkspaceAccess': false,
            }),
          ),
        );
        arguments = [
          '--input-format', 'stream-json', '--output-format', 'stream-json', //
          '--settings', 'settings.json', '--disable-slash-commands', '--no-server',
          if (model != null) ...['--model', '$model-${effort ?? 'medium'}'],
        ];
        final looking = images.isEmpty
            ? 'Use no tools.'
            : 'First view ${names.join(', ')} in the current directory: they are the attached '
                  'pictures. Use no other tool and read no other file.';
        input = jsonEncode({
          'event': 'user',
          'message': {'content': '$_answerOnly $looking\n\n$system\n\n$prompt'},
        });
      case AgentCli.claudeCode:
        await write('system.txt', utf8.encode('$_answerOnly\n$system'));
        arguments = [
          '-p', '--input-format', 'stream-json', '--output-format', 'stream-json', '--verbose', //
          '--disallowedTools',
          '*',
          '--strict-mcp-config',
          '--safe-mode',
          '--disable-slash-commands',
          '--no-session-persistence', '--system-prompt-file', 'system.txt',
          if (model != null) ...['--model', model],
        ];
        input = jsonEncode({
          'type': 'user',
          'message': {
            'role': 'user',
            'content': [
              {'type': 'text', 'text': prompt},
              for (final png in images)
                {
                  'type': 'image',
                  'source': {
                    'type': 'base64',
                    'media_type': 'image/png',
                    'data': base64Encode(png),
                  },
                },
            ],
          },
        });
      case AgentCli.codex:
        arguments = [
          'exec', '--sandbox', 'read-only', '--json', '--skip-git-repo-check', '--ephemeral', //
          '--ignore-user-config', '--ignore-rules',
          '-c', 'features.shell_tool=false', '-c', 'features.apps=false',
          '-c', 'web_search=disabled',
          for (final name in names) '--image=$name',
          '-',
        ];
        input = '$_answerOnly\n\n$system\n\n$prompt';
    }

    ensureActive();
    final Process process;
    try {
      process = await _start(program, arguments, environment, directory: directory);
    } on ProcessException {
      throw BridgeException('${cli.label} could not be started.');
    }
    void stop() => _kill(process);
    cancel.onCancel(stop);
    try {
      return await _answer(cli, process, input, directory, cancel);
    } finally {
      cancel.removeCancel(stop);
    }
  } finally {
    // Windows can keep a stopped program's directory open for a moment.
    await temporary.delete(recursive: true).catchError((Object _) => temporary);
  }
}

Future<String> _answer(
  AgentCli cli,
  Process process,
  String input,
  String directory,
  AiHttpCancel cancel,
) async {
  String? answer, failure;
  var forbidden = false, timedOut = false, received = 0;
  final errors = StringBuffer();

  void event(Json value) {
    switch (cli) {
      case AgentCli.antigravity:
        if (value['event'] == 'result') {
          final result = value['result'] as Json;
          if (result['status'] == 'SUCCESS') {
            answer = result['response'] as String?;
          } else {
            failure = '${result['error'] ?? result['status']}';
          }
        } else if (value['event'] == 'step_update') {
          final step = value['step_update'] as Json;
          if (step['step_type'] != 'tool' || step['state'] != 'DONE') return;
          final info = step['tool_info'] as Json?;
          final path = (info?['parameters'] as Json?)?['Path'] as String?;
          final ownFile =
              step['tool_name'] == 'read_file' &&
              path != null &&
              path.startsWith(directory) &&
              !path.contains('..');
          if (!ownFile) forbidden = true;
        }
      case AgentCli.claudeCode:
        if (value['type'] == 'result') {
          if (value['is_error'] == true) {
            failure = '${value['result'] ?? value['subtype']}';
          } else {
            answer = value['result'] as String?;
          }
        } else if (value['type'] == 'assistant') {
          final content = (value['message'] as Json?)?['content'];
          if (content is List && content.any((part) => part is Map && part['type'] == 'tool_use')) {
            forbidden = true;
          }
        }
      case AgentCli.codex:
        if (value['type'] == 'turn.failed' || value['type'] == 'error') {
          failure = '${(value['error'] as Json?)?['message'] ?? value['message']}';
        } else if (value['item'] case final Json item) {
          if (const {
            'command_execution',
            'file_change',
            'mcp_tool_call',
            'web_search',
          }.contains(item['type'])) {
            forbidden = true;
          } else if (value['type'] == 'item.completed' && item['type'] == 'agent_message') {
            answer = item['text'] as String?;
          }
        }
    }
    if (forbidden) _kill(process);
  }

  final output = process.stdout
      .transform(const Utf8Decoder(allowMalformed: true))
      .transform(const LineSplitter())
      .listen((line) {
        received += line.length;
        if (received > _maxOutput) return _kill(process);
        if (!line.startsWith('{')) return;
        try {
          event(jsonDecode(line) as Json);
        } on FormatException {
          // A progress line that only looks like JSON.
        }
      })
      .asFuture<void>();
  final diagnostics = process.stderr.transform(const Utf8Decoder(allowMalformed: true)).listen((
    text,
  ) {
    if (errors.length < 4000) errors.write(text);
  }).asFuture<void>();

  try {
    process.stdin.add(utf8.encode('$input\n'));
    await process.stdin.close();
  } on IOException {
    // The program exited before reading; its own message says why.
  }
  final code = await process.exitCode.timeout(
    _runTimeout,
    onTimeout: () {
      timedOut = true;
      _kill(process);
      return -1;
    },
  );
  // A child the program left behind can hold the pipes open.
  await Future.wait([output, diagnostics]).timeout(const Duration(seconds: 5), onTimeout: () => []);

  if (cancel.isCancelled) throw const BridgeException('Cancelled');
  if (forbidden) {
    throw BridgeException('${cli.label} tried to use a tool, so the request was stopped.');
  }
  if (timedOut) throw BridgeException('${cli.label} did not answer in time.');
  final text = answer;
  if (failure == null && text != null && text.trim().isNotEmpty) return text;

  final detail = (failure ?? '$errors').trim();
  if (RegExp(
    r'authentication required|not logged in|not signed in|please run /login|401 unauthorized',
    caseSensitive: false,
  ).hasMatch(detail)) {
    throw BridgeException(cli.notSignedIn);
  }
  final short = detail.length > 400 ? detail.substring(0, 400) : detail;
  throw BridgeException(
    short.isEmpty ? '${cli.label} returned no answer (exit code $code).' : '${cli.label}: $short',
  );
}
