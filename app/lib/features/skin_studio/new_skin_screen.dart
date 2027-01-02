// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A new skin from a description: plugin and request, questions, three proposals, and the picked one becomes an
// editable project.

import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:file_picker/file_picker.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../../ai_provider.dart';
import '../../core/parameter_catalogue.dart';
import '../../core/scene/scene_agent.dart';
import '../../document.dart';
import '../../scene/scene_agent_provider.dart';
import '../../studio_theme.dart';
import '../../tool_bridge.dart';
import '../../widgets/page_header.dart' show StatusChip;
import '../../widgets/studio_settings_dialog.dart';
import 'scene_project.dart';
import 'scene_view.dart';
import 'studio_parts.dart';

/// [record] is the created project; [startEmpty] asks for the blank skin path instead.
typedef NewSkinResult = ({Json? record, bool startEmpty});

enum _Step { request, questions, variants }

String _letter(int index) => String.fromCharCode(65 + index % 26);

const _ownWords = 'In their own words';

class NewSkinScreen extends ConsumerStatefulWidget {
  const NewSkinScreen({super.key, required this.projects, required this.store});

  /// The saved skins, whose plugins can be picked.
  final List<Json> projects;
  final String store;

  @override
  ConsumerState<NewSkinScreen> createState() => _NewSkinScreenState();
}

class _NewSkinScreenState extends ConsumerState<NewSkinScreen> {
  late final List<ParameterCatalogue> _catalogues = savedCatalogues(widget.projects);
  late ParameterCatalogue? _catalogue = _catalogues.firstOrNull;
  final _request = TextEditingController();
  final _more = TextEditingController();
  final _chatScroll = ScrollController();

  _Step _step = _Step.request;
  SceneDecisions? _decisions;
  List<SceneQuestion> _questions = const [];
  final _answers = <String, String>{};
  bool _showAll = false;
  bool? _ownQLinks;
  final _qlinks = <String, int>{};
  final _references = <Uint8List>[];
  final _variants = <SceneProposal>[];
  final _said = <({bool mine, String text})>[];
  int _selected = 0;

  /// The running request, if any.
  String? _busy;

  /// A picked variant is being turned into a project, which cannot be cancelled.
  bool _building = false;
  String? _error;
  VoidCallback? _retry;
  AiProvider? _provider;

  /// Raised by Cancel, so a late reply is dropped.
  int _generation = 0;
  bool? _configured;
  bool _textOnly = false;

  @override
  void initState() {
    super.initState();
    unawaited(_checkProvider());
  }

  @override
  void dispose() {
    _provider?.cancel();
    _request.dispose();
    _more.dispose();
    _chatScroll.dispose();
    super.dispose();
  }

  Future<void> _checkProvider() async {
    try {
      final provider = await sceneDesigner(ref.read(documentProvider).aiBudget);
      if (!mounted) return;
      setState(() {
        _configured = provider != null;
        _textOnly = provider?.protocol == AiProtocol.compatible;
      });
    } catch (error) {
      if (!mounted) return;
      setState(() {
        _configured = false;
        _error = '$error';
      });
    }
  }

  Future<void> _setUp() async {
    await showStudioSettings(context, initialTab: SettingsTab.assistant);
    if (mounted) await _checkProvider();
  }

  SceneBrief get _brief => SceneBrief(
    request: _request.text.trim(),
    parameters: sceneParameters(_catalogue!),
    decisions: _decisions ?? SceneDecisions.delegate,
    answers: {..._answers},
    qlinks: _ownQLinks == true ? {..._qlinks} : const {},
    references: [..._references],
  );

  /// Runs one agent request with progress, cancel and retry.
  Future<void> _ask(
    String label,
    Future<void> Function(SceneAgent agent, bool Function() live) action,
  ) async {
    if (_busy != null) return;
    final generation = ++_generation;
    bool live() => mounted && generation == _generation;
    setState(() {
      _busy = label;
      _error = null;
    });
    try {
      final provider = await sceneDesigner(ref.read(documentProvider).aiBudget);
      if (!live()) return;
      if (provider == null) {
        setState(() => _configured = false);
        return;
      }
      _provider = provider;
      final agent = await sceneAgent(provider);
      if (!live()) return;
      await action(agent, live);
    } catch (error) {
      if (live()) {
        setState(() {
          _error = '$error';
          _retry = () => _ask(label, action);
        });
      }
    } finally {
      if (live()) setState(() => _busy = null);
    }
  }

  void _cancel() {
    _generation++;
    _provider?.cancel();
    setState(() => _busy = null);
  }

  Future<void> _interview(SceneDecisions decisions) async {
    setState(() {
      _decisions = decisions;
      _questions = const [];
      _answers.removeWhere((question, _) => question != _ownWords);
    });
    await _ask('Reading your request…', (agent, live) async {
      final questions = await agent.interview(_brief);
      if (live()) setState(() => _questions = questions);
    });
  }

  Future<void> _generate({int count = 3}) async {
    final first = _variants.length;
    setState(() => _step = _Step.variants);
    await _ask('Designing variant ${_letter(first)}…', (agent, live) async {
      await for (final proposal in agent.variants(_brief, count: count, first: first)) {
        if (!live()) return;
        setState(() {
          _variants.add(proposal);
          if (_variants.length < first + count) {
            _busy = 'Designing variant ${_letter(_variants.length)}…';
          }
        });
      }
    });
  }

  /// The conversation starts at the top; once it is longer than the column, the newest words stay in view.
  void _showNewest() => WidgetsBinding.instance.addPostFrameCallback((_) {
    if (mounted && _chatScroll.hasClients) {
      _chatScroll.jumpTo(_chatScroll.position.maxScrollExtent);
    }
  });

  /// "B, with the knobs from A": the first named variant changes and borrows from the second.
  Future<void> _mix() async {
    final text = _more.text.trim();
    if (text.isEmpty || _variants.isEmpty || _busy != null) return;
    final named = <int>[
      for (final match in RegExp(r'\b[A-Z]\b').allMatches(text))
        // The article "A" at the start of a sentence is not a variant.
        if (!(match.start == 0 && RegExp(r'^A (?!with|but|and|plus|without)[a-z]').hasMatch(text)))
          if (match[0]!.codeUnitAt(0) - 65 < _variants.length) match[0]!.codeUnitAt(0) - 65,
    ];
    final base = named.firstOrNull ?? _selected;
    final other = named.where((index) => index != base).firstOrNull;
    setState(() {
      _said.add((mine: true, text: text));
      _more.clear();
    });
    _showNewest();
    await _ask('Mixing…', (agent, live) async {
      final proposal = await agent.refine(
        _brief,
        _variants[base].scene,
        other == null
            ? text
            : '$text (the current scene is variant ${_letter(base)}, the second one is '
                  'variant ${_letter(other)})',
        other: other == null ? null : _variants[other].scene,
      );
      if (!live()) return;
      setState(() {
        _variants.add(proposal);
        _selected = _variants.length - 1;
      });
    });
    if (mounted) _showNewest();
  }

  Future<void> _use(int index) async {
    if (_busy != null) return;
    final generation = ++_generation;
    setState(() {
      _selected = index;
      _busy = 'Building the skin…';
      _building = true;
      _error = null;
    });
    try {
      final project = await SceneProject.create(
        widget.store,
        _brief,
        _variants[index],
        _catalogue!,
      );
      if (mounted && generation == _generation) {
        Navigator.pop<NewSkinResult>(context, (record: project.record, startEmpty: false));
      }
    } catch (error) {
      if (mounted && generation == _generation) {
        setState(() {
          _busy = null;
          _building = false;
          _error = '$error';
          _retry = () => _use(index);
        });
      }
    }
  }

  Future<void> _importCatalogue() async {
    try {
      final file = (await FilePicker.platform.pickFiles(
        dialogTitle: 'Choose the plugin’s JSON parameter list',
        type: FileType.custom,
        allowedExtensions: ['json'],
        withData: true,
      ))?.files.single;
      if (file == null || !mounted) return;
      final bytes = file.bytes;
      if (bytes == null || bytes.length > 4 * 1024 * 1024) {
        throw const BridgeException('Choose a readable JSON catalogue up to 4 MiB.');
      }
      final catalogue = ParameterCatalogue.fromHost(
        jsonDecode(utf8.decode(bytes)),
        fallback: p.basenameWithoutExtension(file.name),
      );
      sceneParameters(catalogue);
      setState(() {
        _catalogues.add(catalogue);
        _catalogue = catalogue;
        _qlinks.clear();
        _error = null;
      });
    } catch (error) {
      if (mounted) {
        setState(() {
          _error = 'Could not import the parameter list. $error';
          _retry = null;
        });
      }
    }
  }

  Future<void> _attach() async {
    try {
      final file = (await FilePicker.platform.pickFiles(
        type: FileType.image,
        withData: true,
      ))?.files.single;
      final bytes = file?.bytes;
      if (bytes == null) return;
      if (bytes.length > 12 * 1024 * 1024) {
        throw const BridgeException('Choose a picture up to 12 MiB.');
      }
      // The agent takes PNG, no larger than a screen.
      final buffer = await ui.ImmutableBuffer.fromUint8List(bytes);
      final codec = await ui.instantiateImageCodecWithSize(
        buffer,
        getTargetSize: (width, height) {
          final scale = math.min(1.0, 1280 / math.max(width, height));
          return ui.TargetImageSize(
            width: (width * scale).round(),
            height: (height * scale).round(),
          );
        },
      );
      final image = (await codec.getNextFrame()).image;
      final data = await image.toByteData(format: ui.ImageByteFormat.png);
      image.dispose();
      codec.dispose();
      if (mounted && data != null) {
        setState(() => _references.add(data.buffer.asUint8List()));
      }
    } catch (error) {
      if (mounted) {
        setState(() {
          _error = 'Could not attach the picture. $error';
          _retry = null;
        });
      }
    }
  }

  void _startEmpty() => Navigator.pop<NewSkinResult>(context, (record: null, startEmpty: true));

  void _back() => Navigator.pop<NewSkinResult>(context, null);

  Widget _card({required String title, required List<Widget> children, bool warning = false}) {
    final tokens = context.studio;
    return Container(
      margin: const EdgeInsets.only(bottom: 10),
      padding: const EdgeInsets.all(12),
      decoration: BoxDecoration(
        color: tokens.surface3,
        borderRadius: BorderRadius.circular(tokens.radiusLg),
        border: Border.all(color: warning ? tokens.warning : tokens.borderSubtle),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Text(title, style: tokens.bodyStrong.copyWith(color: warning ? tokens.warning : null)),
          const SizedBox(height: 10),
          ...children,
        ],
      ),
    );
  }

  Widget _options(List<String> options, String? chosen, ValueChanged<String?> onChosen) {
    final phone = MediaQuery.sizeOf(context).width < 720;
    final buttons = [
      for (final option in options)
        option == chosen
            ? FilledButton(onPressed: () => onChosen(null), child: Text(option))
            : OutlinedButton(onPressed: () => onChosen(option), child: Text(option)),
    ];
    return phone
        ? Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              for (final button in buttons)
                Padding(padding: const EdgeInsets.only(bottom: 8), child: button),
            ],
          )
        : Wrap(spacing: 8, runSpacing: 8, children: buttons);
  }

  Widget _question(SceneQuestion q) => _card(
    title: q.question,
    warning: q.warning,
    children: [
      _options(q.options, _answers[q.question], (value) {
        setState(() {
          if (value == null) {
            _answers.remove(q.question);
          } else {
            _answers[q.question] = value;
          }
        });
      }),
    ],
  );

  Widget _errorCard() => _card(
    title: 'That did not work',
    warning: true,
    children: [
      SelectableText(_error!, style: context.studio.body),
      const SizedBox(height: 8),
      Wrap(
        spacing: 8,
        children: [
          if (_retry != null)
            FilledButton(onPressed: _busy == null ? _retry : null, child: const Text('Try again')),
          OutlinedButton(onPressed: _setUp, child: const Text('Assistant settings')),
        ],
      ),
    ],
  );

  List<Widget> _requestContent() {
    final tokens = context.studio;
    return [
      if (_configured == false)
        _card(
          title: 'No AI provider is set up',
          warning: true,
          children: [
            Text(
              'Designing from a description needs a cloud key (OpenAI, Gemini or Claude) or a local '
              'model endpoint. You can also start with an empty skin.',
              style: tokens.body,
            ),
            const SizedBox(height: 10),
            Wrap(
              spacing: 8,
              runSpacing: 8,
              children: [
                FilledButton(onPressed: _setUp, child: const Text('Set up the assistant')),
                OutlinedButton(onPressed: _startEmpty, child: const Text('Start empty')),
              ],
            ),
          ],
        ),
      _card(
        title: 'Which plugin is the skin for?',
        children: [
          if (_catalogues.isEmpty)
            Text(
              'The controls come from the plugin’s parameter list. Import the list to continue.',
              style: tokens.body,
            )
          else
            DropdownButton<ParameterCatalogue>(
              isExpanded: true,
              value: _catalogue,
              items: [
                for (final c in _catalogues)
                  DropdownMenuItem(
                    value: c,
                    child: Text('${c.name} · ${c.rows.length} parameters'),
                  ),
              ],
              onChanged: (value) => setState(() {
                _catalogue = value;
                _qlinks.clear();
              }),
            ),
          const SizedBox(height: 8),
          Align(
            alignment: Alignment.centerLeft,
            child: OutlinedButton.icon(
              onPressed: _importCatalogue,
              icon: const Icon(Icons.file_open_outlined, size: 16),
              label: const Text('Import parameter list…'),
            ),
          ),
        ],
      ),
    ];
  }

  List<Widget> _questionContent() {
    final warnings = _questions.where((q) => q.warning);
    final others = _questions.where((q) => !q.warning).toList();
    final shown = _showAll ? others : others.take(2).toList();
    final hidden = others.length - shown.length;
    return [
      StudioBubble(text: _request.text.trim()),
      _card(
        title: 'How do you want to work?',
        children: [
          _options(
            const ['I decide everything', 'Fill in what I don’t know'],
            switch (_decisions) {
              SceneDecisions.all => 'I decide everything',
              SceneDecisions.delegate => 'Fill in what I don’t know',
              null => null,
            },
            (value) {
              if (_busy != null || value == null) return;
              unawaited(
                _interview(
                  value == 'I decide everything' ? SceneDecisions.all : SceneDecisions.delegate,
                ),
              );
            },
          ),
        ],
      ),
      for (final q in warnings) _question(q),
      for (final q in shown) _question(q),
      if (_decisions != null)
        _card(
          title: 'Q-Links',
          children: [
            _options(
              const ['Assign them for me', 'I will assign them'],
              switch (_ownQLinks) {
                true => 'I will assign them',
                false => 'Assign them for me',
                null => null,
              },
              (value) {
                setState(() => _ownQLinks = value == null ? null : value == 'I will assign them');
              },
            ),
            if (_ownQLinks == true) ..._qlinkSlots(),
          ],
        ),
      if (hidden > 0)
        _card(
          title: '$hidden more ${hidden == 1 ? 'question' : 'questions'}',
          children: [
            Align(
              alignment: Alignment.centerRight,
              child: OutlinedButton(
                onPressed: () => setState(() => _showAll = true),
                child: const Text('Show'),
              ),
            ),
          ],
        ),
      if (_answers[_ownWords] case final words?) StudioBubble(text: words),
    ];
  }

  List<Widget> _qlinkSlots() {
    final parameters = sceneParameters(_catalogue!);
    return [
      const SizedBox(height: 10),
      for (var slot = 1; slot <= 16; slot++)
        Padding(
          padding: const EdgeInsets.only(bottom: 6),
          child: DropdownMenu<String>(
            key: ValueKey('qlink-$slot-${_qlinks.entries.where((e) => e.value == slot).length}'),
            expandedInsets: EdgeInsets.zero,
            enableFilter: true,
            requestFocusOnTap: true,
            menuHeight: 280,
            label: Text('Q-Link $slot'),
            initialSelection: _qlinks.entries.where((e) => e.value == slot).firstOrNull?.key ?? '',
            dropdownMenuEntries: [
              const DropdownMenuEntry(value: '', label: 'Agent decides'),
              for (final parameter in parameters)
                DropdownMenuEntry(value: parameter.id, label: parameter.name),
            ],
            onSelected: (id) => setState(() {
              _qlinks.removeWhere((_, value) => value == slot);
              if (id != null && id.isNotEmpty) _qlinks[id] = slot;
            }),
          ),
        ),
    ];
  }

  Widget _chat() {
    final tokens = context.studio;
    final narrow = MediaQuery.sizeOf(context).width < 900;
    final content = switch (_step) {
      _Step.request => _requestContent(),
      _Step.questions => _questionContent(),
      _Step.variants => [
        StudioBubble(text: _request.text.trim()),
        if (_variants.length >= 3)
          Padding(
            padding: const EdgeInsets.only(bottom: 12),
            child: Text('Pick one, or tell me what to mix.', style: tokens.body),
          ),
        for (final message in _said)
          message.mine ? StudioBubble(text: message.text) : Text(message.text),
        if (narrow) ..._variantCards(),
      ],
    };
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Expanded(
          child: ListView(
            controller: _chatScroll,
            padding: const EdgeInsets.all(16),
            children: [
              ...content,
              if (_busy != null)
                StudioProgress(label: _busy!, onCancel: _building ? null : _cancel),
              if (_error != null) _errorCard(),
            ],
          ),
        ),
        Padding(padding: const EdgeInsets.all(12), child: _input()),
      ],
    );
  }

  Widget _input() {
    final tokens = context.studio;
    Widget attach() => OutlinedButton.icon(
      onPressed: _textOnly ? null : _attach,
      icon: const Icon(Icons.attach_file, size: 16),
      label: Text(_references.isEmpty ? 'Attach' : '${_references.length} attached'),
    );
    final note = _textOnly
        ? Text('A local endpoint gets text only, no reference pictures.', style: tokens.caption)
        : _references.isNotEmpty
        ? Align(
            alignment: Alignment.centerLeft,
            child: TextButton(
              onPressed: () => setState(_references.clear),
              child: const Text('Remove reference pictures'),
            ),
          )
        : null;
    final Widget field = switch (_step) {
      _Step.request => StudioPromptField(
        controller: _request,
        hint: 'Describe the skin you want',
        sendLabel: 'Continue',
        trailing: [attach()],
        onSend: _configured != true || _catalogue == null
            ? null
            : () {
                if (_request.text.trim().isEmpty) return;
                setState(() => _step = _Step.questions);
              },
      ),
      _Step.questions => Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            children: [
              Expanded(child: Text('Anything you skip, I decide.', style: tokens.caption)),
              FilledButton(
                onPressed: _busy == null ? _generate : null,
                child: const Text('Make 3 variants'),
              ),
            ],
          ),
          const SizedBox(height: 8),
          StudioPromptField(
            controller: _more,
            hint: 'Or say it in your own words',
            sendLabel: 'Add',
            trailing: [attach()],
            onSend: () {
              final text = _more.text.trim();
              if (text.isEmpty) return;
              setState(() {
                _answers[_ownWords] = [?_answers[_ownWords], text].join('\n');
                _more.clear();
                _showNewest();
              });
            },
          ),
        ],
      ),
      _Step.variants => StudioPromptField(
        controller: _more,
        hint: 'B, with the knobs from A',
        onSend: _busy == null && _variants.isNotEmpty ? _mix : null,
      ),
    };
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (note != null && _step != _Step.variants) ...[note, const SizedBox(height: 6)],
        field,
      ],
    );
  }

  List<Widget> _variantCards() {
    final tokens = context.studio;
    return [
      for (final (index, proposal) in _variants.indexed)
        Padding(
          padding: const EdgeInsets.only(bottom: 12),
          child: Material(
            color: tokens.surface3,
            shape: RoundedRectangleBorder(
              borderRadius: BorderRadius.circular(tokens.radiusLg),
              side: BorderSide(color: index == _selected ? tokens.accent : tokens.borderSubtle),
            ),
            clipBehavior: Clip.antiAlias,
            child: InkWell(
              onTap: () => setState(() => _selected = index),
              child: Padding(
                padding: const EdgeInsets.all(12),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    ClipRRect(
                      borderRadius: BorderRadius.circular(tokens.radiusSm),
                      child: SceneView(key: ObjectKey(proposal), scene: proposal.scene),
                    ),
                    const SizedBox(height: 10),
                    Row(
                      children: [
                        Expanded(
                          child: Text(
                            '${_letter(index)} · ${proposal.scene.source['name']}',
                            style: tokens.bodyStrong,
                          ),
                        ),
                        index == _selected
                            ? FilledButton(
                                onPressed: _busy == null ? () => _use(index) : null,
                                child: const Text('Use this'),
                              )
                            : OutlinedButton(
                                onPressed: _busy == null ? () => _use(index) : null,
                                child: const Text('Use this'),
                              ),
                      ],
                    ),
                    if (proposal.note.isNotEmpty) ...[
                      const SizedBox(height: 6),
                      Text(proposal.note, style: tokens.caption),
                    ],
                    if (proposal.findings.isNotEmpty) ...[
                      const SizedBox(height: 6),
                      Text(
                        proposal.findings.join('\n'),
                        style: tokens.caption.copyWith(color: tokens.warning),
                      ),
                    ],
                  ],
                ),
              ),
            ),
          ),
        ),
    ];
  }

  Widget _results() {
    final tokens = context.studio;
    if (_variants.isEmpty) {
      return Center(
        child: Padding(
          padding: const EdgeInsets.all(32),
          child: Text(
            'Your variants appear here. Nothing changes in a skin until you pick one.',
            textAlign: TextAlign.center,
            style: tokens.body.copyWith(color: tokens.textSecondary),
          ),
        ),
      );
    }
    // Two cards side by side where they still show the controls, so the variants can be compared.
    return LayoutBuilder(
      builder: (context, constraints) {
        final width = constraints.maxWidth - 40;
        final cardWidth = width >= 700 ? (width - 12) / 2 : width;
        return ListView(
          padding: const EdgeInsets.all(20),
          children: [
            Wrap(
              spacing: 12,
              children: [
                for (final card in _variantCards()) SizedBox(width: cardWidth, child: card),
              ],
            ),
          ],
        );
      },
    );
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final width = MediaQuery.sizeOf(context).width;
    final narrow = width < 900;
    final phone = width < 720;
    final step = switch (_step) {
      _Step.request || _Step.questions => 'Questions',
      _Step.variants => 'Variants',
    };
    return Scaffold(
      backgroundColor: tokens.surface1,
      body: SafeArea(
        child: Column(
          children: [
            StudioTopBar(
              title: 'New skin',
              onBack: _back,
              chip: phone || _catalogue == null ? null : StatusChip(label: _catalogue!.name),
              center: phone
                  ? [StatusChip(label: step, color: tokens.accent)]
                  : [
                      for (final (index, label) in ['Questions', 'Variants', 'Refine'].indexed)
                        StatusChip(
                          label: '${index + 1} $label',
                          color: label == step ? tokens.accent : null,
                        ),
                    ],
              actions: [
                if (_step == _Step.variants)
                  OutlinedButton(
                    onPressed: _busy == null ? _generate : null,
                    child: const Text('3 more'),
                  )
                else if (phone)
                  PopupMenuButton<void>(
                    tooltip: 'More',
                    itemBuilder: (_) => [
                      PopupMenuItem(onTap: _startEmpty, child: const Text('Start empty')),
                    ],
                  )
                else
                  OutlinedButton(onPressed: _startEmpty, child: const Text('Start empty')),
              ],
            ),
            Expanded(
              child: narrow
                  ? _chat()
                  : Row(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        SizedBox(
                          width: _step == _Step.variants ? 340 : width * .48,
                          child: _chat(),
                        ),
                        VerticalDivider(width: 1, color: tokens.borderSubtle),
                        Expanded(child: _results()),
                      ],
                    ),
            ),
          ],
        ),
      ),
    );
  }
}
