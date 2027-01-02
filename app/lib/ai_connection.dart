// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';
import 'package:url_launcher/url_launcher.dart';

import 'ai_provider.dart';
import 'ai_settings.dart';
import 'platform/agent_cli.dart';
import 'platform/apple_agent.dart';
import 'ai_validation_stub.dart' if (dart.library.io) 'ai_validation_io.dart';
import 'widgets/studio_chrome.dart';

/// The connected provider. Nothing in this notifier stores a credential.
final aiConnection = ValueNotifier<CloudAi?>(null);
final appleAgentSelected = ValueNotifier<bool>(false);
final appleAgentReadiness = ValueNotifier<String>('unavailable');
bool get appleAgentReady => supportsAppleAgent && appleAgentReadiness.value == 'ready';
final aiAgentConnections = Listenable.merge([
  aiConnection,
  appleAgentSelected,
  appleAgentReadiness,
  _profileForDeckAgent,
]);
final _profileForDeckAgent = ValueNotifier<Map<String, dynamic>?>(null);

/// Where Deck Agent sends its requests while the app otherwise shows Apple Intelligence: on
/// Automatic it prefers a saved cloud key, because long requests do not fit the on-device model.
/// `null` when it stays on the device.
String? get deckAgentCloudDestination => appleAgentSelected.value
    ? deckAgentDestination(_profileForDeckAgent.value, connected: aiConnection.value)
    : null;

/// The same order as Deck Agent's own choice of provider.
@visibleForTesting
String? deckAgentDestination(Map<String, dynamic>? profile, {CloudAi? connected}) {
  if (_defaultAgent(profile) != 'automatic') return null;
  final keys = _profileKeys(profile);
  bool saved(Object? value) => value is String && value.trim().isNotEmpty;
  final legacy = CloudAi.fromName(profile?['cloud']);
  for (final service in [?connected, ?legacy, ...CloudAi.values]) {
    if (saved(keys[service.name]) || (service.cli != null && service == connected)) {
      return service.label;
    }
  }
  return saved(profile?['textUrl']) && saved(profile?['textModel']) ? 'your custom endpoint' : null;
}

int _appleCheck = 0;

Future<void> refreshAppleAgent({Map<String, dynamic>? profile}) async {
  if (!supportsAppleAgent) return;
  final check = ++_appleCheck;
  final model = appleModelStatus();
  final saved = profile ?? await AiSettings.load().catchError((Object _) => null);
  final readiness = await model;
  if (check != _appleCheck) return;
  appleAgentReadiness.value = readiness;
  _profileForDeckAgent.value = saved;
  final preference = _defaultAgent(saved);
  appleAgentSelected.value =
      (preference == 'automatic' || preference == 'apple') && readiness == 'ready';
}

bool get supportsAiConnection => true;
AiValidationClient? _activeValidation;
int _validationGeneration = 0;
bool _couldReadProfile = true;
final _keyChecks = <CloudAi, String>{};

String get _cloudExplanation {
  if (!_couldReadProfile) return 'Saved keys could not be read from secure storage.';
  if (_keyChecks.isEmpty) return 'There are no provider keys saved on this device.';
  return _keyChecks.entries.map((entry) => '${entry.key.label}: ${entry.value}').join('\n');
}

void cancelAiConnectionCheck() {
  _validationGeneration++;
  _activeValidation?.close();
  _activeValidation = null;
}

Map<String, dynamic> _profileKeys(Map<String, dynamic>? profile) {
  final saved = profile?['cloudKeys'];
  return saved is Map<String, dynamic> ? saved : const {};
}

String _defaultAgent(Map<String, dynamic>? profile) {
  final saved = profile?['agentDefault'];
  if (CloudAi.fromName(saved) != null) return saved as String;
  if (saved == 'apple' || saved == 'automatic-cloud') {
    return supportsAppleAgent ? saved as String : 'automatic';
  }
  if (saved == 'automatic') return 'automatic';
  final previous = CloudAi.fromName(profile?['cloud']);
  if (!supportsAppleAgent) return previous?.name ?? 'automatic';
  return profile?['preferAppleModel'] == false ? previous?.name ?? 'automatic-cloud' : 'automatic';
}

(String, String) _keyPage(CloudAi service) => switch (service) {
  CloudAi.gemini => ('Google AI Studio', 'https://aistudio.google.com/apikey'),
  CloudAi.claude => ('Claude Console', 'https://platform.claude.com/keys/api-keys'),
  CloudAi.openai => ('OpenAI Platform', 'https://platform.openai.com/api-keys'),
  _ => (service.cli!.label, service.cli!.installUrl),
};

String _keyStatus(int? status) => switch (status) {
  200 => 'Key accepted.',
  401 || 403 => 'Key rejected or lacks permission (HTTP $status).',
  429 => 'Provider is limiting requests (HTTP 429).',
  502 || 503 || 504 => 'Provider temporarily unavailable (HTTP $status).',
  null => 'Validation is unavailable.',
  _ => 'Key check failed (HTTP $status).',
};

Future<String> _testSavedProvider(CloudAi service, String key) async {
  final validator = AiValidationClient();
  int? code;
  try {
    code = await validator.status(service, key);
  } catch (_) {
    return 'Could not reach the provider for the key check.';
  } finally {
    validator.close();
  }
  if (code != 200) return _keyStatus(code);
  const maxTokens = 24;
  final budget = AiBudget()
    ..configureLimits({'maxRequests': 1, 'maxOutputTokens': maxTokens, 'maxImages': 0});
  final provider = service.text(key, budget: budget);
  try {
    await provider
        .chat(const [
          {'role': 'user', 'content': 'Reply with OK only.'},
        ], maxTokens: maxTokens)
        .timeout(const Duration(seconds: 25));
    return 'Key accepted. ${provider.model} returned a text reply.';
  } on AiHttpException catch (error) {
    return 'Key accepted. ${provider.model} could not reply (HTTP ${error.status}).';
  } on TimeoutException {
    return 'Key accepted. ${provider.model} timed out.';
  } catch (_) {
    return 'Key accepted. ${provider.model} returned no usable text.';
  } finally {
    provider.cancel();
  }
}

/// Select the first saved key that can authenticate to a provider. The
/// provider's models endpoint checks authentication without asking it to infer.
Future<CloudAi?> checkAiConnection({CloudAi? alsoCheck}) async {
  if (!supportsAiConnection) return null;
  cancelAiConnectionCheck();
  final generation = _validationGeneration;
  aiConnection.value = null;
  _keyChecks.clear();
  _couldReadProfile = true;
  Map<String, dynamic>? profile;
  try {
    profile = await AiSettings.load();
  } catch (_) {
    if (generation == _validationGeneration) _couldReadProfile = false;
    return null;
  }
  if (generation != _validationGeneration || profile == null) return null;
  final keys = _profileKeys(profile);
  final preferred = CloudAi.fromName(_defaultAgent(profile)) ?? CloudAi.fromName(profile['cloud']);
  // A chosen command line agent is never replaced by a provider that bills an API key. A key that
  // was just entered is still checked, without connecting it.
  final chosenCli = preferred?.cli == null ? null : preferred;
  final providers = [
    if (preferred != null) preferred,
    if (chosenCli != null) ?alsoCheck else ...CloudAi.keyed.where((value) => value != preferred),
  ];
  CloudAi? connected;
  for (final provider in providers) {
    if (connected != null && (alsoCheck == null || _keyChecks.containsKey(alsoCheck))) break;
    if (connected != null && alsoCheck != provider) continue;
    if (generation != _validationGeneration) return null;
    // A command line agent is only used when it was chosen, never as a fallback.
    final cli = provider.cli;
    if (cli != null) {
      final problem = await agentCliProblem(cli);
      if (generation != _validationGeneration) return null;
      _keyChecks[provider] = problem ?? 'Installed and signed in.';
      if (problem == null && connected == null) {
        connected = provider;
        aiConnection.value = provider;
      }
      continue;
    }
    final value = keys[provider.name];
    if (value is! String || value.trim().isEmpty) continue;
    final client = AiValidationClient();
    _activeValidation = client;
    try {
      final status = await client.status(provider, value.trim());
      if (generation != _validationGeneration) return null;
      _keyChecks[provider] = _keyStatus(status);
      if (status == 200 && connected == null && chosenCli == null) {
        connected = provider;
        aiConnection.value = provider;
      }
    } catch (_) {
      if (generation == _validationGeneration) {
        _keyChecks[provider] = 'Saved key found. Could not reach the provider.';
      }
    } finally {
      client.close();
      if (identical(_activeValidation, client)) _activeValidation = null;
    }
  }
  return connected;
}

Future<void> showAiSettings(BuildContext context, {bool setup = false}) async {
  if (!supportsAiConnection) return;
  await showDialog<void>(
    context: context,
    barrierDismissible: false,
    builder: (_) => _AiConnectionSettings(setup: setup),
  );
}

class _AiConnectionSettings extends StatefulWidget {
  const _AiConnectionSettings({required this.setup});
  final bool setup;

  @override
  State<_AiConnectionSettings> createState() => _AiConnectionSettingsState();
}

class _AiConnectionSettingsState extends State<_AiConnectionSettings> {
  final keyInput = TextEditingController();
  final instructions = TextEditingController();
  var profile = <String, dynamic>{};
  var defaultAgent = 'automatic';
  CloudAi? keyProvider;
  var busy = true, profileReadable = false, removeKey = false;
  String? status;

  bool get canEdit => profileReadable && !busy;
  bool _hasKey(CloudAi service) {
    final value = _profileKeys(profile)[service.name];
    return value is String && value.trim().isNotEmpty;
  }

  @override
  void initState() {
    super.initState();
    appleAgentReadiness.addListener(_refreshChoices);
    unawaited(load());
  }

  void _refreshChoices() {
    if (mounted) setState(() {});
  }

  Future<void> load() async {
    try {
      final saved = await AiSettings.load();
      await refreshAppleAgent(profile: saved ?? const {});
      if (!mounted) return;
      profileReadable = true;
      profile = saved ?? {};
      defaultAgent = _defaultAgent(profile);
      final savedInstructions = profile['agentInstructions'];
      instructions.text = savedInstructions is String ? savedInstructions : '';
    } catch (_) {
      if (mounted) status = 'Secure storage is unavailable.';
    } finally {
      if (mounted) setState(() => busy = false);
    }
  }

  Future<void> _paste() async {
    final provider = keyProvider;
    try {
      final data = await Clipboard.getData(Clipboard.kTextPlain);
      if (!mounted || !canEdit || keyProvider != provider) return;
      final text = data?.text?.trim();
      setState(() {
        if (text == null || text.isEmpty) {
          status = 'The clipboard contains no text.';
        } else {
          keyInput.value = TextEditingValue(
            text: text,
            selection: TextSelection.collapsed(offset: text.length),
          );
          removeKey = false;
          status = null;
        }
      });
    } catch (_) {
      if (mounted) setState(() => status = 'Could not paste from the clipboard.');
    }
  }

  Future<void> _openKeyPage(CloudAi provider) async {
    final (label, url) = _keyPage(provider);
    try {
      if (await launchUrl(Uri.parse(url), mode: LaunchMode.externalApplication)) return;
    } catch (_) {
      // The public URL is safe to show if the platform cannot open it.
    }
    if (mounted && keyProvider == provider) setState(() => status = 'Open $label at $url.');
  }

  Future<void> save() async {
    final provider = keyProvider;
    final key = keyInput.text.trim();
    if (key.contains(RegExp(r'\s')) || key.length > 1024) {
      setState(() => status = 'Paste a single API key without spaces or line breaks.');
      return;
    }
    setState(() {
      busy = true;
      status = 'Checking saved keys…';
    });
    try {
      final current = await AiSettings.load() ?? <String, dynamic>{};
      if (!mounted) return;
      final keys = Map<String, dynamic>.of(_profileKeys(current));
      if (provider != null) {
        if (removeKey) {
          keys.remove(provider.name);
        } else if (key.isNotEmpty) {
          keys[provider.name] = key;
        }
      }
      final preferred = CloudAi.fromName(defaultAgent);
      if (preferred != null && preferred.cli == null && !keys.containsKey(preferred.name)) {
        setState(() => status = 'Add a key for ${preferred.label} or choose another default.');
        return;
      }
      final updated = {
        ...current,
        'agentDefault': defaultAgent,
        'agentInstructions': instructions.text.trim(),
        'cloudKeys': keys,
      };
      await AiSettings.save(updated);
      if (!mounted) return;
      setState(() {
        profile = updated;
        keyInput.clear();
        removeKey = false;
      });
      await refreshAppleAgent(profile: updated);
      if (!mounted) return;
      final connected = await checkAiConnection(alsoCheck: key.isNotEmpty ? provider : null);
      if (!mounted) return;
      final desired = CloudAi.fromName(defaultAgent);
      setState(() {
        final activeAgent = appleAgentSelected.value ? 'Apple Intelligence' : connected?.label;
        status = [
          if (activeAgent != null) 'Active agent: $activeAgent.' else _cloudExplanation,
          if (activeAgent != null && desired != null && desired != connected)
            '${desired.label} is still your default. ${_keyChecks[desired] ?? 'Its key could not be verified.'}',
        ].join('\n');
      });
    } catch (_) {
      if (mounted) status = 'Could not save credentials securely.';
    } finally {
      if (mounted) setState(() => busy = false);
    }
  }

  Future<void> testSavedProviders() async {
    if (!canEdit) return;
    setState(() {
      busy = true;
      status = 'Testing saved providers…';
    });
    try {
      final keys = _profileKeys(await AiSettings.load());
      final candidates = CloudAi.keyed.where((service) {
        final key = keys[service.name];
        return key is String && key.trim().isNotEmpty;
      });
      final results = await Future.wait([
        for (final service in candidates)
          _testSavedProvider(
            service,
            (keys[service.name] as String).trim(),
          ).then((result) => '${service.label}: $result'),
      ]);
      if (mounted) {
        setState(
          () => status = results.isEmpty
              ? 'There are no provider keys saved on this device.'
              : results.join('\n'),
        );
      }
    } catch (_) {
      if (mounted) setState(() => status = 'Could not read the saved providers.');
    } finally {
      if (mounted) setState(() => busy = false);
    }
  }

  @override
  void dispose() {
    appleAgentReadiness.removeListener(_refreshChoices);
    keyInput.dispose();
    instructions.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final selected = keyProvider;
    return StudioModal(
      title: widget.setup ? 'Connect AI Agent' : 'AI settings',
      titleIcon: Icons.auto_awesome_outlined,
      width: 480,
      canClose: !busy,
      footer: Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          TextButton(
            onPressed: busy ? null : () => Navigator.pop(context),
            child: const Text('Close'),
          ),
          const SizedBox(width: 8),
          FilledButton(onPressed: canEdit ? save : null, child: const Text('Save and check')),
        ],
      ),
      child: SingleChildScrollView(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            if (widget.setup && status == null) Text(_cloudExplanation),
            if (profileReadable) ...[
              const SizedBox(height: 12),
              const Text('Default agent'),
              DropdownButton<String>(
                isExpanded: true,
                // Preserve a saved Apple preference while the model downloads.
                value: defaultAgent == 'apple' && !appleAgentReady ? 'automatic' : defaultAgent,
                onChanged: canEdit ? (value) => setState(() => defaultAgent = value!) : null,
                items: [
                  const DropdownMenuItem(value: 'automatic', child: Text('Automatic')),
                  if (appleAgentReady)
                    const DropdownMenuItem(value: 'apple', child: Text('Apple Intelligence')),
                  if (defaultAgent == 'automatic-cloud')
                    const DropdownMenuItem(
                      value: 'automatic-cloud',
                      child: Text('Automatic (cloud only)'),
                    ),
                  for (final service in CloudAi.available)
                    if (service.cli != null ||
                        _hasKey(service) ||
                        selected == service ||
                        defaultAgent == service.name)
                      DropdownMenuItem(value: service.name, child: Text(service.label)),
                ],
              ),
              if (CloudAi.fromName(defaultAgent)?.cli case final cli?)
                Text(
                  'Uses the ${cli.executable} program installed on this computer, with its own '
                  'sign-in (`${cli.signInCommand}`). No API key is needed.',
                ),
              const SizedBox(height: 12),
              const Text('API key provider'),
              DropdownButton<CloudAi>(
                isExpanded: true,
                value: selected,
                hint: const Text('Choose a provider'),
                onChanged: canEdit && keyInput.text.isEmpty && !removeKey
                    ? (provider) => setState(() {
                        if (defaultAgent == selected?.name &&
                            selected != null &&
                            !_hasKey(selected)) {
                          defaultAgent = 'automatic';
                        }
                        keyProvider = provider;
                        status = null;
                      })
                    : null,
                items: [
                  for (final service in CloudAi.keyed)
                    DropdownMenuItem(
                      value: service,
                      child: Text(
                        _hasKey(service) ? '${service.label} · key saved' : service.label,
                      ),
                    ),
                ],
              ),
              if (selected != null) ...[
                TextField(
                  controller: keyInput,
                  enabled: canEdit && !removeKey,
                  obscureText: true,
                  autocorrect: false,
                  enableSuggestions: false,
                  onChanged: (_) => setState(() {}),
                  decoration: InputDecoration(
                    labelText: '${selected.label} API key',
                    hintText: _hasKey(selected) ? 'Enter a replacement key' : null,
                    helperText: _keyChecks[selected],
                    helperMaxLines: 2,
                    suffixIcon: IconButton(
                      tooltip: 'Paste API key',
                      onPressed: canEdit && !removeKey ? _paste : null,
                      icon: const Icon(Icons.content_paste),
                    ),
                  ),
                ),
                Wrap(
                  children: [
                    TextButton.icon(
                      onPressed: canEdit ? () => _openKeyPage(selected) : null,
                      icon: const Icon(Icons.open_in_new, size: 16),
                      label: Text('Open ${_keyPage(selected).$1}'),
                    ),
                    if (keyInput.text.isNotEmpty)
                      TextButton(
                        onPressed: canEdit ? () => setState(keyInput.clear) : null,
                        child: const Text('Clear entry'),
                      ),
                    if (_hasKey(selected) && keyInput.text.isEmpty)
                      TextButton(
                        onPressed: canEdit
                            ? () => setState(() {
                                removeKey = !removeKey;
                                if (removeKey && defaultAgent == selected.name) {
                                  defaultAgent = 'automatic';
                                }
                              })
                            : null,
                        child: Text(removeKey ? 'Keep saved key' : 'Remove saved key'),
                      ),
                  ],
                ),
              ],
              if (CloudAi.values.any(_hasKey))
                OutlinedButton(
                  onPressed: canEdit ? testSavedProviders : null,
                  child: const Text('Test saved providers'),
                ),
              if (!widget.setup)
                ExpansionTile(
                  tilePadding: EdgeInsets.zero,
                  title: const Text('Agent instructions'),
                  children: [
                    TextField(
                      controller: instructions,
                      enabled: canEdit,
                      maxLines: 4,
                      maxLength: 900,
                      decoration: const InputDecoration(
                        labelText: 'Your preferences',
                        helperText: 'Language, visual style or how to explain edits.',
                      ),
                    ),
                  ],
                ),
            ],
            if (status != null) Text(status!),
            if (!busy && !profileReadable)
              TextButton(
                onPressed: () {
                  setState(() {
                    busy = true;
                    status = null;
                  });
                  unawaited(load());
                },
                child: const Text('Retry reading saved settings'),
              ),
            if (busy) ...[const SizedBox(height: 8), const LinearProgressIndicator()],
          ],
        ),
      ),
    );
  }
}
