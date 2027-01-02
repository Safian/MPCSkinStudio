// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A skin project made from a scene: the usual editable project in `<id>/skin/`, and beside it the scene, its
// versions and the conversation. The skin files are rendered from the scene (docs/studio/scene-format.md).
import 'dart:convert';

import 'package:flutter/services.dart' show rootBundle;
import 'package:path/path.dart' as p;

import '../../ai_connection.dart';
import '../../ai_provider.dart';
import '../../ai_settings.dart';
import '../../agent_team.dart';
import '../../core/parameter_catalogue.dart';
import '../../core/scene/scene.dart';
import '../../core/scene/scene_agent.dart';
import '../../core/skin_files.dart' as files;
import '../../core/skin_projects.dart' show importSkinFiles, sceneFile, sceneStateFile;
import '../../core/skin_store.dart';
import '../../parameter_settings.dart';
import '../../platform/skin_store_default.dart';
import '../../project_thumbnail.dart' show invalidateProjectThumbnail;
import '../../scene/scene_renderer.dart';
import '../../tool_bridge.dart';

const _maxSceneParameters = 2048;
const _maxVersions = 100;

Future<String> loadSceneSchema() => rootBundle.loadString('assets/scene/scene.schema.json');

/// The plugin's parameters as the scene format names them.
List<SceneParameter> sceneParameters(ParameterCatalogue catalogue) {
  if (catalogue.rows.length > _maxSceneParameters) {
    throw const BridgeException('This plugin has more parameters than a scene can hold (2048).');
  }
  final used = <String>{};
  return [
    for (final row in catalogue.rows)
      () {
        final index = row['index'] as int;
        var id = (row['name'] as String)
            .toLowerCase()
            .replaceAll(RegExp(r'[^a-z0-9]+'), '-')
            .replaceAll(RegExp(r'^-+|-+$'), '');
        if (id.length > 24) id = id.substring(0, 24);
        if (id.isEmpty || !used.add(id)) {
          id = '${id.isEmpty ? 'p' : id}-$index';
          used.add(id);
        }
        final reading = ParameterCatalogue.reading(row['reading']);
        final settings = ParameterSettings.fromRow(index, row, reading?['value'] as double?);
        return SceneParameter(
          id,
          index,
          row['name'] as String,
          settings.normalized,
          reading?['display'] as String? ?? settings.formattedValue,
        );
      }(),
  ];
}

/// The plugins of the saved skins, each once. Their parameter lists can start a new skin.
List<ParameterCatalogue> savedCatalogues(List<Json> projects) {
  final seen = <String>{};
  final result = <ParameterCatalogue>[];
  for (final record in projects) {
    try {
      final catalogue = ParameterCatalogue.parse(record['parameterCatalogue']);
      if (catalogue.rows.isNotEmpty &&
          catalogue.rows.length <= _maxSceneParameters &&
          seen.add('${catalogue.name}/${catalogue.rows.length}')) {
        result.add(catalogue);
      }
    } on BridgeException {
      // The skin library page reports unusable plugin settings.
    }
  }
  return result;
}

/// The provider that designs scenes, routed for design work, or null when none is set up. A new object each
/// time, because cancelling one ends it. Apple Intelligence on the device is too small for a whole scene.
Future<AiProvider?> sceneDesigner(AiBudget budget) async {
  final profile = await AiSettings.load() ?? const <String, dynamic>{};
  budget.restoreLimits(profile);
  final keys = profile['cloudKeys'] is Map ? profile['cloudKeys'] as Map : const {};
  final preferred = CloudAi.fromName(profile['agentDefault']);
  // An installed agent CLI needs no key.
  if (preferred?.cli != null) {
    return StudioRole.designer.route(preferred!.text('', budget: budget));
  }
  for (final service in [
    if (preferred != null) preferred,
    if (aiConnection.value != null) aiConnection.value!,
    ...CloudAi.values,
  ]) {
    final key = keys[service.name];
    if (key is String && key.trim().isNotEmpty) {
      return StudioRole.designer.route(service.text(key.trim(), budget: budget));
    }
    // A chosen provider without a key is not replaced silently.
    if (service == preferred) return null;
  }
  final url = (profile['textUrl'] as String?)?.trim() ?? '';
  final model = (profile['textModel'] as String?)?.trim() ?? '';
  if (url.isEmpty || model.isEmpty) return null;
  return AiProvider(url, model, (profile['textKey'] as String?)?.trim() ?? '', budget: budget);
}

class SceneVersion {
  const SceneVersion(this.label, this.text);
  final String label, text;
}

class SceneMessage {
  const SceneMessage(this.mine, this.text, {this.element, this.version, this.elementId});
  final bool mine;
  final String text;

  /// What the user pointed at, as shown.
  final String? element;
  final String? elementId;

  /// The version this reply produced, for its Undo button.
  final int? version;

  Json toJson() => {
    'mine': mine,
    'text': text,
    if (element != null) 'element': element,
    if (elementId != null) 'elementId': elementId,
    if (version != null) 'version': version,
  };

  static SceneMessage fromJson(Json data) => SceneMessage(
    data['mine'] == true,
    data['text'] as String,
    element: data['element'] as String?,
    elementId: data['elementId'] as String?,
    version: data['version'] as int?,
  );
}

class SceneProject {
  SceneProject._(this.record, this.schema);

  final Json record;
  final String schema;
  String request = '';
  Map<String, String> answers = {};
  Map<String, int> qlinks = {};
  final List<SceneVersion> versions = [];
  int cursor = 0;
  final List<SceneMessage> messages = [];

  /// The scene the skin files were last rendered from, and their revision then.
  String? renderedText, renderedRevision;
  late Scene scene;

  String get text => versions[cursor].text;
  bool get canUndo => cursor > 0;
  bool get canRedo => cursor < versions.length - 1;
  bool get needsRender => renderedText != text;

  String get _skin => storePath(record['path'] as String);
  String get _folder => p.posix.dirname(_skin);

  SceneBrief get brief => SceneBrief(
    request: request,
    parameters: scene.parameters.values.toList(),
    answers: answers,
    qlinks: qlinks,
  );

  /// The scene project of [record], or null for a skin that has no scene.
  static Future<SceneProject?> load(Json record) async {
    final path = record['path'];
    if (path is! String) return null;
    final folder = p.posix.dirname(storePath(path));
    final state = await appStore.read(storeJoin(folder, sceneStateFile));
    if (state == null) return null;
    final data = jsonDecode(utf8.decode(state)) as Json;
    final project = SceneProject._(record, await loadSceneSchema())
      ..request = data['request'] as String? ?? ''
      ..answers = (data['answers'] as Map? ?? const {}).cast<String, String>()
      ..qlinks = (data['qlinks'] as Map? ?? const {}).cast<String, int>()
      ..renderedText = data['renderedText'] as String?
      ..renderedRevision = data['renderedRevision'] as String?;
    for (final version in data['versions'] as List) {
      project.versions.add(SceneVersion(version['label'] as String, version['text'] as String));
    }
    if (project.versions.isEmpty) return null;
    project.cursor = (data['cursor'] as int).clamp(0, project.versions.length - 1);
    project.messages.addAll((data['messages'] as List).cast<Json>().map(SceneMessage.fromJson));
    project.scene = Scene.parse(project.text, project.schema);
    return project;
  }

  /// A new editable project from a picked proposal.
  static Future<SceneProject> create(
    String store,
    SceneBrief brief,
    SceneProposal proposal,
    ParameterCatalogue catalogue,
  ) async {
    final skin = await renderScene(proposal.scene);
    final name = (proposal.scene.source['name'] as String).trim();
    final record = await importSkinFiles(
      appStore,
      store,
      skin,
      skins: const [''],
      source: '',
      kind: 'scene',
      fallback: name.isEmpty ? 'New skin' : name,
      projectSettings: {'parameterCatalogue': catalogue.record},
    );
    final project = SceneProject._(record, await loadSceneSchema())
      ..request = brief.request
      ..answers = brief.answers
      ..qlinks = brief.qlinks
      ..scene = proposal.scene
      ..versions.add(SceneVersion('First version', proposal.text))
      ..renderedText = proposal.text;
    if (proposal.note.isNotEmpty) project.messages.add(SceneMessage(false, proposal.note));
    project.renderedRevision = await files.revision(appStore, project._skin);
    await project.save();
    return project;
  }

  /// True when the skin files were edited after the last render, such as in the classic editor.
  Future<bool> changedOutside() async => renderedRevision != await files.revision(appStore, _skin);

  Future<void> save() async {
    await appStore.write(storeJoin(_folder, sceneFile), utf8.encode(text));
    await appStore.write(
      storeJoin(_folder, sceneStateFile),
      utf8.encode(
        jsonEncode({
          'request': request,
          'answers': answers,
          'qlinks': qlinks,
          'versions': [
            for (final v in versions) {'label': v.label, 'text': v.text},
          ],
          'cursor': cursor,
          'messages': [for (final m in messages) m.toJson()],
          'renderedText': renderedText,
          'renderedRevision': renderedRevision,
        }),
      ),
    );
  }

  /// Makes [source] the next version. Throws CoreError and changes nothing when it is not a valid scene.
  Future<void> apply(Json source, String label) =>
      applyText(const JsonEncoder.withIndent(' ').convert(source), label);

  Future<void> applyText(String next, String label) async {
    if (next == text) return;
    final parsed = Scene.parse(next, schema);
    versions.removeRange(cursor + 1, versions.length);
    // Replies that led to discarded versions lose their Undo button.
    for (var i = 0; i < messages.length; i++) {
      final m = messages[i];
      if (m.version != null && m.version! > cursor) {
        messages[i] = SceneMessage(m.mine, m.text, element: m.element, elementId: m.elementId);
      }
    }
    versions.add(SceneVersion(label, next));
    cursor++;
    if (versions.length > _maxVersions) {
      versions.removeAt(0);
      cursor--;
      for (var i = 0; i < messages.length; i++) {
        final m = messages[i];
        if (m.version != null) {
          messages[i] = SceneMessage(
            m.mine,
            m.text,
            element: m.element,
            elementId: m.elementId,
            version: m.version! > 0 ? m.version! - 1 : null,
          );
        }
      }
    }
    scene = parsed;
    await save();
  }

  Future<void> jumpTo(int index) async {
    if (index < 0 || index >= versions.length || index == cursor) return;
    final parsed = Scene.parse(versions[index].text, schema);
    cursor = index;
    scene = parsed;
    await save();
  }

  /// Rewrites the skin files from the current scene.
  Future<void> render() async {
    final rendered = text;
    final output = await renderScene(scene);
    final stage = storeJoin(_folder, '.render');
    await appStore.delete(stage);
    try {
      for (final entry in output.entries) {
        await appStore.writeNew(storeJoin(stage, entry.key), entry.value);
      }
      await appStore.withProjectLock(_skin, () async {
        await appStore.recoverTree(_skin);
        await appStore.replaceTree(_skin, {
          for (final name in output.keys) name: storeJoin(stage, name),
        });
      });
    } finally {
      await appStore.delete(stage);
    }
    renderedText = rendered;
    renderedRevision = await files.revision(appStore, _skin);
    invalidateProjectThumbnail(record['path'] as String);
    await save();
  }
}
