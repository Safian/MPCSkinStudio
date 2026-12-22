// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'core/control_compatibility.dart';
import 'document.dart';
import 'tool_bridge.dart';

extension ControlReplacement on StudioDocument {
  bool canReplaceControl(Json item) {
    final node = selected;
    if (busy ||
        livePreview ||
        generic ||
        binding.reference ||
        selectedIds.length != 1 ||
        node == null ||
        node['editable'] != true ||
        node['definition'] != null ||
        node['definitionOwner'] != null ||
        node['id'] != "root/${node['topIndex']}" ||
        lockedLayers.contains(node['id']) ||
        projection?['editablePage'] != true ||
        item['radio'] != 1) {
      return false;
    }
    final template = item['template'], samples = item['nodes'];
    if (template is! Map ||
        template['sdk'] is! String ||
        samples is! List ||
        samples.length != 1 ||
        samples.first is! Map) {
      return false;
    }
    return replacementHandles(
          oldType: node['type'],
          oldData: node['data'],
          bindings: node['bindings'],
          newType: item['type'],
          newData: samples.first['data'],
        ) !=
        null;
  }

  Future<void> replaceControl(Json item) async {
    final node = selected;
    if (node == null || !canReplaceControl(item)) return;
    await editProperty(node, {
      'op': 'replaceControl',
      'template': {'sdk': item['template']['sdk']},
    });
  }
}
