// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
part of '../../ai_assistant.dart';

extension _AiDesignTeam on _AiAssistantState {
  Future<void> profile(String action, {bool initial = false}) async {
    _cubit.setBusy(true);
    try {
      if (action == 'save') {
        if (cloud != null) {
          providerFor(false).endpoint('chat/completions');
        } else {
          if (textModel.text.isNotEmpty) providerFor(false).endpoint('chat/completions');
          if (imageModel.text.isNotEmpty) providerFor(true).endpoint('images/generations');
        }
        final b = widget.document.aiBudget;
        final existing = await AiSettings.load();
        await AiSettings.save({
          ...?existing,
          'cloud': cloud?.name,
          'cloudKeys': {
            for (final e in cloudKeys.entries)
              if (e.key.cli == null) e.key.name: e.value.text.trim(),
          },
          'textUrl': textUrl.text,
          'textModel': textModel.text,
          'textKey': textKey.text,
          'imageUrl': imageUrl.text,
          'imageModel': imageModel.text,
          'imageKey': imageKey.text,
          'webUi': webUi,
          'maxRequests': b.maxRequests,
          'maxOutputTokens': b.maxOutputTokens,
          'maxImages': b.maxImages,
          'allowlist': b.allowedModels.toList(),
        });
      } else if (action == 'load') {
        final p = await AiSettings.load();
        if (!mounted) return;
        if (p == null) {
          if (!initial) _cubit.setStatus('No stored profile.');
          return;
        }
        final chosen = CloudAi.fromName(p['agentDefault']);
        _updateState(() {
          final preferences = p['agentInstructions'];
          agentInstructions = preferences is String ? preferences.trim() : '';
          // A chosen command line agent stays selected even while it cannot be reached.
          cloud = _apple
              ? widget.connectedProvider
              : widget.connectedProvider ??
                    (chosen?.cli != null ? chosen : CloudAi.fromName(p['cloud']));
          for (final e in cloudKeys.entries) {
            e.value.text = (p['cloudKeys'] as Json? ?? {})[e.key.name] as String? ?? '';
          }
          textUrl.text = p['textUrl'] as String? ?? textUrl.text;
          textModel.text = p['textModel'] as String? ?? textModel.text;
          textKey.text = p['textKey'] as String? ?? textKey.text;
          imageUrl.text = p['imageUrl'] as String? ?? imageUrl.text;
          imageModel.text = p['imageModel'] as String? ?? imageModel.text;
          imageKey.text = p['imageKey'] as String? ?? imageKey.text;
          webUi = p['webUi'] as bool? ?? webUi;
          comfyWorkflow = null;
          widget.document.aiBudget.restoreLimits(p);
        });
      } else {
        await AiSettings.clear();
        if (mounted) {
          _updateState(() {
            for (final c in [...cloudKeys.values, textKey, imageKey]) {
              c.clear();
            }
          });
        }
      }
      if (action != 'load') await checkAiConnection();
      if (mounted) {
        _cubit.setStatus(
          action == 'save'
              ? 'API key saved securely. Ready to send requests.'
              : action == 'load'
              ? 'Saved provider profile loaded.'
              : 'Saved keys removed.',
        );
      }
    } catch (e) {
      if (mounted) {
        _cubit.setStatus(
          e is BridgeException
              ? e.message
              : 'Secure profile operation failed. No plaintext fallback.',
        );
      }
    } finally {
      if (mounted) _cubit.setBusy(false);
    }
  }

  String artworkBrief(String input) {
    final rect = widget.document.projection?['rect'];
    return [
      'Create an original raster asset for an Akai MPC skin. Produce the requested asset alone, '
          'with a clear silhouette and readable contrast at hardware size. Use transparent edges '
          'for isolated assets when the generator supports transparency. Leave native control labels '
          'and parameter readouts to the editor unless the user specifically asks for lettering.',
      if (rect != null) 'Current editor canvas bounds in pixels: ${jsonEncode(rect)}.',
      if (agentInstructions.isNotEmpty)
        'Use relevant visual preferences only: ${jsonEncode(agentInstructions)}.',
      'Artwork brief: ${jsonEncode(input)}.',
    ].join(' ');
  }

  Future<Uint8List> createImage(AiProvider provider, String input, {Uint8List? reference}) {
    final assetPrompt = artworkBrief(input);
    return cloud != null || comfyWorkflow == null
        ? provider.image(assetPrompt, webUi: cloud == null && webUi, reference: reference)
        : provider.comfyImage(comfyWorkflow!, assetPrompt);
  }

  Future<void> designBrief() async {
    final fields = [for (var i = 0; i < 4; i++) TextEditingController()];
    const labels = [
      'Primary workflow / musical goal',
      'Essential controls or functions',
      'Visual style and contrast',
      'Target hardware and preferences',
    ];
    try {
      final yes = await showDialog<bool>(
        context: context,
        builder: (c) => AlertDialog(
          title: const Text('Guided design brief'),
          content: SizedBox(
            width: 520,
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                for (var i = 0; i < fields.length; i++)
                  TextField(
                    controller: fields[i],
                    decoration: InputDecoration(labelText: labels[i]),
                    maxLines: 2,
                  ),
              ],
            ),
          ),
          actions: [
            TextButton(onPressed: () => Navigator.pop(c, false), child: const Text('Cancel')),
            FilledButton(onPressed: () => Navigator.pop(c, true), child: const Text('Use brief')),
          ],
        ),
      );
      if (yes == true && mounted) {
        _updateState(
          () => prompt.text = [
            for (var i = 0; i < fields.length; i++) '${labels[i]}: ${fields[i].text.trim()}',
          ].join('\n'),
        );
      }
    } finally {
      for (final c in fields) {
        c.dispose();
      }
    }
  }

  Future<void> _reviewCanvas({String? brief, Uint8List? reference}) async {
    if (busy) return;
    final doc = widget.document;
    final page = doc.projection;
    await _cubit.runTask(
      'Reviewing canvas',
      (ctx) async {
        final id = generation;
        try {
          await Future<void>.delayed(const Duration(milliseconds: 700));
          if (!mounted || id != generation || page != doc.projection) return;
          final shot = await BoardShot.capture(doc);
          if (!mounted || id != generation || page != doc.projection) return;
          final metricsOnly = _apple || cloud == null;
          final report = await _specialist(
            StudioRole.reviewer,
            id,
            metricsOnly
                ? 'Review only the supplied measured pixel statistics. You cannot see shapes or text. Give one short observation and one limitation.'
                : 'Inspect the last PNG (actual editor canvas) against the brief and first concept PNG if present. Check inactive dial arcs and small captions against the panel, button rims against fills, selected highlights and clipped or mismatched frame corners. Inspect Filter 1, Power, SMOOTH and LFO when visible. Report concrete visible issues with locations and fixes. Never claim a hardware check. Keep to three sentences.',
            jsonEncode({
              'screen': doc.screen?['name'],
              'request': brief ?? 'Review this MPC skin',
              'measurements': shot.metrics,
              'hasConcept': !metricsOnly && reference != null,
            }),
            images: metricsOnly ? const [] : [if (reference != null) reference, shot.png],
          );
          if (!mounted || id != generation || page != doc.projection) return;
          _updateState(() {
            messages.add({
              'role': 'assistant',
              'content':
                  'Reviewer · ${metricsOnly ? "Pixel metrics" : "Canvas"} · ${doc.screen?["name"]}\n$report',
            });
          });
          _cubit.setStatus('Review complete');
          _revealLatest();
          await _saveChat();
        } catch (e) {
          if (mounted && id == generation) {
            _cubit.setStatus(
              e is BridgeException ? 'Review stopped. ${e.message}' : 'Canvas review unavailable.',
            );
          }
        } finally {
          if (mounted && id == generation) {
            _updateState(() => active = null);
          }
        }
      },
      status: 'Capturing canvas…',
      onCancel: _cancelRequest,
    );
  }
}
