// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert' show jsonDecode, utf8;
import 'dart:math' as math;

import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import 'catalogue_panel.dart';
import 'display_names.dart';
import 'document.dart';
import 'geometry.dart';
import 'inspector_panel.dart' show TextPropertyDialog;
import 'palette_editor.dart';
import 'place_panel.dart';
import 'platform/skin_store_default.dart';
import 'studio_theme.dart';
import 'tool_bridge.dart';

/// Layers lists the elements of the screen, back to front. Device-protocol markers of a new skin are not layers the user works with.
bool _layerShown(Json n) =>
    !RegExp(r'^Overlay (Marker|Instance|Background Sentinel)').hasMatch(n['name'].toString());

class _NewScreenDialog extends StatefulWidget {
  const _NewScreenDialog({required this.tab});
  final int tab;

  @override
  State<_NewScreenDialog> createState() => _NewScreenDialogState();
}

class _NewScreenDialogState extends State<_NewScreenDialog> {
  String name = '';
  int layout = 0;

  void _create() {
    if (name.isNotEmpty) Navigator.pop(context, (name, layout));
  }

  @override
  Widget build(BuildContext context) => AlertDialog(
    title: Text('New screen in Tab ${widget.tab + 1}'),
    scrollable: true,
    content: Column(
      mainAxisSize: MainAxisSize.min,
      children: [
        TextField(
          autofocus: true,
          maxLength: 64,
          onChanged: (value) => setState(() => name = value.trim()),
          onSubmitted: (_) => _create(),
          decoration: const InputDecoration(labelText: 'Screen name'),
        ),
        const SizedBox(height: 8),
        SegmentedButton<int>(
          segments: const [
            ButtonSegment(value: 0, label: Text('Empty')),
            ButtonSegment(value: 1, label: Text('One window')),
            ButtonSegment(value: 2, label: Text('Two windows')),
          ],
          selected: {layout},
          onSelectionChanged: (v) => setState(() => layout = v.first),
        ),
      ],
    ),
    actions: [
      TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
      FilledButton(onPressed: name.isEmpty ? null : _create, child: const Text('Create')),
    ],
  );
}

class NavigatorPanel extends StatelessWidget {
  const NavigatorPanel({
    super.key,
    required this.doc,
    this.compact = false,
    this.onPicked,
    this.onInspect,
    this.onLayerSelected,
  });
  final bool compact;
  final VoidCallback? onPicked;
  final VoidCallback? onInspect;
  final VoidCallback? onLayerSelected;
  final StudioDocument doc;
  Future<void> _create(BuildContext context, int tab) async {
    final revision = doc.inspection?['revision'];
    final result = await showDialog<(String, int)>(
      context: context,
      builder: (_) => _NewScreenDialog(tab: tab),
    );
    if (result == null || !context.mounted || doc.busy || doc.inspection?['revision'] != revision) {
      return;
    }
    await doc.createScreen(result.$1, tab);
    if (doc.error != null || doc.inspection?['revision'] == revision || doc.screen?['tab'] != tab) {
      return;
    }
    await doc.insertWindows(result.$2);
    if (context.mounted && doc.error == null) onPicked?.call();
  }

  Future<void> _pageAction(BuildContext context, Json page, String action) async {
    final rev = doc.inspection?['revision'];
    final operation = <String, dynamic>{'op': action, 'tab': page['tab'], 'screen': page['screen']};
    if (action == 'renameScreen') {
      final name = await showDialog<String>(
        context: context,
        builder: (_) => TextPropertyDialog(initial: page['name'].toString()),
      );
      if (name == null) return;
      operation['name'] = name.trim();
    } else if (action == 'removeScreen' || action == 'removeTab') {
      final yes = await showDialog<bool>(
        context: context,
        builder: (c) => AlertDialog(
          title: const Text('Remove from draft?'),
          content: Text(
            action == 'removeTab'
                ? 'Remove Tab ${(page['tab'] as int) + 1} and all its screens? Undo is available.'
                : doc.screens.where((s) => s['tab'] == page['tab']).length == 1
                ? 'Removing “${page['name']}” also removes its empty tab.'
                : page['name'].toString(),
          ),
          actions: [
            TextButton(
              autofocus: true,
              onPressed: () => Navigator.pop(c, false),
              child: const Text('Cancel'),
            ),
            FilledButton(onPressed: () => Navigator.pop(c, true), child: const Text('Remove')),
          ],
        ),
      );
      if (yes != true) return;
    } else {
      final choices =
          doc.screens.where((s) {
            if (action == 'moveTab') return s['screen'] == 0 && s['tab'] != page['tab'];
            if (s['tab'] == page['tab']) return s['screen'] != page['screen'];
            return action != 'moveScreen' ||
                doc.screens.where((other) => other['tab'] == s['tab']).length < 8;
          }).toList()..sort((a, b) {
            final tabOrder = (a['tab'] as int).compareTo(b['tab'] as int);
            return tabOrder != 0 ? tabOrder : (a['screen'] as int).compareTo(b['screen'] as int);
          });
      if (choices.isEmpty) {
        doc.reportError('No available destination. A tab can hold up to eight screens.');
        return;
      }
      final target = await showDialog<Json>(
        context: context,
        builder: (c) => AlertDialog(
          title: Text(
            action == 'moveTab'
                ? 'Move to tab position'
                : action == 'moveScreen'
                ? 'Move to screen position'
                : 'Choose destination',
          ),
          content: SizedBox(
            width: 420,
            height: 360,
            child: ListView(
              children: [
                for (final s in choices)
                  ListTile(
                    title: Text(
                      action == 'moveTab' ? 'Tab ${(s['tab'] as int) + 1}' : s['name'].toString(),
                    ),
                    subtitle: Text(
                      action == 'moveTab'
                          ? s['name'].toString()
                          : 'Tab ${(s['tab'] as int) + 1} · Position ${(s['screen'] as int) + 1}',
                    ),
                    onTap: () => Navigator.pop(c, s),
                  ),
              ],
            ),
          ),
        ),
      );
      if (target == null) return;
      operation['targetTab'] = target['tab'];
      operation['targetScreen'] = target['screen'];
      if (action == 'moveInstance') operation['index'] = doc.selected?['topIndex'];
    }
    if (rev == doc.inspection?['revision']) await doc.restructurePages(operation);
  }

  @override
  Widget build(BuildContext context) {
    final screens = _ScreenList(panel: this);
    final library = CataloguePanel(
      doc: doc,
      onPicked: onPicked,
      onInspect: onInspect,
      compact: compact,
    );
    final layers = _layers(context);
    final colours = Theme.of(context).colorScheme;
    return ColoredBox(
      color: colours.surface,
      child: DefaultTabController(
        length: compact ? 3 : 2,
        child: Column(
          children: [
            if (!compact) ...[Expanded(flex: 5, child: screens), const Divider(height: 1)],
            TabBar(
              labelPadding: EdgeInsets.zero,
              labelColor: colours.onSurface,
              unselectedLabelColor: colours.onSurfaceVariant,
              indicatorColor: colours.primary,
              dividerColor: colours.outlineVariant,
              tabs: [
                if (compact) const Tab(text: 'Screens', height: 44),
                const Tab(text: 'Layers', height: 44),
                const Tab(text: 'Library', height: 44),
              ],
            ),
            Expanded(flex: 6, child: TabBarView(children: [if (compact) screens, layers, library])),
          ],
        ),
      ),
    );
  }

  Widget _layers(BuildContext context) {
    final layers = doc.nodes.where(_layerShown).toList();
    final colours = Theme.of(context).colorScheme;
    return Column(
      children: [
        if (!doc.generic) _quickAdd(context),
        if (layers.isEmpty)
          const Expanded(child: Center(child: Text('No layers on this screen.')))
        else ...[
          if (compact && !doc.generic && doc.selectedIds.length > 1 && onInspect != null)
            TextButton.icon(
              onPressed: doc.busy ? null : onInspect,
              icon: const Icon(Icons.dashboard_customize_outlined, size: 18),
              label: Text('Edit selection'),
            ),
          if (doc.generic &&
              doc.selectedIds.length == 1 &&
              doc.selected?['editable'] == true &&
              doc.screen != null)
            TextButton(
              onPressed: doc.busy ? null : () => _pageAction(context, doc.screen!, 'moveInstance'),
              child: const Text('Move selection to another screen'),
            ),
          Expanded(
            child: ListView.builder(
              itemCount: layers.length,
              itemBuilder: (_, i) {
                final node = layers[i];
                final id = node['id'] as String;
                final name = displayName(node['name'] ?? node['type']);
                final selected = doc.selectedIds.contains(id);
                final icon = switch (node['type']) {
                  'Knob' => Icons.radio_button_checked,
                  'Slider' => Icons.tune,
                  'Button' => Icons.toggle_on_outlined,
                  'Label' => Icons.title,
                  'Image' => Icons.image_outlined,
                  _ => Icons.layers_outlined,
                };
                final hidden = doc.hiddenLayers.contains(id);
                final locked = doc.lockedLayers.contains(id);
                final readOnly = node['editable'] != true && node['definitionEditable'] != true;
                return Padding(
                  padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 1),
                  child: Material(
                    color: selected ? colours.primaryContainer : Colors.transparent,
                    borderRadius: BorderRadius.circular(7),
                    child: InkWell(
                      onTap: doc.busy
                          ? null
                          : () {
                              doc.selectNode(id, toggle: HardwareKeyboard.instance.isShiftPressed);
                              if (!HardwareKeyboard.instance.isShiftPressed) {
                                (onLayerSelected ?? onInspect ?? onPicked)?.call();
                              }
                            },
                      child: Row(
                        children: [
                          IconButton(
                            tooltip: selected ? 'Remove from selection' : 'Add to selection',
                            onPressed: doc.busy ? null : () => doc.selectNode(id, toggle: true),
                            padding: EdgeInsets.zero,
                            constraints: BoxConstraints.tightFor(
                              width: compact ? 44 : 34,
                              height: compact ? 44 : 36,
                            ),
                            icon: Icon(selected ? Icons.check_circle_outline : icon, size: 17),
                          ),
                          Expanded(
                            child: Tooltip(
                              message: '$name · ${displayName(node['type'])}',
                              child: Text(
                                name,
                                maxLines: 2,
                                overflow: TextOverflow.ellipsis,
                                style: TextStyle(
                                  fontSize: 13,
                                  color: selected ? colours.onPrimaryContainer : colours.onSurface,
                                ),
                              ),
                            ),
                          ),
                          if (hidden)
                            const Tooltip(
                              message: 'Hidden in editor',
                              child: Icon(Icons.visibility_off_outlined, size: 14),
                            ),
                          if (locked || readOnly)
                            Tooltip(
                              message: readOnly ? 'Read only' : 'Locked in editor',
                              child: const Icon(Icons.lock_outline, size: 14),
                            ),
                          PopupMenuButton<String>(
                            enabled: !doc.busy,
                            tooltip: 'Layer options',
                            padding: EdgeInsets.zero,
                            icon: const Icon(Icons.more_horiz, size: 18),
                            onSelected: (action) {
                              if (action == 'visibility') doc.toggleHidden(id);
                              if (action == 'lock') doc.toggleLocked(id);
                            },
                            itemBuilder: (_) => [
                              PopupMenuItem(
                                value: 'visibility',
                                child: Text(hidden ? 'Show in editor' : 'Hide in editor'),
                              ),
                              PopupMenuItem(
                                value: 'lock',
                                child: Text(locked ? 'Unlock in editor' : 'Lock in editor'),
                              ),
                            ],
                          ),
                        ],
                      ),
                    ),
                  ),
                );
              },
            ),
          ),
        ],
      ],
    );
  }

  Widget _quickAdd(BuildContext context) {
    final enabled = !doc.busy && !doc.livePreview && doc.projection?['editablePage'] == true;
    const items = [
      ('sdk:knob-generic', 'Knob', Icons.radio_button_checked),
      ('sdk:slider-generic', 'Fader', Icons.tune),
      ('sdk:button-toggle', 'Button', Icons.toggle_on_outlined),
      ('sdk:label-text', 'Text', Icons.title),
      ('sdk:image', 'Image', Icons.image_outlined),
    ];
    return Column(
      children: [
        SingleChildScrollView(
          padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 3),
          scrollDirection: Axis.horizontal,
          child: Row(
            children: [
              for (final (id, label, icon) in items)
                Tooltip(
                  message: 'Add $label',
                  child: TextButton(
                    style: TextButton.styleFrom(
                      minimumSize: const Size(46, 44),
                      padding: const EdgeInsets.symmetric(horizontal: 5),
                    ),
                    onPressed: !enabled || doc.kitItem(id) == null
                        ? null
                        : () async {
                            final item = doc.kitItem(id);
                            if (item == null) return;
                            await doc.insertCatalogue(item);
                            if (context.mounted && doc.error == null) onPicked?.call();
                          },
                    child: Column(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        Icon(icon, size: 17),
                        const SizedBox(height: 3),
                        Text(label, style: const TextStyle(fontSize: 11)),
                      ],
                    ),
                  ),
                ),
            ],
          ),
        ),
        const Divider(height: 1),
      ],
    );
  }
}

class _ScreenList extends StatefulWidget {
  const _ScreenList({required this.panel});
  final NavigatorPanel panel;
  @override
  State<_ScreenList> createState() => _ScreenListState();
}

class _ScreenListState extends State<_ScreenList> {
  Object? snapshot;
  Map<(int, int), List<(Rect, String)>> miniatures = {};

  @override
  void initState() {
    super.initState();
    _refresh();
  }

  @override
  void didUpdateWidget(_ScreenList oldWidget) {
    super.didUpdateWidget(oldWidget);
    _refresh();
  }

  void _refresh() {
    _syncSelection();
    final doc = widget.panel.doc;
    final path = doc.source;
    final key = (path, doc.inspection?['revision']);
    if (snapshot == key) return;
    snapshot = key;
    miniatures = {};
    if (path != null) _load(path, key);
  }

  // Read once per snapshot rather than rendering every page through the bridge.
  Future<void> _load(String path, Object key) async {
    try {
      final bytes = await appStore.read(p.join(path, 'TUI.json'));
      if (bytes == null || !mounted || snapshot != key) return;
      final data = jsonDecode(utf8.decode(bytes)) as Map;
      final next = <(int, int), List<(Rect, String)>>{};
      for (final page in data['pageData']['tabs'] as List) {
        final parts = <(Rect, String)>[];
        for (final entry in page['componentDefinition']['componentsData'] as List) {
          final bounds = entry['bounds']?['bounds'];
          if (bounds is! String) continue;
          final v = bounds
              .trim()
              .split(RegExp(r'\s+'))
              .map(double.tryParse)
              .whereType<double>()
              .toList();
          if (v.length != 4 || !v.every((n) => n.isFinite) || v[2] <= 0 || v[3] <= 0) continue;
          final component = entry['componentData'] as Json;
          if (!_layerShown(component)) continue;
          parts.add((Rect.fromLTWH(v[0], v[1], v[2], v[3]), component['type'].toString()));
        }
        next[(page['fnKeyIndex'] as int, page['fnKeySubIndex'] as int)] = parts;
      }
      if (mounted && snapshot == key) setState(() => miniatures = next);
    } catch (_) {
      // A missing native TUI (e.g. a modular project) must not prevent navigation.
    }
  }

  final _expanded = <int>{};
  final _scroll = ScrollController(keepScrollOffset: false);
  Object? _selection;
  Object? _project;
  bool _reveal = true;

  @override
  void dispose() {
    _scroll.dispose();
    super.dispose();
  }

  void _syncSelection() {
    final doc = widget.panel.doc;
    final project = (doc, doc.activeProject?['path']);
    if (_project != project) {
      _project = project;
      _expanded.clear();
      if (doc.screens.length <= 6) {
        _expanded.addAll(doc.screens.map((page) => page['tab'] as int));
      }
      _selection = null;
    }
    final tab = (doc.screen?['tab'] ?? doc.screens.firstOrNull?['tab']) as int?;
    final selection = (tab, doc.screen?['screen'], doc.screens.length);
    if (_selection == selection) return;
    _selection = selection;
    if (tab != null) _expanded.add(tab);
    _reveal = true;
  }

  Widget _tabHeader(int tab, List<Json> pages, int tabCount) {
    final colours = Theme.of(context).colorScheme;
    final panel = widget.panel;
    final doc = panel.doc;
    final open = _expanded.contains(tab);
    final active = tab == doc.screen?['tab'];
    final full = (pages.last['screen'] as int) >= 7;
    return Padding(
      padding: const EdgeInsets.symmetric(horizontal: 6),
      child: Material(
        color: colours.surfaceContainerLow,
        borderRadius: BorderRadius.circular(7),
        child: Row(
          children: [
            Expanded(
              child: InkWell(
                onTap: () => setState(() => open ? _expanded.remove(tab) : _expanded.add(tab)),
                child: SizedBox(
                  height: panel.compact ? 42 : 34,
                  child: Row(
                    children: [
                      Icon(open ? Icons.expand_more : Icons.chevron_right, size: 19),
                      Text(
                        'Tab ${tab + 1}',
                        style: TextStyle(
                          fontWeight: FontWeight.w600,
                          fontSize: 13,
                          color: active ? colours.primary : colours.onSurface,
                        ),
                      ),
                    ],
                  ),
                ),
              ),
            ),
            IconButton(
              tooltip: full ? 'Eight screens per tab' : 'New screen in Tab ${tab + 1}',
              padding: EdgeInsets.zero,
              constraints: const BoxConstraints.tightFor(width: 34, height: 34),
              icon: const Icon(Icons.add, size: 18),
              onPressed: doc.busy || full ? null : () => panel._create(context, tab),
            ),
            PopupMenuButton<String>(
              enabled: !doc.busy,
              tooltip: 'Tab options',
              onSelected: (a) => panel._pageAction(context, pages.first, a),
              itemBuilder: (_) => [
                PopupMenuItem(
                  value: 'moveTab',
                  enabled: tabCount > 1,
                  child: const Text('Move tab'),
                ),
                PopupMenuItem(
                  value: 'removeTab',
                  enabled: tabCount > 1,
                  child: const Text('Remove tab'),
                ),
              ],
              child: const SizedBox.square(dimension: 34, child: Icon(Icons.more_horiz, size: 18)),
            ),
          ],
        ),
      ),
    );
  }

  Widget _screenRow(Json page, bool lastInTab) {
    final colours = Theme.of(context).colorScheme;
    final panel = widget.panel;
    final doc = panel.doc;
    final tab = page['tab'] as int, screen = page['screen'] as int;
    final selected = tab == doc.screen?['tab'] && screen == doc.screen?['screen'];
    final preview = miniatures[(tab, screen)];
    final label = page['name'].toString();
    return Padding(
      padding: const EdgeInsets.only(left: 20, right: 6),
      child: Material(
        color: selected ? colours.primaryContainer : Colors.transparent,
        borderRadius: BorderRadius.circular(7),
        child: InkWell(
          onTap: doc.busy
              ? null
              : () async {
                  if (!selected) await doc.selectScreen(page);
                  if (mounted && (selected || doc.screen == page)) panel.onPicked?.call();
                },
          child: Row(
            children: [
              const SizedBox(width: 6),
              ClipRRect(
                borderRadius: BorderRadius.circular(4),
                child: ColoredBox(
                  color: const Color(0xff1c222b),
                  child: SizedBox(
                    width: 54,
                    height: 27,
                    child: preview == null
                        ? const Icon(Icons.web_asset, color: Colors.white70, size: 16)
                        : CustomPaint(painter: _LayoutMiniature(preview)),
                  ),
                ),
              ),
              const SizedBox(width: 8),
              Expanded(
                child: Tooltip(
                  message: label,
                  child: Text(
                    label,
                    maxLines: 2,
                    overflow: TextOverflow.ellipsis,
                    style: TextStyle(
                      fontSize: 13,
                      fontWeight: FontWeight.w500,
                      color: selected ? colours.onPrimaryContainer : colours.onSurface,
                    ),
                  ),
                ),
              ),
              PopupMenuButton<String>(
                enabled: !doc.busy,
                tooltip: 'Screen options',
                onSelected: (a) => panel._pageAction(context, page, a),
                itemBuilder: (_) => [
                  const PopupMenuItem(value: 'renameScreen', child: Text('Rename')),
                  PopupMenuItem(
                    value: 'moveScreen',
                    enabled: doc.screens.length > 1,
                    child: const Text('Move screen'),
                  ),
                  PopupMenuItem(
                    value: 'removeScreen',
                    enabled: doc.screens.length > 1,
                    child: Text(lastInTab ? 'Remove screen and tab' : 'Remove screen'),
                  ),
                ],
                child: const SizedBox.square(
                  dimension: 34,
                  child: Icon(Icons.more_horiz, size: 18),
                ),
              ),
            ],
          ),
        ),
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final panel = widget.panel;
    final doc = panel.doc;
    final pages = doc.screens;
    final groups = <int, List<Json>>{};
    for (final page in pages) {
      (groups[page['tab'] as int] ??= []).add(page);
    }
    final tabs = groups.keys.toList()..sort();
    final rows = <Widget Function()>[];
    final extent = panel.compact ? 46.0 : 40.0;
    for (final tab in tabs) {
      final group = groups[tab]!;
      group.sort((a, b) => (a['screen'] as int).compareTo(b['screen'] as int));
      rows.add(() => _tabHeader(tab, group, tabs.length));
      if (!_expanded.contains(tab)) continue;
      for (final page in group) {
        if (_reveal &&
            page['tab'] == doc.screen?['tab'] &&
            page['screen'] == doc.screen?['screen']) {
          _reveal = false;
          final offset = rows.length * extent;
          WidgetsBinding.instance.addPostFrameCallback((_) {
            if (!mounted || !_scroll.hasClients) return;
            final view = _scroll.position;
            if (offset >= view.pixels && offset + extent <= view.pixels + view.viewportDimension) {
              return;
            }
            final target = offset - (view.viewportDimension >= extent * 2 ? extent : 0);
            _scroll.jumpTo(target.clamp(0, view.maxScrollExtent).toDouble());
          });
        }
        rows.add(() => _screenRow(page, group.length == 1));
      }
    }
    return Column(
      children: [
        Row(
          children: [
            const SizedBox(width: 12),
            if (panel.compact)
              const Spacer()
            else
              const Expanded(
                child: Text('Screens', style: TextStyle(fontSize: 13, fontWeight: FontWeight.w600)),
              ),
            IconButton(
              tooltip: 'Theme',
              icon: const Icon(Icons.palette_outlined, size: 18),
              onPressed: () => showDialog<void>(
                context: context,
                builder: (c) => AlertDialog(
                  title: const Text('Theme'),
                  content: SizedBox(width: 380, height: 440, child: ThemePanel(doc: doc)),
                  actions: [
                    TextButton(onPressed: () => Navigator.pop(c), child: const Text('Close')),
                  ],
                ),
              ),
            ),
            Tooltip(
              message: 'New tab',
              child: TextButton.icon(
                icon: const Icon(Icons.add, size: 16),
                label: const Text('Tab'),
                onPressed: doc.busy || doc.source == null || tabs.isEmpty || tabs.last >= 98
                    ? null
                    : () => panel._create(context, tabs.last + 1),
              ),
            ),
          ],
        ),
        Expanded(
          child: ListView.builder(
            controller: _scroll,
            itemExtent: extent,
            itemCount: rows.length,
            itemBuilder: (_, i) =>
                Padding(padding: const EdgeInsets.symmetric(vertical: 2), child: rows[i]()),
          ),
        ),
      ],
    );
  }
}

class _LayoutMiniature extends CustomPainter {
  const _LayoutMiniature(this.parts);
  final List<(Rect, String)> parts;

  @override
  void paint(Canvas canvas, Size size) {
    canvas.scale(size.width / 1280, size.height / 628);
    final paint = Paint();
    for (final (rect, kind) in parts) {
      paint.color = switch (kind) {
        'Knob' || 'Slider' => const Color(0xff5ecac0),
        'Button' => const Color(0xffeba967),
        'Label' => const Color(0xffb3bdcc),
        _ => const Color(0xff4a5565),
      };
      if (kind == 'Knob') {
        canvas.drawCircle(rect.center, rect.shortestSide * .42, paint);
      } else {
        canvas.drawRRect(
          RRect.fromRectAndRadius(
            rect.deflate(math.min(3.0, rect.shortestSide * .1)),
            const Radius.circular(10),
          ),
          paint,
        );
      }
    }
  }

  @override
  bool shouldRepaint(_LayoutMiniature oldDelegate) => oldDelegate.parts != parts;
}
