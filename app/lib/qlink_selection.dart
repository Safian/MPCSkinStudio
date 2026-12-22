// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'document.dart';
import 'tool_bridge.dart';

int? bindingIndex(Object? value) {
  final match = RegExp(r'^(?:WithName\[.*\]/)?Parameter (\d+)$')
      .firstMatch(value?.toString() ?? '');
  return match == null ? null : int.tryParse(match.group(1)!);
}

int? controlParameter(Json? node) {
  if (node == null) return null;
  final direct = node['previewParameter'] ?? node['labelSpec']?['parameter'];
  if (direct is int && direct >= 0) return direct;
  final handle = bindingIndex(node['handle']);
  if (handle != null) return handle;
  final bindings = (node['bindings'] as List? ?? []).cast<Json>();
  for (final editable in [true, false]) {
    for (final b in bindings) {
      if ((b['editable'] == true) != editable) continue;
      final index = bindingIndex(b['value']);
      if (index != null) return index;
    }
  }
  return null;
}

Set<int> nodeLinkParameters(Json node) {
  if (node['type'] == 'Label' && node['data']?['type'] == 'Text') return const {};
  return {
    if (controlParameter(node) case final int value) value,
    if (bindingIndex(node['handle']) case final int value) value,
    for (final binding in (node['bindings'] as List? ?? const []).cast<Json>())
      if (bindingIndex(binding['value']) case final int value) value,
  };
}

int? slotValue(Json links, int slot) {
  final value = links['Q-Link $slot'];
  return value is int && value >= 0 ? value : null;
}

extension QLinkSelection on StudioDocument {
  Json? get physicalLinks => projection?['qlinks']?['Q-Links'] as Json?;

  List<int> qLinkSlotsFor(Json node) {
    final links = physicalLinks;
    if (links == null) return const [];
    final parameters = nodeLinkParameters(node);
    return [
      for (var slot = 1; slot <= 16; slot++)
        if (parameters.contains(slotValue(links, slot))) slot,
    ];
  }

  Set<int> get highlightedQLinkSlots {
    final links = physicalLinks;
    if (links == null) return const {};
    return livePreview
        ? {
            for (var slot = 1; slot <= 16; slot++)
              if (previewParameter != null && slotValue(links, slot) == previewParameter) slot,
          }
        : {for (final node in selectedNodes) ...qLinkSlotsFor(node)};
  }

  bool isVisibleQLinkControl(Json node) =>
      !hiddenLayers.contains(node['id']) &&
      !hiddenLayers.contains("root/${node['topIndex']}") &&
      preview.visible(node);

  Map<int, Json> qLinkTargets(Json links) {
    final parameters = {
      for (var slot = 1; slot <= 16; slot++)
        if (slotValue(links, slot) case final int parameter) parameter,
    };
    if (parameters.isEmpty) return const {};
    final targets = <int, Json>{};
    final ranks = <int, int>{};
    for (final node in nodes) {
      final matches = nodeLinkParameters(node).intersection(parameters);
      if (matches.isEmpty || !isVisibleQLinkControl(node)) continue;
      final control = const {
        'Knob',
        'Slider',
        'ComboBox',
        'Button',
        'XYPad',
      }.contains(node['type']);
      final primary = controlParameter(node);
      for (final parameter in matches) {
        final rank = (control ? 2 : 0) + (primary == parameter ? 1 : 0);
        if (rank <= (ranks[parameter] ?? -1)) continue;
        targets[parameter] = node;
        ranks[parameter] = rank;
      }
    }
    return targets;
  }

  void selectQLinkControl(int slot, Json target) {
    final links = physicalLinks;
    if (busy || links == null || !nodes.contains(target) || !isVisibleQLinkControl(target)) return;
    final parameter = slotValue(links, slot);
    if (parameter == null || !nodeLinkParameters(target).contains(parameter)) return;
    if (livePreview) {
      selectPreviewParameter(parameter);
    } else {
      selectNode(target['id'] as String, qLinkSlot: slot);
    }
  }
}
