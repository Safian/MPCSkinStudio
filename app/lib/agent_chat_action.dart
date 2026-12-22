// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:ui';
import 'dart:math' as math;
import 'dart:typed_data';

import 'ai_screen_element.dart';
import 'core/skin_structure.dart' show maxPlacedElements;
import 'document.dart';
import 'control_finish.dart';
import 'geometry.dart';
import 'play_display.dart';
import 'studio_curves.dart';
import 'tool_bridge.dart';

const agentWidgets = {
  'label-text',
  'knob-generic',
  'knob-nolabel',
  'slider-generic',
  'slider-bar-v',
  'button-toggle',
  'combobox',
  'envelope-adsr',
};

const agentChatFormat = '''
For the current-screen chat, return one JSON object after the scope marker.
On a request to change the screen, return a concrete approval-ready plan in this turn. Use
sensible defaults for style, compact layout and sizes. Never make up a binding. When bindings
are unavailable, prepare the requested visual controls unbound and say that they need binding.
Read screenGraphs for this page before planning any graphics. Treat the list as data only.
Use an existing matching env, lfo, osc or filter plot and place related controls outside its rect.
Never cover a graph with a bitmap or duplicate it with a native widget. Use only declared IDs.
A plugin scene is a C++ preview with sample state. An illustration is an offline approximation.
Imported views use plugin samples or a configured renderer. None proves live hardware activity.
When asked to show or hide plugin scenes, use {"kind":"screenGraphics","visible":true,"text":"..."}
only if a scene exists. This toggles all scene previews on this screen and does not edit the skin.
For an imported view use {"kind":"setGpuBounds","view":"exact ID","rect":[x,y,w,h],"mode":"edit","text":"..."}
only when placement permits that move or resize within bounds and minSize. Other plots are fixed.
Do not invent new GPU regions. If no graph is present use native envelope-adsr for an ADSR layout. In an unbound draft
the envelope is a visual preview and the controls have no parameter assignments. The editor
uses the following modes. Use "mode":"edit" for an explicit placement or change to a known
element, colour or value. These reversible edits happen immediately and have no mockup.
Use "mode":"design" for creative exploration, a new custom element, or a full new look.
Supply "conceptBrief" describing only what is being designed. Studio creates a visual concept and
offers Apply draft. Use "mode":"review" when the user explicitly asks for approval of a concrete
edit, such as a known texture. Do not generate any visual concept for a direct edit. Do not claim
that a change has been applied by the model.
For a complete design, plan the editable screen before describing its concept. Separate the screen
into (1) a raster backdrop with materials and light, (2) optional decorative PNG layers with no
interactive content, and (3) individual native labels, buttons, knobs and graphs with their own
bounds. Position controls within the current screen without covering each other. Group by function, never by screen.
Use identical dimensions, caption/value options, rendering, materials and scale settings for
matching dials such as ADSR stages. Studio shares their design within a draft while preserving
individual labels and bindings. Each dial is a self-contained unit. Use one element per dial, e.g.
{"widget":"knob-generic","label":"Attack","showName":true,"showValue":true,"rect":[80,350,160,220]}.
The rect includes its optional caption above and parameter value below. Choose these independently
from the user request and reference. Omit redundant captions when the context identifies a dial.
Use both for ADSR stages by default. For intentionally bare dials use knob-nolabel with both false.
Never add duplicate text elements for these parts. Leave the ADSR graph and four stage units separate.
Only use the same short "group" on consecutive elements for a reusable parent module. It can contain
nested dial components. Keep the backdrop outside every module. Use the concept for visual direction;
never flatten its controls or text into the installed background.
Start new creative designs with a full visual concept. For existing Studio controlFinish requests use the actual material samples directly. For implementation choose the
cheapest suitable rendering method for each part. Check remainingImageRequests. Reserve
one for the concept unless it already exists, then prioritize the background over optional textures. Use backgroundArtwork for organic surfaces
such as walnut, patina or leather. Keep that image clean. For each knob and button set
"render":"native" for plain SDK controls or "render":"local" for precise procedural metal,
gradients, shadows, scale ticks and switch states. Set "body":"FF323338", "accent":"FFFFB347"
and integer "ticks":21 (3..41) to match the concept. Only for exceptional knob surfaces use
"render":"hybrid" and "faceBrief" describing the cap material. Identical faceBrief values reuse
one image. Limit the design to two distinct generated dial textures. Never generate a separate
image per value or duplicate material. Studio builds all states locally. Set "accent"
on the envelope or knobs to the reference indicator colour in ARGB hex. The editor makes
dial faces, scales, shadows, pointers and a recessed frame within the envelope bounds.
Keep the whole layout away
from existing controls. Use the proportions and positions of the supplied visual reference.
Formats:
{"kind":"say","text":"short answer"} for an explanation only, or an unsupported operation.
{"kind":"choice","text":"one essential question","options":["short option","short option"]} for a real choice.
{"kind":"colour","text":"what needs a colour","initial":"FF3A5678"} when the user asks to select a colour or a colour decision is essential.
{"kind":"widget","text":"what needs a UI element"} when the user needs to select the element type.
{"kind":"add","text":"what will be added","elements":[{"widget":"label-text","label":"Attack","rect":[24,20,150,40],"colour":"FFF1EDE5"}]}.
Use the allowed widget IDs and up to twelve elements. Omit rect for automatic placement.
For a single-binding control, optional parameter must be a known ID from context.
For envelope-adsr, use bindings with Attack, Decay, Sustain and Release only when all four IDs
are known, for example "bindings":{"Attack":12,"Decay":13,"Sustain":14,"Release":15}.
Example numbers are illustrative. If any stage is unknown, omit bindings and prepare the envelope unbound.
{"kind":"designReference","text":"describe the concept","brief":"an original photorealistic sampler skin concept"}
only when the user explicitly asks to see a mockup or visual reference without building it yet. The editor will keep the
result in this conversation as a reference image for future artwork, not as the editable skin.
{"kind":"background","text":"set a solid screen background","colour":"FF3A5678"}.
For a material across a whole existing project or multiple remaining screens, use
{"kind":"projectBackground","text":"...","brief":"material only"} to generate ONE shared texture.
To extend the current background across the project when canReuseBackground is true, use
{"kind":"projectBackground","text":"...","reuse":true} without a brief or image request.
This operation requires approval, changes only the emptyBackgrounds screens with no existing image,
and preserves all controls and bindings. Never use it for a single screen.
For a project-wide redesign of EXISTING Studio dials, buttons and frames, including a wood or material theme,
always prefer this action over designReference, backgroundArtwork or add:
{"kind":"controlFinish","text":"describe your material choices","dial":"RRGGBB","edge":"RRGGBB","accent":"RRGGBB","button":"RRGGBB","panel":"RRGGBB","ink":"RRGGBB","cut":"turned","flutes":48}
Design all six colours yourself as opaque hex. Choose turned, satin or brushed and 16–72 flutes around each cap.
Choose dark button and panel faces, a contrasting metal rim/outline (edge), bright active arcs and LEDs
(accent), readable light text and pointer (ink). Existing backgrounds, control layout and bindings stay intact.
The editor renders the actual assets for approval. Never supply filenames.
{"kind":"backgroundArtwork","text":"describe the background draft","brief":"dark walnut grain, low contrast"}
when asked for a generated background, a texture, or a material finish such as wood, stone or brushed metal.
Choose backgroundArtwork before asking about style details when a material is already specified. The
editor will request a single image and show it for approval. For a full visual design include an
elements array for editable native controls, using the same format as "add". Add an optional
artworks array for up to two independently positioned raster details using {"brief":"...","rect":[x,y,w,h]}.
Keep the combined count of controls and artworks at most twelve. When the request is a full screen
design, provide the entire draft in this response without making the user add each asset manually.
Keep the raster
brief to original realistic materials, lighting and panel surfaces. Never bake labels, controls or
a copy of a manufacturer's interface into artwork. Keep contrast and touch targets usable.
{"kind":"layerArtwork","text":"describe the generated panel or ornament","brief":"isolated brushed-metal trim","rect":[24,24,280,140]}
for an artwork element distinct from the full-screen background. Omit rect for automatic placement.
{"kind":"labelText","text":"describe the change","value":"new text"} or
{"kind":"labelColour","text":"describe the change","colour":"FF3A5678"} for a selected fixed text element.
{"kind":"move","text":"describe the change","rect":[24,24,128,60]} for one explicitly identified layer.
Include target as the exact layer ID from context when the user names a layer. Omit target only to edit the single selected layer.
Ask a question only if needed to execute the next action. Picker answers are user decisions;
use them in the pending request instead of asking the same question again.
''';

List<Json> agentGraphs(StudioDocument doc) {
  final page = doc.projection;
  if (page == null) return [];
  if (doc.generic) {
    return [
      for (final view in doc.gpuViews)
        if (view['screen'] == page['name'])
          {
            'source': 'imported',
            'id': view['id'],
            'rect': view['rect'],
            'parameters': view['parameters'],
            'placement': view['placement'],
          },
    ];
  }
  final scenes = (page['fixtureRegions'] as List? ?? const []).whereType<Json>();
  if (scenes.isNotEmpty) {
    return [
      for (final scene in scenes)
        {
          'source': 'scene',
          'kind': scene['kind'],
          'rect': scene['rect'],
          'visible': doc.showFixtures || doc.livePreview,
        },
    ];
  }
  if (hasPlayDisplay(page)) {
    final compact = page['graph']['compact'] == true;
    return [
      for (final graph in playGraphRects(compact).entries)
        {'source': 'illustration', 'kind': graph.key, 'rect': integerRect(graph.value)},
    ];
  }
  final curve = studioCurveRegion(page, doc.preview);
  if (curve == null) return [];
  return [
    {'source': 'illustration', 'kind': curve.marker, 'rect': integerRect(curve.frame)},
  ];
}

bool isAgentBuildConfirmation(String input) {
  final normalized = input
      .trim()
      .toLowerCase()
      .replaceFirst(RegExp(r'[.!?]+$'), '')
      .trimRight()
      .replaceAll(RegExp(r'\s+'), ' ');
  return const {
    'csináld meg',
    'csinald meg',
    'építsd meg',
    'epitsd meg',
    'alkalmazd',
    'mehet',
    'do it',
    'build it',
    'apply it',
    'go ahead',
  }.contains(normalized);
}

Map<int, String> agentParameters(StudioDocument doc) => {
  for (final entry in doc.preview.settings.entries) entry.key: entry.value.name,
  for (final item in doc.binding.reference ? doc.parameters : doc.binding.rows)
    if (item['index'] is int && item['name'] is String)
      item['index'] as int: item['name'] as String,
};

String? agentColour(Object? value) {
  if (value is! String) return null;
  final hex = value.trim().replaceFirst('#', '').toUpperCase();
  if (RegExp(r'^[0-9A-F]{8}$').hasMatch(hex)) return hex;
  if (RegExp(r'^[0-9A-F]{6}$').hasMatch(hex)) return 'FF$hex';
  return null;
}

enum AgentDecisionType { choice, colour, widget }

enum AgentActionMode { edit, design, review }

class AgentDecision {
  const AgentDecision(this.type, this.options, this.initial);
  final AgentDecisionType type;
  final List<String> options;
  final String? initial;
}

typedef AgentArtworkLayer = ({String brief, Rect rect});

class AgentChatAction {
  const AgentChatAction(
    this.text, {
    this.decision,
    this.plan,
    this.backgroundBrief,
    this.artworkRect,
    this.artworkLayers = const [],
    this.referenceOnly = false,
    this.mode = AgentActionMode.review,
    this.conceptBrief,
    this.visibleGraphics,
    this.useReference = false,
    this.projectBackground = false,
    this.finish,
  });
  final ControlFinish? finish;
  final String text;
  final AgentDecision? decision;
  final AgentEditPlan? plan;
  final String? backgroundBrief;
  final Rect? artworkRect;
  final List<AgentArtworkLayer> artworkLayers;
  final bool referenceOnly, useReference, projectBackground;
  final AgentActionMode mode;
  final String? conceptBrief;
  final bool? visibleGraphics;

  factory AgentChatAction.parse(
    StudioDocument doc,
    String body, {
    void Function(Object?)? onSummary,
  }) {
    final trimmed = body.trim();
    final block =
        RegExp(
          r'^\x60\x60\x60(?:json)?\s*([\s\S]*?)\s*\x60\x60\x60$',
          caseSensitive: false,
        ).firstMatch(trimmed)?.group(1) ??
        trimmed;
    if (!block.startsWith('{')) {
      throw const BridgeException(
        'The Agent did not return a usable action. Try the request again.',
      );
    }
    final raw = jsonDecode(block);
    if (raw is! Json) throw const BridgeException('The Agent did not return a valid response.');
    final text = _text(raw['text'], 600);
    if (text == null) throw const BridgeException('The Agent returned an empty response.');
    onSummary?.call(raw['projectSummary']);
    final kind = raw['kind'];
    if (kind == 'controlFinish') {
      final cut = raw['cut'], flutes = raw['flutes'];
      final colours = <String, int>{};
      for (final role in const ['dial', 'edge', 'accent', 'button', 'panel', 'ink']) {
        final hex = agentColour(raw[role]);
        if (hex == null || !hex.startsWith('FF')) {
          throw const FormatException('Expected an opaque colour.');
        }
        colours[role] = int.parse(hex, radix: 16);
      }
      if (cut is! String ||
          !const {'turned', 'satin', 'brushed'}.contains(cut) ||
          flutes is! int ||
          flutes < 16 ||
          flutes > 72) {
        throw const FormatException('Invalid machining.');
      }
      if (!canPlaceAgentElement(doc)) {
        throw const BridgeException('Open an editable Studio screen.');
      }
      return AgentChatAction(text, finish: ControlFinish(colours, cut, flutes));
    }
    if (kind == 'projectBackground') {
      final page = doc.projection;
      if (page == null ||
          !canPlaceAgentElement(doc) ||
          (page['emptyBackgrounds'] as int? ?? 0) < 1) {
        throw const BridgeException('No editable screens without a background image.');
      }
      if (raw['reuse'] == true) {
        if (!canReuseBackground(page)) {
          throw const BridgeException('Select a screen with one PNG background.');
        }
        return AgentChatAction(text, plan: AgentEditPlan.fillBackgrounds(doc, page, text, null));
      }
      final brief = _text(raw['brief'], 900);
      if (brief == null) throw const BridgeException('Provide a project texture description.');
      return AgentChatAction(text, backgroundBrief: brief, projectBackground: true);
    }
    if (kind == 'setGpuBounds') {
      return AgentChatAction(
        text,
        plan: AgentEditPlan.prepare(doc, text, raw),
        mode: raw['mode'] == 'edit' ? AgentActionMode.edit : AgentActionMode.review,
      );
    }
    if (kind == 'screenGraphics') {
      final visible = raw['visible'];
      if (doc.livePreview ||
          visible is! bool ||
          !agentGraphs(doc).any((graph) => graph['source'] == 'scene')) {
        throw const BridgeException('Screen graphics are unavailable on this page.');
      }
      return AgentChatAction(text, visibleGraphics: visible);
    }
    final mode = switch (raw['mode']) {
      'edit' => AgentActionMode.edit,
      'design' => AgentActionMode.design,
      _ => AgentActionMode.review,
    };
    final concept = mode == AgentActionMode.design ? _text(raw['conceptBrief'], 900) ?? text : null;
    final useReference = raw['useReference'] == true;

    if (const {'backgroundArtwork', 'layerArtwork', 'designReference'}.contains(kind)) {
      final brief = _text(raw['brief'], 900);
      if (brief == null) throw const BridgeException('The Agent did not provide an artwork brief.');
      if (doc.projection == null || !canPlaceAgentElement(doc)) {
        throw const BridgeException('Open an editable native screen to add artwork.');
      }
      if (kind == 'designReference') {
        return AgentChatAction(text, backgroundBrief: brief, referenceOnly: true);
      }
      final board = nodeRect(doc.projection!).size;
      if (kind == 'layerArtwork') {
        final size = Size(
          board.width.clamp(1.0, 320.0).toDouble(),
          board.height.clamp(1.0, 140.0).toDouble(),
        );
        final rect = raw['rect'] == null
            ? (doc.suggestedPlacement(size) ?? Offset.zero) & size
            : _rect(raw['rect'], board);
        if (agentGraphs(doc).any((graph) => nodeRect(graph).overlaps(rect))) {
          throw const BridgeException('The artwork would cover a plugin graph.');
        }
        return AgentChatAction(
          text,
          backgroundBrief: brief,
          artworkRect: rect,
          mode: mode,
          conceptBrief: concept,
          useReference: useReference,
        );
      }
      final controls = raw['elements'] == null
          ? null
          : AgentEditPlan.prepare(doc, text, {...raw, 'kind': 'add'});
      final extras = raw['artworks'] ?? const [];
      if (extras is! List ||
          extras.length > 2 ||
          extras.length + (controls?.parts.length ?? 0) > maxPlacedElements) {
        throw const BridgeException(
          'The screen draft contains too many artwork layers or controls.',
        );
      }
      final layers = <AgentArtworkLayer>[];
      for (final extra in extras) {
        if (extra is! Json) {
          throw const BridgeException('The Agent returned an invalid artwork layer.');
        }
        final brief = _text(extra['brief'], 900);
        if (brief == null) {
          throw const BridgeException('The Agent did not provide an artwork brief.');
        }
        layers.add((brief: brief, rect: _rect(extra['rect'], board)));
      }
      return AgentChatAction(
        text,
        backgroundBrief: brief,
        plan: controls,
        artworkLayers: layers,
        mode: mode,
        conceptBrief: concept,
        useReference: useReference,
      );
    }
    if (kind == 'say') return AgentChatAction(text);
    if (kind == 'choice') {
      final values = raw['options'];
      final options = values is List
          ? values.map((value) => _text(value, 80)).nonNulls.toSet().toList()
          : <String>[];
      if (options.length < 2 || options.length > 5) {
        throw const BridgeException('The Agent returned invalid choices.');
      }
      return AgentChatAction(
        text,
        decision: AgentDecision(AgentDecisionType.choice, options, null),
      );
    }
    if (kind == 'colour' || kind == 'widget') {
      return AgentChatAction(
        text,
        decision: AgentDecision(
          kind == 'colour' ? AgentDecisionType.colour : AgentDecisionType.widget,
          const [],
          agentColour(raw['initial']),
        ),
      );
    }
    return AgentChatAction(
      text,
      plan: AgentEditPlan.prepare(doc, text, raw),
      mode: mode,
      conceptBrief: concept,
    );
  }
}

String? _text(Object? value, int limit) {
  if (value is! String) return null;
  final text = value.trim();
  return text.isEmpty || text.length > limit ? null : text;
}

Rect _rect(Object? raw, Size board) {
  if (raw is! List ||
      raw.length != 4 ||
      raw.any((value) => value is! num || !value.isFinite || value < 0 || value > 4096)) {
    throw const BridgeException('The proposed position is invalid.');
  }
  final parts = raw.cast<num>().map((v) => v.roundToDouble()).toList();
  final rect = Rect.fromLTWH(parts[0], parts[1], parts[2], parts[3]);
  if (rect.isEmpty || rect.right > board.width || rect.bottom > board.height) {
    throw const BridgeException('The proposed element does not fit on the screen.');
  }
  return rect;
}

bool canReuseBackground(Json? page) {
  final bg = page?['background'];
  final image = bg?['unfocussed']?['image'];
  return image is String &&
      image == bg?['focussed']?['image'] &&
      RegExp(r'^[a-zA-Z0-9 _.-]+\.png$', caseSensitive: false).hasMatch(image);
}

class AgentEditPlan {
  const AgentEditPlan._(
    this.projection,
    this.summary,
    this.details,
    this._apply, {
    this.backgroundPreview,
    this.artworkPreviews = const [],
    this.parts = const [],
    this.overlaps = false,
    this.projectWide = false,
  });
  final Json projection;
  final String summary;
  final List<String> details;
  final Uint8List? backgroundPreview;
  final List<Uint8List> artworkPreviews;
  final List<Json> parts;
  final bool overlaps, projectWide;
  final Future<void> Function() _apply;

  Future<void> apply(StudioDocument doc) {
    if (doc.busy || doc.livePreview || !identical(doc.projection, projection)) {
      throw const BridgeException('The screen changed. Ask the Agent to prepare a new draft.');
    }
    return _apply();
  }

  static Future<AgentEditPlan> smoothDials(StudioDocument doc, bool Function() cancelled) async {
    final page = doc.projection!;
    final finish = ControlFinish(const {}, '', 0);
    await finish.prepare(doc.source!, cancelled, smoothOnly: true);
    return AgentEditPlan._(
      page,
      'Smooth dial edges',
      ['Smooth the shared dial rims and pointer edges across the project. One Undo.'],
      () => doc.applyControlFinish(finish.images, const {}),
      artworkPreviews: finish.previews.values.toList(),
      projectWide: true,
    );
  }

  static Future<AgentEditPlan> finishControls(
    StudioDocument doc,
    Json page,
    AgentChatAction action,
    bool Function() cancelled,
  ) async {
    final finish = action.finish!;
    await finish.prepare(doc.source!, cancelled);
    return AgentEditPlan._(
      page,
      action.text,
      ['Project-wide · ${finish.images.length} shared images and matching frame colours. One Undo.'],
      () => doc.applyControlFinish(finish.images, finish.roles),
      artworkPreviews: finish.previews.values.toList(),
      projectWide: true,
    );
  }

  factory AgentEditPlan.fillBackgrounds(
    StudioDocument doc,
    Json page,
    String summary,
    Uint8List? png,
  ) {
    final count = page['emptyBackgrounds'] as int;
    return AgentEditPlan._(
      page,
      summary,
      ['${png == null ? "Reuse this background" : "Use this texture"} on $count screens without an image. Existing images stay unchanged.'],
      () => doc.fillEmptyBackgrounds(count, png),
      backgroundPreview: png,
      projectWide: true,
    );
  }

  factory AgentEditPlan.styledControls(
    StudioDocument doc,
    AgentEditPlan original,
    List<Json> parts,
  ) => AgentEditPlan._(
    original.projection,
    original.summary,
    original.details,
    () => doc.placeElements(parts),
    parts: parts,
    overlaps: positionAgentDesign(doc, parts),
  );

  factory AgentEditPlan.backgroundArtwork(
    StudioDocument doc,
    Json page,
    String summary,
    Uint8List png, {
    AgentEditPlan? controls,
    List<Json>? styledParts,
    Rect? layer,
    List<({Rect rect, Uint8List png})> artwork = const [],
  }) {
    if (!identical(doc.projection, page) || !canPlaceAgentElement(doc)) {
      throw const BridgeException('The screen changed. Generate the artwork again.');
    }
    if (layer != null) {
      return AgentEditPlan._(
        page,
        summary,
        const [],
        () => doc.placeElements([
          {'sdk': 'image', 'name': 'Artwork', 'rect': integerRect(layer), 'bytes': png},
        ]),
        backgroundPreview: png,
      );
    }
    final parts = <Json>[
      for (final entry in artwork)
        {'sdk': 'image', 'name': 'Artwork', 'rect': integerRect(entry.rect), 'bytes': entry.png},
      ...?(styledParts ?? controls?.parts),
    ];
    final overlaps = styledParts != null && positionAgentDesign(doc, parts);
    return AgentEditPlan._(
      page,
      summary,
      controls?.details ?? const [],
      parts.isEmpty
          ? () => doc.setScreenBackground(imageBytes: png)
          : () => doc.placeElements(parts, background: png),
      overlaps: overlaps,
      backgroundPreview: png,
      artworkPreviews: [for (final entry in artwork) entry.png],
    );
  }

  factory AgentEditPlan.prepare(StudioDocument doc, String summary, Json raw) {
    final page = doc.projection;
    if (page != null && !doc.livePreview && raw['kind'] == 'setGpuBounds') {
      final view = doc.gpuViews
          .where((item) => item['id'] == raw['view'] && item['screen'] == page['name'])
          .firstOrNull;
      final revision = doc.inspection?['revision'];
      if (view == null || view['placement'] is! Json || revision is! String) {
        throw const BridgeException('This plugin graph is fixed or unavailable.');
      }
      final rect = _rect(raw['rect'], nodeRect(page).size);
      final original = nodeRect(view);
      final placement = view['placement'] as Json;
      final bounds = nodeRect({'rect': placement['bounds']});
      final minimum = (placement['minSize'] as List).cast<num>();
      if (rect == original ||
          bounds.expandToInclude(rect) != bounds ||
          rect.width < minimum[0] ||
          rect.height < minimum[1] ||
          (rect.topLeft != original.topLeft && placement['move'] != true) ||
          (rect.size != original.size && placement['resize'] != true)) {
        throw const BridgeException('The requested graph placement is unavailable.');
      }
      return AgentEditPlan._(page, summary, [
        '${view['id']} · ${integerRect(rect)}',
      ], () => doc.editGpuPlacement(view, integerRect(rect), revision));
    }
    if (page == null || page['editablePage'] != true || doc.livePreview) {
      throw const BridgeException('Open an editable screen first.');
    }
    final boardRect = nodeRect(page);
    final board = boardRect.size;
    final kind = raw['kind'];
    if (kind == 'add') {
      if (!canPlaceAgentElement(doc)) {
        throw const BridgeException('Adding native controls requires an editable native project.');
      }
      final elements = raw['elements'];
      if (elements is! List || elements.isEmpty || elements.length > maxPlacedElements) {
        throw const BridgeException('A draft must contain one to twelve supported elements.');
      }
      final parameters = agentParameters(doc);
      final reserved = agentGraphs(doc).map((graph) => nodeRect(graph)).toList();
      final occupied = <Rect>[
        ...reserved,
        for (final node in doc.nodes)
          if (node['preview'] != 'group' || node['definitionBackground'] != null)
            nodeRect(node, local: false).shift(-boardRect.topLeft),
      ];
      final parts = <Json>[];
      final details = <String>[];
      final groups = <String>{};
      String? previousGroup;
      for (final input in elements) {
        if (input is! Json || !agentWidgets.contains(input['widget'])) {
          throw const BridgeException('The draft contains an unsupported UI element.');
        }
        final sdk = input['widget'] as String;
        final item = doc.kitItem('sdk:$sdk');
        if (item == null) {
          throw const BridgeException('The UI element is unavailable in this project.');
        }
        final caption = _text(input['label'], 120);
        final label = caption ?? item['title'] as String;
        final dial = sdk == 'knob-generic' || sdk == 'knob-nolabel';
        final stage = const {
          'attack',
          'decay',
          'sustain',
          'release',
        }.contains(caption?.toLowerCase());
        final showName =
            caption != null && (input['showName'] ?? (stage || sdk == 'knob-generic')) == true;
        final showValue = (input['showValue'] ?? (stage || sdk == 'knob-generic')) == true;
        final size = (item['size'] as List).cast<num>();
        final footprint = Size(size[0].toDouble(), size[1].toDouble());
        final Rect rect;
        if (input['rect'] != null) {
          rect = _rect(input['rect'], board);
        } else {
          if (footprint.width > board.width || footprint.height > board.height) {
            throw const BridgeException('The proposed element does not fit on the screen.');
          }
          final origin =
              freePlacement(board, footprint, occupied) ??
              staggeredPlacement(board, footprint, occupied);
          rect = _rect([origin.dx, origin.dy, footprint.width, footprint.height], board);
        }
        if (reserved.any(rect.overlaps)) {
          throw const BridgeException(
            'The control would cover a plugin graph. Choose a free area.',
          );
        }
        occupied.add(rect);
        final id = input['parameter'];
        final group = _text(input['group'], 80);
        if (group != null && group != previousGroup && !groups.add(group)) {
          throw const BridgeException('Keep the elements of each component together in the draft.');
        }
        previousGroup = group;
        final aliases = (item['aliases'] as List? ?? const []).cast<String>();
        final stageBindings = input['bindings'];
        if (id != null && (id is! int || !parameters.containsKey(id) || aliases.length != 1) ||
            stageBindings != null &&
                (id != null ||
                    sdk != 'envelope-adsr' ||
                    stageBindings is! Json ||
                    stageBindings.length != aliases.length ||
                    aliases.any(
                      (alias) =>
                          stageBindings[alias] is! int ||
                          !parameters.containsKey(stageBindings[alias]),
                    ))) {
          throw const BridgeException('The draft contains an unsupported parameter binding.');
        }
        parts.add({
          'sdk': dial ? 'knob-nolabel' : sdk,
          'name': label,
          'rect': integerRect(rect),
          if (dial) 'agentDial': true,
          if (dial && showName) 'dialCaption': caption,
          if (dial && showValue) 'dialValue': true,
          if (group != null) 'group': group,
          if (agentColour(input['accent']) case final accent?) 'accent': accent,
          if (agentColour(input['body']) case final body?) 'body': body,
          if (const {'local', 'hybrid', 'native'}.contains(input['render']))
            'render': input['render'],
          if (input['ticks'] is int) 'ticks': (input['ticks'] as int).clamp(3, 41),
          if (_text(input['faceBrief'], 320) case final brief?) 'faceBrief': brief,
          if (sdk == 'label-text') ...{
            'text': label,
            'height': 24,
            'colour': agentColour(input['colour']) ?? 'FFF1EDE5',
            'unbound': true,
          } else if (stageBindings != null)
            'bindings': stageBindings
          else if (id != null)
            'parameter': id
          else
            'unbound': true,
        });
        details.add(
          sdk == 'label-text'
              ? label
              : stageBindings is Json
              ? '$label · ${aliases.map((alias) => '$alias: ${parameters[stageBindings[alias]]}').join(', ')}'
              : '$label · ${id == null ? 'Unbound' : parameters[id]}',
        );
      }
      // A blanket group from a model must not swallow a complete screen.
      if (parts.length > 1 &&
          parts.first['group'] != null &&
          parts.every((part) => part['group'] == parts.first['group']) &&
          parts.any((part) => part['sdk'] == 'envelope-adsr') &&
          parts.any((part) => part['sdk'] == 'knob-nolabel')) {
        for (final part in parts) {
          part.remove('group');
        }
      }
      return AgentEditPlan._(page, summary, details, () => doc.placeElements(parts), parts: parts);
    }
    final colour = agentColour(raw['colour']);
    if (kind == 'background' && colour != null) {
      return AgentEditPlan._(page, summary, [
        'Screen background · #$colour',
      ], () => doc.setScreenBackground(colour: colour));
    }
    if (const {'move', 'labelText', 'labelColour'}.contains(kind)) {
      final target = raw['target'];
      final node = target is String
          ? doc.nodes.where((entry) => entry['id'] == target).firstOrNull
          : doc.selectedIds.length == 1
          ? doc.selected
          : null;
      if (node == null || !doc.canChangeLayer(node)) {
        throw const BridgeException('Select one editable layer to apply this change.');
      }
      final name = node['name']?.toString() ?? 'Layer';
      if (kind == 'move') {
        final rect = _rect(raw['rect'], board);
        if (agentGraphs(doc).any((graph) => nodeRect(graph).overlaps(rect))) {
          throw const BridgeException('This move would cover a plugin graph.');
        }
        return AgentEditPlan._(page, summary, ['$name · ${integerRect(rect).join(', ')}'], () {
          if (!doc.canChangeLayer(node)) {
            throw const BridgeException('The layer is locked or unavailable.');
          }
          return doc.editGeometry({node['id'] as String: rect});
        });
      }
      if (node['type'] != 'Label' || (kind == 'labelText' && node['data']?['type'] != 'Text')) {
        throw const BridgeException('Select a text label for this change.');
      }
      final value = _text(raw['value'], 256);
      final operation = kind == 'labelText' && value != null
          ? {'op': 'setLabelText', 'text': value}
          : kind == 'labelColour' && colour != null
          ? {'op': 'setLabelColourValue', 'colour': colour}
          : null;
      if (operation != null) {
        return AgentEditPlan._(page, summary, ['$name · ${value ?? '#$colour'}'], () {
          if (!doc.canChangeLayer(node)) {
            throw const BridgeException('The layer is locked or unavailable.');
          }
          doc.selectNode(node['id'] as String);
          return doc.editProperty(node, operation);
        });
      }
    }
    throw const BridgeException('The Agent returned an unsupported edit.');
  }
}

/// Keep relative positions within the design, including decorative layers.
bool positionAgentDesign(StudioDocument doc, List<Json> parts) {
  if (parts.isEmpty) return false;
  final board = nodeRect(doc.projection!);
  final occupied = [
    for (final graph in agentGraphs(doc)) nodeRect(graph),
    for (final node in doc.nodes)
      if (node['id'] == 'root/${node['topIndex']}' && node['type'] != 'Image')
        nodeRect(node, local: false).shift(-board.topLeft),
  ];
  final bounds = parts.map((part) => nodeRect(part)).reduce((a, b) => a.expandToInclude(b));
  if (!occupied.any(bounds.overlaps)) return false;
  for (var percent = 100; percent >= 60; percent -= 5) {
    final scale = percent / 100;
    final size = Size(
      (bounds.width * scale).ceilToDouble(),
      (bounds.height * scale).ceilToDouble(),
    );
    final origin = freePlacement(board.size, size, occupied);
    if (origin == null) continue;
    for (final part in parts) {
      final r = nodeRect(part).shift(-bounds.topLeft);
      part['rect'] = integerRect(
        Rect.fromLTRB(
          (r.left * scale).roundToDouble(),
          (r.top * scale).roundToDouble(),
          (r.right * scale).roundToDouble(),
          (r.bottom * scale).roundToDouble(),
        ).shift(origin),
      );
    }
    return false;
  }
  // The canvas is full. Pick the corner with the least overlap.
  double overlap(Offset origin) {
    final rect = origin & bounds.size;
    return occupied.fold<double>(0, (total, obstacle) {
      final intersection = rect.intersect(obstacle);
      return total + (intersection.isEmpty ? 0 : intersection.width * intersection.height);
    });
  }

  final dx = math.max(0.0, board.width - bounds.width);
  final dy = math.max(0.0, board.height - bounds.height);
  final candidates = [Offset.zero, Offset(dx, 0), Offset(0, dy), Offset(dx, dy)]
    ..sort((a, b) => overlap(a).compareTo(overlap(b)));
  final target = candidates.firstWhere(
    (point) => (point - bounds.topLeft).distance >= 24,
    orElse: () => candidates.first,
  );
  for (final part in parts) {
    part['rect'] = integerRect(nodeRect(part).shift(target - bounds.topLeft));
  }
  return true;
}
