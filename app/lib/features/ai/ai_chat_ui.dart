// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
part of '../../ai_assistant.dart';

extension _AiChatUi on _AiAssistantState {
  Widget _artworkPreview(Uint8List bytes, String label) => Semantics(
    label: label,
    image: true,
    button: true,
    child: InkWell(
      onTap: () => showDialog<void>(
        context: context,
        builder: (dialog) => Dialog.fullscreen(
          child: Scaffold(
            appBar: AppBar(title: Text(label), leading: const CloseButton()),
            body: SafeArea(
              child: InteractiveViewer(
                minScale: 1,
                maxScale: 5,
                child: SizedBox.expand(child: Image.memory(bytes, fit: BoxFit.contain)),
              ),
            ),
          ),
        ),
      ),
      child: ClipRRect(
        borderRadius: BorderRadius.circular(6),
        child: Image.memory(
          bytes,
          width: double.infinity,
          height: 128,
          fit: BoxFit.contain,
          gaplessPlayback: true,
        ),
      ),
    ),
  );

  List<Widget> _threadContent() => [
    for (final message in messages)
      ListTile(
        title: Text(message['role'].toString()),
        subtitle: SelectableText(message['content'].toString()),
      ),
    if (chatDecision case final decision?)
      Padding(
        padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 4),
        child: Wrap(
          spacing: 8,
          runSpacing: 4,
          children: [
            if (decision.type == AgentDecisionType.choice)
              for (final choice in decision.options)
                OutlinedButton(
                  onPressed: busy ? null : () => answerDecision(decision, choice),
                  child: Text(choice),
                ),
            if (decision.type == AgentDecisionType.colour)
              OutlinedButton.icon(
                onPressed: busy ? null : () => answerDecision(decision),
                icon: const Icon(Icons.palette_outlined),
                label: const Text('Choose colour'),
              ),
            if (decision.type == AgentDecisionType.widget)
              OutlinedButton.icon(
                onPressed: busy ? null : () => answerDecision(decision),
                icon: const Icon(Icons.widgets_outlined),
                label: const Text('Choose UI element'),
              ),
          ],
        ),
      ),
    if (designReference case final reference?)
      Padding(
        padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 4),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            _artworkPreview(reference, 'Design reference preview'),
            TextButton(
              onPressed: busy
                  ? null
                  : () => setState(() {
                      if (identical(designWork?.image, reference)) designWork = null;
                      designReference = null;
                      conversation.concept = null;
                      unawaited(_saveChat());
                    }),
              child: const Text('Remove design reference'),
            ),
          ],
        ),
      ),
    if (chatPlan case final plan?)
      Padding(
        padding: const EdgeInsets.fromLTRB(12, 4, 12, 8),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            if (plan.backgroundPreview case final preview?)
              _artworkPreview(preview, 'Artwork preview'),
            if (plan.artworkPreviews.isNotEmpty)
              Wrap(
                spacing: 8,
                runSpacing: 4,
                children: [
                  for (final image in plan.artworkPreviews)
                    Image.memory(image, width: 96, height: 56, fit: BoxFit.contain),
                ],
              ),
            if (plan.overlaps) const Text('This design overlaps existing controls.'),
            for (final detail in plan.details) Text(detail),
            const SizedBox(height: 8),
            Wrap(
              spacing: 8,
              runSpacing: 4,
              children: [
                if (!widget.docked)
                  FilledButton(
                    onPressed: busy ? null : approveChatPlan,
                    child: const Text('Apply draft'),
                  ),
                TextButton(
                  onPressed: busy ? null : () => setState(() => chatPlan = null),
                  child: const Text('Discard'),
                ),
              ],
            ),
          ],
        ),
      ),
    if (candidate != null) ...[
      _artworkPreview(candidate!, 'Generated artwork preview'),
      Wrap(
        spacing: 8,
        children: [
          TextButton(onPressed: busy ? null : saveImage, child: const Text('Save PNG')),
          if (canPlaceAgentElement(widget.document))
            FilledButton(
              onPressed: busy ? null : addArtworkToScreen,
              child: const Text('Add artwork to screen'),
            ),
        ],
      ),
    ],
    if (!widget.docked && chatPlan == null && designWork != null)
      FilledButton(
        onPressed: busy ? null : () => run(false, buildDesign: true, forceAction: true),
        child: const Text('Build on screen'),
      ),
    if (draft != null && draftPreview != null) ...[
      if (alternatives.length > 1)
        Wrap(
          spacing: 4,
          children: [
            for (var i = 0; i < alternatives.length; i++)
              ChoiceChip(
                label: Text('Variant ${i + 1}'),
                selected: alternatives[i].$1['output'] == draft!['output'],
                onSelected: busy
                    ? null
                    : (_) async {
                        final entry = alternatives[i];
                        final id = ++generation;
                        setState(() => busy = true);
                        try {
                          await showDraft(
                            entry.$1,
                            entry.$2,
                            id,
                            preferred: widget.document.screen,
                          );
                        } catch (e) {
                          if (mounted) setState(() => status = e.toString());
                        } finally {
                          if (mounted) setState(() => busy = false);
                        }
                      },
              ),
          ],
        ),
      const Text('Original (native projection)'),
      SizedBox(
        height: 240,
        child: IgnorePointer(
          child: ExcludeFocus(child: SkinCanvas(document: widget.document)),
        ),
      ),
      const Text('Draft preview (native projection; GPU fidelity not verified)'),
      if (!widget.document.generic)
        TextButton.icon(
          onPressed: busy
              ? null
              : () => showDialog<void>(
                  context: context,
                  builder: (_) => GpuPreviewDialog(document: draftPreview!),
                ),
          icon: const Icon(Icons.show_chart),
          label: const Text('Review C++ graph samples with draft palette'),
        ),
      if (draftPreview!.screens.isNotEmpty)
        Wrap(
          spacing: 4,
          children: [
            for (final s in draftPreview!.screens)
              TextButton(
                onPressed: busy
                    ? null
                    : () async {
                        await draftPreview!.selectScreen(s);
                        if (mounted) setState(() {});
                      },
                child: Text(s['name'].toString()),
              ),
          ],
        ),
      SizedBox(
        height: 300,
        child: IgnorePointer(
          child: ExcludeFocus(
            child: SkinCanvas(key: ValueKey(draft!['revision']), document: draftPreview!),
          ),
        ),
      ),
      if (draft!['assets'] is List)
        for (final asset in draft!['assets'] as List) ...[
          Text(asset['path'].toString()),
          Row(
            children: [
              Expanded(
                child: StoreImage(
                  '${widget.document.projection?['assetRoot']}/${asset['path']}',
                  height: 120,
                  fit: BoxFit.contain,
                ),
              ),
              Expanded(
                child: StoreImage(
                  '${draftPreview!.projection?['assetRoot']}/${asset['path']}',
                  height: 120,
                  fit: BoxFit.contain,
                ),
              ),
            ],
          ),
        ],
      Text('Validation warnings: ${(draft!['diagnostics'] as List).length}'),
      for (final d in draft!['diagnostics'] as List) Text(d['message'].toString()),
      SelectableText(const JsonEncoder.withIndent('  ').convert(proposedBatches)),
      Row(
        children: [
          FilledButton(onPressed: busy ? null : approve, child: const Text('Approve draft')),
          TextButton(
            onPressed: busy
                ? null
                : () => setState(() {
                    alternatives.clear();
                    draft = null;
                    draftPreview?.dispose();
                    draftPreview = null;
                  }),
            child: const Text('Reject draft'),
          ),
        ],
      ),
    ],
  ];

  Future<void> _smoothDials() async {
    if (busy) return;
    final id = ++generation;
    setState(() {
      busy = true;
      status = 'Smoothing dial edges…';
    });
    try {
      final plan = await AgentEditPlan.smoothDials(
        widget.document,
        () => !mounted || id != generation,
      );
      if (!mounted || id != generation) return;
      setState(() {
        chatPlan = plan;
        _pendingBrief = null;
        _pendingConcept = null;
        status = 'Dial preview ready';
      });
      _revealLatest();
    } catch (e) {
      if (mounted && id == generation) {
        setState(() => status = e is BridgeException ? e.message : 'Dial smoothing failed.');
      }
    } finally {
      if (mounted && id == generation) setState(() => busy = false);
    }
  }

  List<(String, VoidCallback?)> _dockActions() => [
    ('New chat', _newChat),
    if (chatPlan == null &&
        designWork == null &&
        canPlaceAgentElement(widget.document) &&
        widget.document.nodes.any(
          (n) =>
              (n['data']?['image'] ?? n['data']?['filmStrip'])?.toString().startsWith(
                'rotary_ring_',
              ) ==
              true,
        ))
      ('Smooth dial edges', _smoothDials),
    if (appleAgentReady && !_apple) ('Use Apple Intelligence', () => _switchAgent(null)),
    for (final entry in cloudKeys.entries)
      if (entry.value.text.isNotEmpty && (_apple || cloud != entry.key))
        ('Use ${entry.key.label}', () => _switchAgent(entry.key)),
    (
      'Review canvas · ${_apple || cloud == null ? "local metrics" : cloud!.label}',
      () => _reviewCanvas(),
    ),
    if (_teamTrace.isNotEmpty)
      (
        'Agent steps',
        () => showDialog<void>(
          context: context,
          builder: (ctx) => AlertDialog(
            title: const Text('Agent steps'),
            content: Text(_teamTrace),
            actions: [TextButton(onPressed: () => Navigator.pop(ctx), child: const Text('Close'))],
          ),
        ),
      ),
    if (canPlaceAgentElement(widget.document)) ('Create UI element', proposeElement),
    if (appleArtwork) ('Apple Image Playground', generateAppleArtwork),
    if (imageAvailable)
      (
        imageService == null ? 'Generate artwork' : 'Generate with ${imageService!.label}',
        () => run(true),
      ),
    ('Draft bug report', draftIssue),
    if (!widget.advisoryOnly && widget.source != null) ...[
      ('Create editable draft', () => run(false, propose: true)),
      ('Design new screens', () => run(false, propose: true, newScreens: true)),
      ('AI design review', () => run(false, review: true)),
      (
        'Toggle reusable document instances',
        () => setState(() {
          includeDocument = !includeDocument;
          status = includeDocument ? 'Including reusable instances.' : 'Using screen context only.';
        }),
      ),
      if (widget.document.generic) ...[
        ('Refactor up to 8 screens', () => run(false, propose: true, fullRefactor: true)),
        ('Refactor entire TUI', refactorEntireTui),
        if (imageAvailable) ('Generate skin artwork variant', chooseArtwork),
      ],
    ],
    ('Guided design brief', designBrief),
    ('Budget / allowlist', configureBudget),
    if (supportsAiConnection) ('AI settings', () => showAiSettings(context)),
  ];

  void _acceptDictation(String words) {
    final previous = prompt.text.trimRight();
    final combined = previous.isEmpty ? words : '$previous $words';
    prompt.value = TextEditingValue(
      text: combined,
      selection: TextSelection.collapsed(offset: combined.length),
    );
    setState(() => dictating = false);
    _revealLatest();
  }

  void _sendFromDock() {
    if (busy || dictating || prompt.text.trim().isEmpty) return;
    // Capture the request before dismissing the keyboard resizes the dock.
    unawaited(run(false));
    FocusManager.instance.primaryFocus?.unfocus();
    widget.onShowConversation?.call();
  }

  Widget _dockChat() => LayoutBuilder(
    builder: (context, bounds) {
      final short = bounds.maxHeight < 155;
      final colours = Theme.of(context).colorScheme;
      final provider = _apple ? 'Apple Intelligence' : cloud?.label ?? 'Local';
      final screen = widget.document.screen?['name']?.toString();
      final online = showOnlineAssistant ? onlineAssistant(cloud) : null;
      final cancelRequest = active != null || _appleRequest != null;
      final commands = _dockActions();
      // Keep Send in the field's tap region until the gesture completes.
      final composer = TextFieldTapRegion(
        child: Padding(
          padding: const EdgeInsets.fromLTRB(8, 4, 8, 4),
          child: Row(
            children: [
              if (supportsAgentDictation)
                IconButton(
                  tooltip: 'Dictate request',
                  onPressed: busy
                      ? null
                      : () {
                          FocusManager.instance.primaryFocus?.unfocus();
                          setState(() => dictating = true);
                        },
                  icon: const Icon(Icons.mic_outlined),
                ),
              Expanded(
                child: TextField(
                  controller: prompt,
                  enabled: !busy,
                  maxLines: 1,
                  textInputAction: TextInputAction.send,
                  onSubmitted: (_) => _sendFromDock(),
                  decoration: const InputDecoration(
                    hintText: 'Ask about this screen',
                    isDense: true,
                    border: OutlineInputBorder(),
                  ),
                ),
              ),
              if (busy && cancelRequest)
                IconButton(
                  tooltip: 'Cancel request',
                  icon: const Icon(Icons.stop_circle_outlined),
                  onPressed: () {
                    _cancelRequest();
                    setState(() {
                      generation++;
                      busy = false;
                      active = null;
                      status = 'Cancelled';
                    });
                  },
                )
              else
                IconButton(
                  tooltip: 'Send request',
                  icon: const Icon(Icons.arrow_upward),
                  onPressed: busy ? null : _sendFromDock,
                ),
            ],
          ),
        ),
      );
      final header = (bounds.maxHeight - 60).clamp(0, 44).toDouble();
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          if (header >= 40)
            SizedBox(
              height: header,
              child: Row(
                children: [
                  Expanded(
                    child: Padding(
                      padding: const EdgeInsetsDirectional.only(start: 12),
                      child: Text(
                        screen == null ? 'AI Agent · $provider' : '$screen · $provider',
                        overflow: TextOverflow.ellipsis,
                        maxLines: 1,
                        style: const TextStyle(fontWeight: FontWeight.w600),
                      ),
                    ),
                  ),
                  PopupMenuButton<int>(
                    tooltip: 'Agent actions',
                    enabled: !busy && !dictating,
                    icon: const Icon(Icons.more_horiz),
                    onSelected: (index) {
                      FocusManager.instance.primaryFocus?.unfocus();
                      widget.onShowConversation?.call();
                      commands[index].$2?.call();
                    },
                    itemBuilder: (_) => [
                      for (var index = 0; index < commands.length; index++)
                        PopupMenuItem(value: index, child: Text(commands[index].$1)),
                    ],
                  ),
                  IconButton(
                    tooltip: widget.expanded ? 'Use compact panel' : 'Expand Agent',
                    onPressed: widget.onResize,
                    icon: Icon(widget.expanded ? Icons.close_fullscreen : Icons.open_in_full),
                  ),
                  IconButton(
                    tooltip: 'Minimize Agent',
                    onPressed: widget.onMinimize,
                    icon: const Icon(Icons.remove),
                  ),
                ],
              ),
            ),
          if (header >= 40) const Divider(height: 1),
          Expanded(
            key: const ValueKey('agent-body'),
            child: dictating
                ? SingleChildScrollView(
                    padding: const EdgeInsets.fromLTRB(12, 4, 8, 0),
                    child: _inlineDictation(),
                  )
                : Column(
                    children: [
                      if (!widget.voiceOnly && !short)
                        Expanded(
                          child: ListView(
                            controller: threadScroll,
                            keyboardDismissBehavior: ScrollViewKeyboardDismissBehavior.onDrag,
                            padding: const EdgeInsets.fromLTRB(8, 4, 8, 4),
                            children: [
                              if (messages.isEmpty &&
                                  chatPlan == null &&
                                  chatDecision == null &&
                                  draft == null &&
                                  candidate == null)
                                Padding(
                                  padding: const EdgeInsets.all(8),
                                  child: Text(
                                    'What would you like to change?',
                                    style: TextStyle(color: colours.onSurfaceVariant),
                                  ),
                                ),
                              ..._threadContent(),
                              if (online != null)
                                TextButton(
                                  onPressed: () async {
                                    if (!await launchUrl(
                                          online,
                                          mode: LaunchMode.externalApplication,
                                        ) &&
                                        mounted) {
                                      setState(
                                        () => status = 'Open ${online.toString()} in your browser.',
                                      );
                                    }
                                  },
                                  child: Text('Open ${cloud!.label} online'),
                                ),
                              if (chatPlan != null || designWork != null)
                                Align(
                                  alignment: Alignment.centerRight,
                                  child: Padding(
                                    padding: const EdgeInsets.symmetric(horizontal: 8),
                                    child: chatPlan != null
                                        ? Wrap(
                                            children: [
                                              if (_pendingBrief != null)
                                                TextButton(
                                                  onPressed: busy
                                                      ? null
                                                      : () => approveChatPlan(inspect: true),
                                                  child: Text(
                                                    _apple || cloud == null
                                                        ? 'Apply + local review'
                                                        : 'Apply + review · ${cloud!.label}',
                                                  ),
                                                ),
                                              FilledButton(
                                                onPressed: busy ? null : approveChatPlan,
                                                child: const Text('Apply draft'),
                                              ),
                                            ],
                                          )
                                        : FilledButton(
                                            onPressed: busy
                                                ? null
                                                : () => run(
                                                    false,
                                                    buildDesign: true,
                                                    forceAction: true,
                                                  ),
                                            child: const Text('Build on screen'),
                                          ),
                                  ),
                                ),
                            ],
                          ),
                        )
                      else
                        const Spacer(),
                      if (busy) const LinearProgressIndicator(minHeight: 2),
                      if (!widget.voiceOnly &&
                          !short &&
                          !status.startsWith('Usage:') &&
                          !status.startsWith('No requests') &&
                          status != 'Saved provider profile loaded.')
                        ConstrainedBox(
                          constraints: BoxConstraints(maxHeight: bounds.maxHeight * .24),
                          child: Padding(
                            padding: const EdgeInsets.symmetric(horizontal: 12),
                            child: Text(
                              status,
                              maxLines: bounds.maxHeight < 200 ? 1 : 2,
                              overflow: TextOverflow.ellipsis,
                              style: TextStyle(fontSize: 12, color: colours.onSurfaceVariant),
                            ),
                          ),
                        ),
                      ConstrainedBox(
                        key: const ValueKey('agent-composer'),
                        constraints: BoxConstraints(
                          maxHeight: short
                              ? (bounds.maxHeight -
                                        (header >= 40 ? header + 1 : 0) -
                                        (busy ? 2 : 0))
                                    .clamp(0.0, bounds.maxHeight)
                                    .toDouble()
                              : bounds.maxHeight * .42,
                        ),
                        child: SingleChildScrollView(reverse: true, child: composer),
                      ),
                    ],
                  ),
          ),
        ],
      );
    },
  );

  Widget _inlineDictation() => AgentDictation(
    autoStart: true,
    onDevice: _apple,
    onAccept: _acceptDictation,
    onCancel: () => setState(() => dictating = false),
  );
}
