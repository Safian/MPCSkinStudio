// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:material_ui/material_ui.dart';
import 'package:speech_to_text/speech_to_text.dart';

import 'core/studio_log.dart';

bool get supportsAgentDictation =>
    !kIsWeb &&
    const {
      TargetPlatform.iOS,
      TargetPlatform.android,
      TargetPlatform.macOS,
    }.contains(defaultTargetPlatform);

Future<String?> showAgentDictation(BuildContext context, {required bool onDevice}) =>
    showDialog<String>(
      context: context,
      builder: (dialog) => AlertDialog(
        title: const Text('Dictate an agent request'),
        content: SizedBox(
          width: 360,
          child: AgentDictation(
            onDevice: onDevice,
            onAccept: (text) => Navigator.pop(dialog, text),
            onCancel: () => Navigator.pop(dialog),
          ),
        ),
      ),
    );

final _recognizer = SpeechToText();
_AgentDictationState? _activeDictation;

enum _Phase { checking, ready, recording, finishing }

class AgentDictation extends StatefulWidget {
  const AgentDictation({
    super.key,
    required this.onDevice,
    required this.onAccept,
    required this.onCancel,
    this.autoStart = false,
  });

  final bool onDevice, autoStart;
  final ValueChanged<String> onAccept;
  final VoidCallback onCancel;

  @override
  State<AgentDictation> createState() => _AgentDictationState();
}

class _AgentDictationState extends State<AgentDictation> with WidgetsBindingObserver {
  var phase = _Phase.checking;
  var transcript = '';
  String? locale, error;
  List<LocaleName> locales = [];
  bool available = false;
  bool get recording => phase == _Phase.recording || phase == _Phase.finishing;

  @override
  void initState() {
    super.initState();
    _activeDictation = this;
    WidgetsBinding.instance.addObserver(this);
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (mounted) unawaited(_prepare());
    });
  }

  Future<void> _prepare() async {
    try {
      final ready = await _recognizer.initialize(
        onStatus: (value) => _activeDictation?._onStatus(value),
        onError: (value) => _activeDictation?._onError(value.errorMsg),
        options: [SpeechToText.androidNoBluetooth],
      );
      if (!mounted) return;
      if (!ready) {
        setState(() {
          phase = _Phase.ready;
          error = 'Allow microphone and speech recognition in system settings to dictate.';
        });
        return;
      }
      final languages = await _recognizer.locales();
      if (!mounted) return;
      setState(() {
        available = true;
        locales = languages;
        phase = _Phase.ready;
      });
      if (widget.autoStart) await _start();
    } catch (err) {
      StudioLog.warn('dictation', 'prepare failed: $err');
      if (mounted) {
        setState(() {
          phase = _Phase.ready;
          error = 'System speech recognition is unavailable.';
        });
      }
    }
  }

  Future<void> _start() async {
    if (!available || phase != _Phase.ready) return;
    setState(() {
      phase = _Phase.recording;
      error = null;
    });
    try {
      await _recognizer.listen(
        onResult: (result) {
          if (!mounted || !recording) return;
          setState(() {
            transcript = result.recognizedWords;
            if (result.finalResult) phase = _Phase.finishing;
          });
        },
        listenOptions: SpeechListenOptions(
          localeId: locale,
          listenFor: const Duration(seconds: 45),
          pauseFor: const Duration(seconds: 3),
          listenMode: ListenMode.dictation,
          partialResults: true,
          onDevice: widget.onDevice,
          cancelOnError: true,
        ),
      );
    } catch (err) {
      StudioLog.warn('dictation', 'listen failed: $err');
      _onError('');
    }
  }

  void _onStatus(String value) {
    if (!mounted || !recording) return;
    if (value == SpeechToText.doneStatus) {
      setState(() => phase = _Phase.ready);
    } else if (value == SpeechToText.notListeningStatus) {
      setState(() => phase = _Phase.finishing);
    }
  }

  void _onError(String code) {
    if (!mounted || !recording) return;
    setState(() {
      phase = _Phase.ready;
      error = switch (code) {
        'error_no_match' || 'error_speech_timeout' => 'No speech detected. Try again.',
        'error_permission' => 'Microphone or speech recognition permission is missing.',
        _ =>
          widget.onDevice
              ? 'On-device speech recognition could not start. Try another language.'
              : 'Could not recognize speech. Try again or type your request.',
      };
    });
  }

  Future<void> _stop() async {
    if (phase != _Phase.recording) return;
    setState(() => phase = _Phase.finishing);
    try {
      await _recognizer.stop();
    } catch (err) {
      StudioLog.warn('dictation', 'stop failed: $err');
      _onError('');
    }
  }

  @override
  void didChangeAppLifecycleState(AppLifecycleState state) {
    if (state == AppLifecycleState.hidden || state == AppLifecycleState.paused) {
      unawaited(_stop());
    }
  }

  @override
  void dispose() {
    if (identical(_activeDictation, this)) {
      _activeDictation = null;
      if (recording) unawaited(_recognizer.cancel().catchError((Object _) {}));
    }
    WidgetsBinding.instance.removeObserver(this);
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final text =
        error ??
        (transcript.isNotEmpty
            ? transcript
            : switch (phase) {
                _Phase.checking => 'Checking speech recognition…',
                _Phase.recording => 'Listening…',
                _Phase.finishing => 'Finishing dictation…',
                _Phase.ready => 'Ready to dictate',
              });
    final canUse = phase == _Phase.ready && transcript.trim().isNotEmpty;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      mainAxisSize: MainAxisSize.min,
      children: [
        Semantics(
          liveRegion: true,
          child: Text(text, maxLines: 3, overflow: TextOverflow.ellipsis),
        ),
        Row(
          children: [
            IconButton(
              tooltip: recording ? 'Stop dictation' : 'Start dictation',
              icon: Icon(recording ? Icons.stop_circle_outlined : Icons.mic_outlined),
              onPressed: !available
                  ? null
                  : switch (phase) {
                      _Phase.ready => _start,
                      _Phase.recording => _stop,
                      _ => null,
                    },
            ),
            PopupMenuButton<String>(
              tooltip: 'Dictation language',
              icon: const Icon(Icons.language),
              enabled: !recording && locales.isNotEmpty,
              onSelected: (value) => setState(() => locale = value.isEmpty ? null : value),
              itemBuilder: (_) => [
                CheckedPopupMenuItem(
                  value: '',
                  checked: locale == null,
                  child: const Text('System default'),
                ),
                for (final item in locales)
                  CheckedPopupMenuItem(
                    value: item.localeId,
                    checked: locale == item.localeId,
                    child: Text(item.name),
                  ),
              ],
            ),
            const Spacer(),
            if (canUse)
              TextButton(
                onPressed: () => widget.onAccept(transcript.trim()),
                child: const Text('Use text'),
              ),
            IconButton(
              tooltip: 'Cancel dictation',
              onPressed: widget.onCancel,
              icon: const Icon(Icons.close),
            ),
          ],
        ),
      ],
    );
  }
}
