// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async' show unawaited;
import 'dart:convert';

import 'package:flutter/foundation.dart' show kIsWeb;

import 'platform/skin_store_default.dart' show appStore;
import 'platform/store_image.dart';
import 'platform/apple_image.dart';
import 'platform/apple_agent.dart';
import 'ai_screen_element.dart';
import 'agent_chat_action.dart';
import 'agent_team.dart';
import 'catalogue_panel.dart';
import 'inspector_colour.dart';
import 'agent_dictation.dart';
import 'ai_connection.dart';

import 'dart:typed_data';

import 'image_candidate.dart';
import 'geometry.dart';
import 'studio_materials_stub.dart' if (dart.library.ffi) 'studio_materials.dart';
import 'core/skin_structure.dart' show maxPlacedElements;

import 'package:file_picker/file_picker.dart';
import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:material_ui/material_ui.dart';

import 'ai_provider.dart';
import 'ai_settings.dart';
import 'assistant_scope.dart';
import 'issue_report.dart';
import 'project_chat.dart';
import 'widgets/studio_settings_dialog.dart';
import 'runtime/resource_orchestrator.dart';
import 'state/ai_assistant_cubit.dart';

import 'package:url_launcher/url_launcher.dart';

import 'tool_bridge.dart';
import 'document.dart';
import 'canvas.dart';
import 'gpu_preview.dart';
part 'features/ai/ai_budget_helpers.dart';
part 'features/ai/ai_design_team.dart';
part 'features/ai/ai_chat_actions.dart';
part 'features/ai/ai_chat_ui.dart';

class AiAssistant extends StatefulWidget {
  const AiAssistant({
    super.key,
    required this.document,
    this.advisoryOnly = false,
    this.connectedProvider,
    this.currentScreenHelp = false,
    this.advancedSettings = false,
    this.useAppleModel = false,
    this.docked = false,
    this.visible = true,
    this.voiceOnly = false,
    this.expanded = false,
    this.openVoice = 0,
    this.onResize,
    this.onMinimize,
    this.onShowConversation,
  });
  final StudioDocument document;
  final bool advisoryOnly, currentScreenHelp, advancedSettings, useAppleModel;
  final bool docked, visible, voiceOnly, expanded;
  final int openVoice;
  final VoidCallback? onResize, onMinimize, onShowConversation;
  final CloudAi? connectedProvider;
  ToolBridge get bridge => document.bridge;
  String? get source => document.source;
  @override
  State<AiAssistant> createState() => _AiAssistantState();
}

class _AiAssistantState extends State<AiAssistant> {
  late final AiAssistantCubit _cubit = AiAssistantCubit(orchestrator: studioOrchestrator);

  final textUrl = TextEditingController(text: 'http://127.0.0.1:1234/v1');
  final imageUrl = TextEditingController(text: 'http://127.0.0.1:7860');
  final textModel = TextEditingController(), imageModel = TextEditingController();
  final textKey = TextEditingController(), imageKey = TextEditingController();
  final prompt = TextEditingController();
  late ProjectChat conversation;
  List<Json> get messages => conversation.messages;
  final threadScroll = ScrollController();
  AiProvider? active;
  AppleAgentRequest? _appleRequest;
  late bool _apple = widget.useAppleModel;
  String? _pendingBrief;
  Uint8List? _pendingConcept;
  String _teamTrace = '';
  Uint8List? candidate;
  AgentEditPlan? chatPlan;
  Uint8List? get designReference => conversation.reference;
  set designReference(Uint8List? value) => conversation.reference = value;
  ({Json page, String request, Uint8List image, AgentChatAction? action})? designWork;
  AgentDecision? chatDecision;
  Json? decisionPage;
  bool appleArtwork = false;
  String agentInstructions = '';
  bool includeDocument = false, webUi = true, showOnlineAssistant = false;
  Json? draft;

  bool get busy => _cubit.state.busy;
  String get status => _cubit.state.status;
  int get generation => _cubit.state.generation;
  bool get dictating => _cubit.state.dictating;

  void _updateState(VoidCallback fn) {
    if (mounted) setState(fn);
  }
  final alternatives = <(Json, List<dynamic>)>[];
  String? alternativeBase;
  StudioDocument? draftPreview;
  List<dynamic> proposedBatches = [];
  final artworkSlots = <String>{};
  Json? comfyWorkflow;
  CloudAi? cloud = CloudAi.openai;
  final cloudKeys = {for (final service in CloudAi.values) service: TextEditingController()};
  CloudAi? get imageService {
    if (_apple) return null;
    final current = cloud;
    if (current == null && !_apple) return null;
    if (current != null &&
        current.supportsImages &&
        (!_apple || cloudKeys[current]!.text.trim().isNotEmpty)) {
      return current;
    }
    for (final service in CloudAi.values) {
      if (service.supportsImages && cloudKeys[service]!.text.trim().isNotEmpty) return service;
    }
    return null;
  }

  bool get imageAvailable => imageService != null || (cloud == null && !_apple);
  bool get referenceImages =>
      cloud == CloudAi.gemini || (cloud == null && webUi && comfyWorkflow == null);

  AiProvider providerFor(bool image) {
    final service = image ? imageService : cloud;
    final budget = widget.document.aiBudget;
    if (service != null) {
      final key = cloudKeys[service]!.text;
      return image ? service.image(key, budget: budget) : service.text(key, budget: budget);
    }
    return image
        ? AiProvider(imageUrl.text, imageModel.text, imageKey.text, budget: budget)
        : AiProvider(textUrl.text, textModel.text, textKey.text, budget: budget);
  }

  @override
  void initState() {
    super.initState();
    _cubit.setDictating(widget.openVoice > 0 && supportsAgentDictation);
    cloud = _apple ? widget.connectedProvider : widget.connectedProvider ?? cloud;
    conversation = widget.document.chat;
    conversation.addListener(_resetThread);
    widget.document.addListener(_syncConversation);
    final concept = conversation.concept;
    final doc = widget.document;
    if (concept != null &&
        designReference != null &&
        doc.projection != null &&
        concept['request'] is String &&
        concept['tab'] == doc.screen?['tab'] &&
        concept['screen'] == doc.screen?['screen'] &&
        concept['revision'] == doc.inspection?['revision']) {
      designWork = (
        page: doc.projection!,
        request: concept['request'] as String,
        image: designReference!,
        action: null,
      );
    }
    profile('load', initial: true).then((_) {
      if (mounted && conversation.unreadable) {
        _cubit.setStatus('Cannot load this chat. Start a new chat to reset it.');
      }
    });
    if (messages.isNotEmpty) _revealLatest();
    if (!widget.advancedSettings) {
      appleImageAvailable().then((available) {
        if (mounted && available) _updateState(() => appleArtwork = true);
      });
    }
  }

  @override
  void didUpdateWidget(AiAssistant oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (!identical(widget.document, oldWidget.document)) {
      oldWidget.document.removeListener(_syncConversation);
      widget.document.addListener(_syncConversation);
      _syncConversation();
    }
    if (_apple && !appleAgentReady) {
      // A local request must never continue on a different provider.
      if (busy) {
        _cancelRequest();
        _cubit.cancelActive(status: 'Local request cancelled.');
        active = null;
      }
      _apple = false;
      cloud = widget.connectedProvider;
    }
    if (!widget.visible) {
      _cubit.setDictating(false);
    } else {
      if (widget.openVoice != oldWidget.openVoice && supportsAgentDictation) {
        _cubit.setDictating(true);
      }
      if (!oldWidget.visible || oldWidget.voiceOnly && !widget.voiceOnly) _revealLatest();
    }
  }

  Future<void> _saveChat() async {
    try {
      await conversation.save();
    } catch (_) {
      if (mounted) _cubit.setStatus('Chat could not be saved on this device.');
    }
  }

  void _syncConversation() {
    final next = widget.document.chat;
    if (identical(next, conversation)) return;
    conversation.removeListener(_resetThread);
    conversation = next;
    conversation.addListener(_resetThread);
    if (mounted) _resetThread();
  }

  void _resetThread() {
    _cancelRequest();
    _cubit.reset();
    draftPreview?.dispose();
    _updateState(() {
      prompt.clear();
      draftPreview = null;
      draft = null;
      alternatives.clear();
      alternativeBase = null;
      proposedBatches = [];
      artworkSlots.clear();
      chatPlan = null;
      chatDecision = null;
      decisionPage = null;
      designWork = null;
      candidate = null;
      showOnlineAssistant = false;
      active = null;
      _teamTrace = '';
      _pendingBrief = null;
      _pendingConcept = null;
    });
  }

  Future<void> _newChat() async {
    if (busy) return;
    final accepted = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Start a new chat?'),
        content: const Text(
          'Clear this project’s messages, summary, reference and pending drafts? Your design and Undo history will stay intact.',
        ),
        actions: [
          TextButton(onPressed: () => Navigator.pop(ctx, false), child: const Text('Cancel')),
          FilledButton(onPressed: () => Navigator.pop(ctx, true), child: const Text('New chat')),
        ],
      ),
    );
    if (accepted != true || !mounted || busy) return;
    _cubit.setBusy(true);
    try {
      await conversation.clear();
    } catch (_) {
      if (mounted) {
        _cubit.setBusy(false, status: 'Could not clear the saved chat.');
      }
    }
  }

  void _revealLatest() {
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (mounted && widget.visible && threadScroll.hasClients) {
        threadScroll.animateTo(
          threadScroll.position.maxScrollExtent,
          duration: const Duration(milliseconds: 150),
          curve: Curves.easeOut,
        );
      }
    });
  }

  @override
  void dispose() {
    _cancelRequest();
    unawaited(_cubit.close());
    widget.document.removeListener(_syncConversation);
    conversation.removeListener(_resetThread);
    threadScroll.dispose();
    draftPreview?.dispose();
    for (final c in [
      textUrl,
      imageUrl,
      textModel,
      imageModel,
      textKey,
      imageKey,
      prompt,
      ...cloudKeys.values,
    ]) {
      c.dispose();
    }
    super.dispose();
  }

  Widget field(String label, TextEditingController c, {bool secret = false}) => TextField(
    controller: c,
    enabled: !busy,
    obscureText: secret,
    decoration: InputDecoration(labelText: label),
  );

  Map<String, dynamic> scopedRole(String task, {String context = ''}) => {
    'role': 'system',
    'content': [
      studioAssistantScope,
      'Answer in the user’s language unless a language preference is supplied. For help, give the next concrete '
          'studio action with its visible button name. Say when a fact or a binding is unknown. '
          'Creative drafts require user approval. The editor may apply explicit reversible chat edits. Never claim an upload, applied edit, or hardware test happened.',
      task,
      if (context.isNotEmpty) context,
      if (agentInstructions.isNotEmpty)
        'Follow these user preferences only if consistent with the task and Studio scope: ${jsonEncode(agentInstructions)}.',
    ].join('\n'),
  };

  List<String> get _currentStudioActions => [
    if (canPlaceAgentElement(widget.document))
      'Chat executes explicit reversible screen edits and prepares creative designs for approval.',
    if (imageAvailable && canPlaceAgentElement(widget.document))
      'A chat request for a material texture generates a screen background for approval.',
    if (appleArtwork) 'Apple Image Playground can generate artwork from the brief.',
    if (imageAvailable)
      'Generate artwork with ${imageService?.label ?? 'the configured image endpoint'}.',
    if (appleArtwork || imageAvailable) 'Save PNG exports artwork. Add artwork to screen inserts an image layer on an editable native screen.',
    'Draft bug report prepares editable text. GitHub submission is reviewed and sent by the user.',
    if (!widget.advisoryOnly)
      'Create editable draft previews supported layout changes for approval.',
  ];

  @override
  Widget build(BuildContext context) {
    return BlocProvider<AiAssistantCubit>.value(
      value: _cubit,
      child: BlocBuilder<AiAssistantCubit, AiAssistantState>(
        builder: (context, _) {
          if (widget.docked) return _dockChat();
          final providerControls = <Widget>[
            DropdownButton<String>(
              value: cloud?.name ?? 'local',
              onChanged: busy ? null : (v) => _updateState(() => cloud = CloudAi.fromName(v)),
              items: [
                for (final service in CloudAi.available)
                  DropdownMenuItem(value: service.name, child: Text(service.label)),
                const DropdownMenuItem(value: 'local', child: Text('Local / advanced')),
              ],
            ),
            const SizedBox(width: 12),
            TextButton(onPressed: busy ? null : () => profile('save'), child: const Text('Save key')),
            TextButton(
              onPressed: busy ? null : () => profile('clear'),
              child: const Text('Forget keys'),
            ),
          ];
          final keyField = cloud == null || cloud!.cli != null
              ? null
              : field('${cloud!.label} API key', cloudKeys[cloud]!, secret: true);
          final content = Column(
            children: [
              if (widget.advancedSettings)
                Row(
                  children: [
                    providerControls.first,
                    if (keyField != null) Expanded(child: keyField),
                    ...providerControls.skip(1),
                  ],
                ),
              if (cloud != null && !cloud!.supportsImages && !imageAvailable && !appleArtwork)
                const Text('Add a Gemini or OpenAI key in AI settings to generate artwork.'),
              if (widget.advancedSettings && cloud == null)
                ExpansionTile(
                  initiallyExpanded: !widget.advisoryOnly,
                  title: const Text('Local / advanced endpoints'),
                  children: [
                    Row(
                      children: [
                        Expanded(
                          child: Column(
                            children: [
                              field('Text API base URL', textUrl),
                              field('Text model ID', textModel),
                              field('Text API key (optional)', textKey, secret: true),
                            ],
                          ),
                        ),
                        const SizedBox(width: 16),
                        Expanded(
                          child: Column(
                            children: [
                              field('Image API base URL', imageUrl),
                              field('Image model ID', imageModel),
                              field('Image API key (optional)', imageKey, secret: true),
                            ],
                          ),
                        ),
                      ],
                    ),
                    DropdownButton<bool>(
                      value: webUi,
                      onChanged: busy
                          ? null
                          : (v) => _updateState(() {
                              webUi = v!;
                              comfyWorkflow = null;
                              imageUrl.text = webUi
                                  ? 'http://127.0.0.1:7860'
                                  : 'http://127.0.0.1:7860/v1';
                            }),
                      items: const [
                        DropdownMenuItem(value: true, child: Text('Image: Stable Diffusion WebUI API')),
                        DropdownMenuItem(value: false, child: Text('Image: OpenAI-compatible API')),
                      ],
                    ),
                    TextButton(
                      onPressed: busy ? null : selectComfyWorkflow,
                      child: Text(
                        comfyWorkflow == null ? 'Load ComfyUI API workflow' : 'ComfyUI workflow active',
                      ),
                    ),
                  ],
                ),
              if (widget.currentScreenHelp && widget.document.screen != null)
                Text(
                  'Current screen: ${widget.document.screen!['name']} · ${_apple ? 'Apple Intelligence' : cloud?.label ?? 'Local'}',
                ),
              Wrap(
                spacing: 8,
                children: [
                  TextButton(
                    onPressed: busy ? null : configureBudget,
                    child: const Text('Budget / allowlist'),
                  ),
                  TextButton(
                    onPressed: busy ? null : designBrief,
                    child: const Text('Guided design brief'),
                  ),
                ],
              ),
              if (!widget.advisoryOnly)
                ExpansionTile(
                  title: const Text('Request privacy and context'),
                  children: [
                    CheckboxListTile(
                      value: includeDocument,
                      onChanged: busy || widget.source == null
                          ? null
                          : (v) => _updateState(() => includeDocument = v!),
                      title: const Text('Include reusable instances from current document'),
                    ),
                    const Text(
                      'Requests send prompts and catalogue context to the selected provider. Design reviews and editable proposals include reusable instances and screen metadata. Artwork requests may send original PNGs as references. API usage is billed by your provider.',
                    ),
                  ],
                ),
              Expanded(child: ListView(children: _threadContent())),
              TextField(
                controller: prompt,
                enabled: !busy,
                maxLines: 2,
                decoration: InputDecoration(
                  labelText: 'Describe your design goal or image concept',
                  suffixIcon: supportsAgentDictation
                      ? IconButton(
                          tooltip: 'Dictate request',
                          icon: const Icon(Icons.mic_outlined),
                          onPressed: busy
                              ? null
                              : () async {
                                  final dictated = await showAgentDictation(context, onDevice: _apple);
                                  if (!mounted || dictated == null) return;
                                  _acceptDictation(dictated);
                                },
                        )
                      : null,
                ),
              ),
              Text(status),
              if ((showOnlineAssistant ? onlineAssistant(cloud) : null) case final uri?)
                TextButton(
                  onPressed: () async {
                    if (!await launchUrl(uri, mode: LaunchMode.externalApplication) && mounted) {
                      _cubit.setStatus('Open ${uri.toString()} in your browser.');
                    }
                  },
                  child: Text('Open ${cloud!.label} online'),
                ),
              Wrap(
                spacing: 8,
                runSpacing: 4,
                children: [
                  FilledButton(onPressed: busy ? null : () => run(false), child: const Text('Ask Agent')),
                  TextButton(onPressed: busy ? null : _newChat, child: const Text('New chat')),
                  if (canPlaceAgentElement(widget.document))
                    TextButton(
                      onPressed: busy ? null : proposeElement,
                      child: const Text('Create UI element'),
                    ),
                  if (appleArtwork)
                    TextButton(
                      onPressed: busy ? null : generateAppleArtwork,
                      child: const Text('Apple Image Playground'),
                    ),
                  TextButton(onPressed: busy ? null : draftIssue, child: const Text('Draft bug report')),
                  if (!widget.advisoryOnly)
                    TextButton(
                      onPressed: busy || widget.source == null ? null : () => run(false, propose: true),
                      child: const Text('Create editable draft'),
                    ),
                  if (!widget.advisoryOnly)
                    TextButton(
                      onPressed: busy || widget.source == null
                          ? null
                          : () => run(false, propose: true, newScreens: true),
                      child: const Text('Design new screens'),
                    ),
                  if (!widget.advisoryOnly && widget.document.generic)
                    TextButton(
                      onPressed: busy ? null : () => run(false, propose: true, fullRefactor: true),
                      child: const Text('Refactor up to 8 screens'),
                    ),
                  if (!widget.advisoryOnly && widget.document.generic)
                    TextButton(
                      onPressed: busy ? null : refactorEntireTui,
                      child: const Text('Refactor entire TUI'),
                    ),
                  if (!widget.advisoryOnly)
                    TextButton(
                      onPressed: busy || widget.source == null ? null : () => run(false, review: true),
                      child: const Text('AI design review'),
                    ),
                  if (!widget.advisoryOnly && widget.document.generic)
                    TextButton(
                      onPressed: busy || !imageAvailable ? null : chooseArtwork,
                      child: const Text('Generate skin artwork variant'),
                    ),
                  const SizedBox(width: 8),
                  OutlinedButton(
                    onPressed: busy || !imageAvailable ? null : () => run(true),
                    child: Text(
                      imageService == null ? 'Generate artwork' : 'Generate with ${imageService!.label}',
                    ),
                  ),
                  if (busy && (active != null || _appleRequest != null))
                    TextButton(
                      onPressed: () {
                        _cancelRequest();
                        _cubit.cancelActive(status: 'Cancelled');
                        active = null;
                      },
                      child: const Text('Cancel'),
                    ),
                ],
              ),
            ],
          );
          if (widget.advisoryOnly) {
            return Dialog.fullscreen(
              child: Scaffold(
                appBar: AppBar(
                  title: const Text('AI Agent'),
                  leading: CloseButton(onPressed: () => Navigator.pop(context)),
                ),
                body: SafeArea(
                  child: Padding(padding: const EdgeInsets.all(12), child: content),
                ),
              ),
            );
          }
          return AlertDialog(
            title: const Text('AI Agent'),
            content: SizedBox(width: 800, height: 650, child: content),
            actions: [TextButton(onPressed: () => Navigator.pop(context), child: const Text('Close'))],
          );
        },
      ),
    );
  }
}
