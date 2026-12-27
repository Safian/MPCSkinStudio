// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'display_names.dart';
import 'document.dart';
import 'parameter_settings.dart';
import 'tool_bridge.dart';

/// A named, reusable list of discrete choices that one or more dropdowns (`ComboBox`)
/// or stepped parameters can share.
class ChoiceList {
  ChoiceList({
    required this.id,
    required this.name,
    required List<String> items,
  }) : items = List<String>.from(items);

  final String id;
  String name;
  List<String> items;

  ChoiceList copyWith({String? id, String? name, List<String>? items}) => ChoiceList(
    id: id ?? this.id,
    name: name ?? this.name,
    items: items ?? this.items,
  );
}

/// Manages named choice lists within a [StudioDocument] and keeps them
/// synchronized with [ParameterSettings.choices].
class ChoiceListStore {
  final Map<String, ChoiceList> _lists = {};
  final Map<int, String> _paramToListId = {};
  int _nextId = 1;

  void reset() {
    _lists.clear();
    _paramToListId.clear();
    _nextId = 1;
  }

  /// Ensures all existing parameter/node choice lists in [doc] are indexed
  /// so users can pick from any existing list when configuring a dropdown.
  void syncFromDocument(StudioDocument doc) {
    final signatureToListId = <String, String>{};
    for (final list in _lists.values) {
      final sig = _signature(list.items);
      if (sig.isNotEmpty) {
        signatureToListId.putIfAbsent(sig, () => list.id);
      }
    }

    final seenParams = <int>{};
    for (final row in doc.parameters) {
      final id = row['index'];
      if (id is! int || !seenParams.add(id)) continue;
      final items = doc.parameterSettings(id).choices;
      if (items.length < 2) continue;
      _indexParameter(doc, id, items, signatureToListId);
    }

    for (final node in doc.nodes) {
      final id = node['previewParameter'];
      if (id is! int || !seenParams.add(id)) continue;
      final items = _choicesForNode(doc, node, id);
      if (items.length < 2) continue;
      _indexParameter(doc, id, items, signatureToListId);
    }
  }

  void _indexParameter(
    StudioDocument doc,
    int paramId,
    List<String> items,
    Map<String, String> signatureToListId,
  ) {
    final existingId = _paramToListId[paramId];
    if (existingId != null && _lists.containsKey(existingId)) {
      return;
    }
    final sig = _signature(items);
    if (signatureToListId.containsKey(sig)) {
      _paramToListId[paramId] = signatureToListId[sig]!;
      return;
    }
    final node = doc.nodes.where((n) => n['previewParameter'] == paramId).firstOrNull;
    final name = suggestListName(doc, node, paramId, unique: true);
    final listId = 'list_${_nextId++}';
    _lists[listId] = ChoiceList(id: listId, name: name, items: items);
    _paramToListId[paramId] = listId;
    signatureToListId[sig] = listId;
  }

  List<ChoiceList> allLists(StudioDocument doc) {
    syncFromDocument(doc);
    return _lists.values.toList()
      ..sort((a, b) => a.name.toLowerCase().compareTo(b.name.toLowerCase()));
  }

  ChoiceList? listForParameter(StudioDocument doc, int? paramId) {
    if (paramId == null) return null;
    syncFromDocument(doc);
    final listId = _paramToListId[paramId];
    return listId == null ? null : _lists[listId];
  }

  List<({int paramId, String label})> usagesOfList(StudioDocument doc, String listId) {
    syncFromDocument(doc);
    final result = <({int paramId, String label})>[];
    for (final entry in _paramToListId.entries) {
      if (entry.value != listId) continue;
      final paramId = entry.key;
      final node = doc.nodes.where((n) => n['previewParameter'] == paramId).firstOrNull;
      final hostName = node?['hostName']?.toString().trim() ?? '';
      final nodeDisplay = displayName(node?['name']).trim();
      final rowName =
          doc.parameters.where((r) => r['index'] == paramId).firstOrNull?['name']?.toString().trim() ??
          '';
      final rawName = hostName.isNotEmpty
          ? hostName
          : nodeDisplay.isNotEmpty
          ? nodeDisplay
          : rowName.isNotEmpty
          ? rowName
          : 'Parameter $paramId';
      result.add((paramId: paramId, label: rawName));
    }
    return result;
  }

  /// Suggests a clean, logical name based on the associated UI element or parameter.
  String suggestListName(
    StudioDocument doc,
    Json? node,
    int? paramId, {
    String? baseName,
    bool unique = true,
  }) {
    var candidate = (baseName ?? '').trim();
    if (candidate.isEmpty && node != null) {
      final hostName = node['hostName']?.toString().trim() ?? '';
      final nodeName = displayName(node['name']).trim();
      if (hostName.isNotEmpty) {
        candidate = hostName;
      } else if (nodeName.isNotEmpty &&
          !RegExp(r'^(ComboBox|Menu|Dropdown|Group)\s*\d*$', caseSensitive: false).hasMatch(nodeName)) {
        candidate = nodeName;
      }
    }
    if (candidate.isEmpty && paramId != null) {
      final rowName = doc.parameters
          .where((r) => r['index'] == paramId)
          .firstOrNull?['name']
          ?.toString()
          .trim();
      if (rowName != null && rowName.isNotEmpty) {
        candidate = rowName;
      } else {
        candidate = 'Lista $paramId';
      }
    }
    if (candidate.isEmpty) {
      candidate = 'New list';
    }
    if (!unique) return candidate;

    final existingNames = _lists.values.map((l) => l.name.toLowerCase()).toSet();
    if (!existingNames.contains(candidate.toLowerCase())) {
      return candidate;
    }

    final screenName = doc.screen?['name']?.toString().trim();
    if (screenName != null && screenName.isNotEmpty) {
      final scoped = '$screenName – $candidate';
      if (!existingNames.contains(scoped.toLowerCase())) {
        return scoped;
      }
    }

    var suffix = 2;
    while (existingNames.contains('$candidate $suffix'.toLowerCase())) {
      suffix++;
    }
    return '$candidate $suffix';
  }

  Future<void> assignExistingList(StudioDocument doc, int paramId, ChoiceList list) async {
    _paramToListId[paramId] = list.id;
    await _writeChoicesToParameter(doc, paramId, list.items);
  }

  Future<ChoiceList> createAndAssignList(
    StudioDocument doc,
    int paramId, {
    required String name,
    required List<String> items,
  }) async {
    final trimmedName = name.trim().isEmpty ? 'New list' : name.trim();
    final listId = 'list_${_nextId++}';
    final created = ChoiceList(id: listId, name: trimmedName, items: items);
    _lists[listId] = created;
    _paramToListId[paramId] = listId;
    await _writeChoicesToParameter(doc, paramId, created.items);
    return created;
  }

  Future<void> updateSharedList(
    StudioDocument doc,
    ChoiceList list, {
    String? newName,
    required List<String> newItems,
  }) async {
    if (newName != null && newName.trim().isNotEmpty) {
      list.name = newName.trim();
    }
    list.items = List<String>.from(newItems);
    _lists[list.id] = list;

    final targets = _paramToListId.entries
        .where((e) => e.value == list.id)
        .map((e) => e.key)
        .toList();
    for (final paramId in targets) {
      await _writeChoicesToParameter(doc, paramId, list.items);
    }
  }

  Future<void> _writeChoicesToParameter(
    StudioDocument doc,
    int paramId,
    List<String> items,
  ) async {
    final current = doc.parameterSettings(paramId);
    final maxVal = items.length > 1 ? (items.length - 1).toDouble() : 1.0;
    final next = ParameterSettings(
      name: current.name,
      min: 0,
      max: maxVal,
      step: 1,
      skew: 1,
      defaultValue: current.defaultValue.clamp(0.0, maxVal).toDouble(),
      value: current.value.clamp(0.0, maxVal).toDouble(),
      unit: '',
      choices: List<String>.from(items),
    );
    await doc.setParameterSettings(paramId, next);
  }

  static List<String> _choicesForNode(StudioDocument doc, Json node, int paramId) {
    final configured = doc.parameterSettings(paramId).choices;
    if (configured.isNotEmpty) return configured;
    final raw = (node['previewOptions'] ?? node['labelSpec']?['choices']) as List?;
    return raw?.map((e) => e.toString()).toList() ?? const <String>[];
  }

  static String _signature(List<String> items) => items.map((e) => e.trim()).join('\u0000');
}
