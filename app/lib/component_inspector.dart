// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:material_ui/material_ui.dart';

import 'display_names.dart';
import 'document.dart';
import 'tool_bridge.dart';

/// Keep the same rhythm for secondary tools and preserve in-progress edits
/// when folding one section to reach the next.
class InspectorSection extends StatelessWidget {
  const InspectorSection(
    this.title, {
    super.key,
    this.detail,
    this.controller,
    required this.children,
  });
  final String title;
  final String? detail;
  final ExpansibleController? controller;
  final List<Widget> children;

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final border = Border(top: BorderSide(color: theme.colorScheme.outlineVariant));
    return ExpansionTile(
      controller: controller,
      tilePadding: EdgeInsets.zero,
      childrenPadding: const EdgeInsets.only(top: 2, bottom: 10),
      shape: border,
      collapsedShape: border,
      expandedCrossAxisAlignment: CrossAxisAlignment.stretch,
      maintainState: true,
      minTileHeight: 36,
      // Programmatic focus from the canvas needs the final layout immediately.
      expansionAnimationStyle: controller == null ? null : AnimationStyle.noAnimation,
      title: Row(
        children: [
          Flexible(
            child: Text(
              title.toUpperCase(),
              style: TextStyle(
                fontSize: 10.5,
                fontWeight: FontWeight.w700,
                letterSpacing: 0.85,
                color: theme.colorScheme.onSurfaceVariant,
              ),
            ),
          ),
          if (detail != null) ...[
            const SizedBox(width: 8),
            Flexible(
              child: Align(
                alignment: Alignment.centerRight,
                child: Text(
                  detail!,
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  style: theme.textTheme.bodySmall?.copyWith(
                    color: theme.colorScheme.onSurfaceVariant,
                  ),
                ),
              ),
            ),
          ],
        ],
      ),
      children: children,
    );
  }
}

class CreateComponentButton extends StatelessWidget {
  const CreateComponentButton({super.key, required this.doc});
  final StudioDocument doc;

  @override
  Widget build(BuildContext context) {
    final available =
        !doc.busy &&
        !doc.livePreview &&
        doc.allSelectedEditable &&
        !doc.selectedIds.any(doc.lockedLayers.contains);
    return OutlinedButton.icon(
      onPressed: available ? doc.groupSelected : null,
      icon: const Icon(Icons.dashboard_customize_outlined, size: 18),
      label: const Text('Create component'),
    );
  }
}

/// Follow the actual instance path. A definition can appear several times
/// with different bindings, and the edited child must belong to this copy.
class ComponentParts extends StatelessWidget {
  const ComponentParts({super.key, required this.doc, required this.node, this.parentOnly = false});
  final bool parentOnly;
  final StudioDocument doc;
  final Json node;

  @override
  Widget build(BuildContext context) {
    final id = node['id'] as String;
    final parent = parentOnly
        ? doc.nodes
              .where((item) => item['definition'] != null && id.startsWith("${item['id']}/"))
              .lastOrNull
        : null;
    final children = parentOnly ? const <Json>[] : doc.componentParts(node);
    final disabled = doc.busy || doc.livePreview;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (parent != null)
          TextButton.icon(
            onPressed: disabled ? null : () => doc.selectNode(parent['id'] as String),
            icon: const Icon(Icons.arrow_back, size: 16),
            label: Text(displayName(parent['name']), maxLines: 1, overflow: TextOverflow.ellipsis),
          ),
        if (children.isNotEmpty)
          InspectorSection(
            'Component parts',
            children: [
              for (final part in children)
                ListTile(
                  dense: true,
                  contentPadding: EdgeInsets.zero,
                  leading: Icon(switch (part['type']) {
                    'Label' => Icons.text_fields,
                    'Image' => Icons.image_outlined,
                    'Knob' => Icons.tune,
                    _ => Icons.layers_outlined,
                  }, size: 18),
                  title: Text(
                    displayName(part['name']),
                    maxLines: 2,
                    overflow: TextOverflow.ellipsis,
                  ),
                  trailing: Icon(
                    part['definition'] != null
                        ? Icons.chevron_right
                        : part['definitionEditable'] == true
                        ? Icons.edit_outlined
                        : Icons.visibility_outlined,
                    size: 17,
                  ),
                  onTap:
                      disabled ||
                          doc.lockedLayers.contains(part['id']) ||
                          doc.lockedLayers.contains('root/${node['topIndex']}')
                      ? null
                      : () => doc.selectNode(part['id'] as String),
                ),
            ],
          ),
      ],
    );
  }
}
