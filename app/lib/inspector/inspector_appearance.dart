// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
part of '../inspector_panel.dart';

extension _InspectorAppearance on Inspector {
  Widget _accents(BuildContext context, Json node) {
    final colours = Theme.of(context).colorScheme;
    final image = node['type'] == 'Image';
    final data = node['data'] as Json?;
    final current = image ? (data?['colour']) : (data?['textStyle'] as Json?)?['colour'];
    const swatches = ['ffff9852', 'ff62decd', 'ffe1cc7d', 'ffab9aff', 'ffff7b99', 'ff84bdf9'];
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text('Accent colour', style: TextStyle(color: colours.onSurfaceVariant, fontSize: 14)),
        Wrap(
          children: [
            for (final colour in swatches)
              IconButton(
                tooltip: '#${colour.substring(2).toUpperCase()}',
                constraints: const BoxConstraints.tightFor(width: 40, height: 44),
                padding: const EdgeInsets.all(3),
                onPressed: doc.busy
                    ? null
                    : () => doc.editProperty(node, {
                        'op': image ? 'setElementColour' : 'setLabelColourValue',
                        'colour': colour,
                      }),
                icon: Container(
                  width: 32,
                  height: 32,
                  padding: const EdgeInsets.all(2),
                  decoration: BoxDecoration(
                    shape: BoxShape.circle,
                    border: Border.all(
                      color: current?.toString().toLowerCase() == colour
                          ? colours.onSurface
                          : Colors.transparent,
                      width: 2,
                    ),
                  ),
                  child: DecoratedBox(
                    decoration: BoxDecoration(shape: BoxShape.circle, color: skinColor(colour)),
                  ),
                ),
              ),
          ],
        ),
      ],
    );
  }

  Widget _input(
    String label,
    String initial,
    ValueChanged<String> save, {
    String? Function(String)? validate,
    Widget? prefix,
    bool numeric = false,
  }) => Padding(
    padding: const EdgeInsets.symmetric(vertical: 6),
    child: PropertyInput(
      key: ValueKey((label, initial, doc.inspection?['revision'])),
      label: label,
      initial: initial,
      save: save,
      validate: validate,
      prefix: prefix,
      numeric: numeric,
      enabled: !doc.busy && !doc.livePreview,
    ),
  );

  Widget _colour(BuildContext context, String label, Object? current, ValueChanged<String> save) {
    final initial = current == '0' ? '00000000' : current?.toString().toUpperCase() ?? '00000000';
    return _input(
      '$label (ARGB)',
      initial,
      (value) {
        final hex = value.replaceFirst('#', '');
        save(hex.length == 6 ? 'ff$hex' : hex);
      },
      validate: (v) => RegExp(r'^#?[0-9a-fA-F]{6}([0-9a-fA-F]{2})?$').hasMatch(v)
          ? null
          : 'Enter 6 or 8 hex digits',
      prefix: IconButton(
        tooltip: 'Choose colour and opacity',
        icon: Container(
          width: 24,
          height: 24,
          decoration: BoxDecoration(
            color: skinColor(initial),
            border: Border.all(color: Theme.of(context).colorScheme.outlineVariant),
            borderRadius: BorderRadius.circular(5),
          ),
        ),
        onPressed: doc.busy || doc.livePreview
            ? null
            : () async {
                final current = doc.projection;
                final value = await showDialog<String>(
                  context: context,
                  builder: (_) => InspectorColour(title: label, initial: initial),
                );
                if (value != null && context.mounted && current == doc.projection) save(value);
              },
      ),
    );
  }

  Widget _artwork(BuildContext context, Json? node, Json data, {String? property}) {
    final image = data[property ?? 'image']?.toString() ?? '';
    final projection = doc.projection;
    final enabled =
        !doc.busy && !doc.livePreview && (node != null || projection?['editablePage'] == true);

    Future<void> pickImage() async {
      try {
        final picked = await FilePicker.platform.pickFiles(
          type: FileType.custom,
          allowedExtensions: ['png'],
          withData: true,
        );
        final file = picked?.files.single;
        if (file == null || !context.mounted || doc.projection != projection) {
          return;
        }
        final path = isDesktop ? file.path : null;
        if (path == null && file.bytes == null) {
          throw const BridgeException('Unable to read this PNG.');
        }
        if (node == null) {
          await doc.setScreenBackground(
            imagePath: path,
            imageBytes: path == null ? file.bytes : null,
          );
        } else {
          await doc.editProperty(node, {
            'op': 'setElementImage',
            if (property != null) 'property': property,
            if (path != null) 'path': path else 'bytes': file.bytes,
          });
        }
      } catch (error) {
        if (context.mounted) doc.reportError(error);
      }
    }

    Future<void> clearImage() async {
      if (node == null) {
        await doc.setScreenBackground(clearImage: true);
      } else {
        await doc.editProperty(node, {
          'op': 'setElementImage',
          if (property != null) 'property': property,
          'clear': true,
        });
      }
    }

    if (node == null && property == null) {
      return _ScreenBackgroundSection(
        key: ValueKey((doc.screen?['tab'], doc.screen?['screen'], image.isNotEmpty)),
        assetRoot: projection?['assetRoot'] as String?,
        image: image,
        enabled: enabled,
        canRemove: image.isNotEmpty && !doc.binding.reference && !doc.generic,
        colourEditor: projection?['editablePage'] == true
            ? _colour(
                context,
                'Colour',
                data['colour'],
                (colour) => doc.setScreenBackground(colour: colour),
              )
            : null,
        onPickImage: pickImage,
        onClearImage: clearImage,
      );
    }

    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        _section(
          context,
          property != null ? displayName(property) : 'Picture and background',
        ),
        if (property == null)
          _colour(
            context,
            'Colour',
            data['colour'],
            (colour) => doc.editProperty(node!, {'op': 'setElementColour', 'colour': colour}),
          ),
        if (image.isNotEmpty) ...[
          SizedBox(height: 80, child: assetImage(projection!['assetRoot'] as String, image)),
          Text(p.basename(image), maxLines: 1, overflow: TextOverflow.ellipsis),
        ],
        Row(
          children: [
            Expanded(
              child: OutlinedButton.icon(
                icon: const Icon(Icons.image_outlined, size: 18),
                label: Text(image.isEmpty ? 'Add image' : 'Replace image'),
                onPressed: !enabled ? null : pickImage,
              ),
            ),
            if (image.isNotEmpty && !doc.binding.reference && !doc.generic)
              IconButton(
                tooltip: 'Remove picture',
                icon: const Icon(Icons.close),
                onPressed: !enabled ? null : clearImage,
              ),
          ],
        ),
      ],
    );
  }

  List<Widget> _nativeAppearance(BuildContext context, Json node) {
    final data = node['data'] as Json?;
    if (data == null || doc.generic || doc.binding.reference || node['type'] == 'Image') return [];
    return [
      for (final key in nativeColourKeys)
        if (data[key] is String)
          _colour(
            context,
            displayName(key),
            data[key],
            (value) => doc.editProperty(node, {
              'op': 'setElementColour',
              'property': key,
              'colour': value,
            }),
          ),
      for (final key in nativeImageKeys)
        if (data[key] is String) _artwork(context, node, data, property: key),
    ];
  }

  Widget _textPosition(Json node, Object? justification) {
    final (horizontal, vertical) = nativeLabelPosition(justification);
    final enabled =
        !doc.busy &&
        !doc.livePreview &&
        !doc.lockedLayers.contains(node['id']) &&
        !doc.lockedLayers.contains("root/${node['topIndex']}");
    void change(String x, String y) {
      doc.editProperty(node, {'op': 'setLabelAlignment', 'justification': '$x $y'});
    }

    Widget axis(
      String label,
      String selected,
      List<(String, String, IconData)> options,
      ValueChanged<String> apply,
    ) => Row(
      children: [
        Expanded(child: Text(label)),
        for (final (name, value, icon) in options)
          IconButton(
            tooltip: name,
            icon: Icon(icon, size: 19),
            isSelected: value == selected,
            onPressed: enabled
                ? () {
                    if (value != selected) apply(value);
                  }
                : null,
          ),
      ],
    );

    return Column(
      children: [
        axis('Horizontal align', horizontal, const [
          ('Left', 'left', Icons.format_align_left),
          ('Centre horizontally', 'horizontallyCentred', Icons.format_align_center),
          ('Right', 'right', Icons.format_align_right),
        ], (value) => change(value, vertical)),
        axis('Vertical align', vertical, const [
          ('Top', 'top', Icons.vertical_align_top),
          ('Centre vertically', 'verticallyCentred', Icons.vertical_align_center),
          ('Bottom', 'bottom', Icons.vertical_align_bottom),
        ], (value) => change(horizontal, value)),
      ],
    );
  }

  Widget _typography(BuildContext context, Json node, Json data) {
    final style = data['textStyle'] as Json?;
    final font = style?['font'] as Json?;
    void change({String? name, String? weight, double? height}) {
      doc.editProperty(node, {
        'op': 'setLabelFont',
        'name': name ?? font?['name'],
        'style': weight ?? font?['style'],
        'height': height ?? font?['height'],
        'heightIsDouble': true,
      });
    }

    Widget menu(String label, String value, List<String> options, ValueChanged<String> apply) =>
        InputDecorator(
          decoration: InputDecoration(labelText: label, isDense: true),
          child: DropdownButtonHideUnderline(
            child: DropdownButton<String>(
              value: value,
              isExpanded: true,
              isDense: true,
              items: [
                for (final item in {value, ...options})
                  DropdownMenuItem(
                    value: item,
                    child: Text(item, overflow: TextOverflow.ellipsis),
                  ),
              ],
              onChanged: doc.busy || doc.livePreview
                  ? null
                  : (v) {
                      if (v != null) apply(v);
                    },
            ),
          ),
        );
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (node['type'] == 'Label' && data.containsKey('text') && data['type'] == 'Text')
          _input(
            'Text',
            data['text'].toString(),
            (v) => doc.editProperty(node, {'op': 'setLabelText', 'text': v}),
            validate: (v) => v.length <= 256 ? null : 'Maximum 256 characters',
          ),
        if (font != null &&
            font['name'] is String &&
            font['style'] is String &&
            font['height'] is num) ...[
          const SizedBox(height: 8),
          menu('Font', font['name'] as String, fontNames, (v) => change(name: v)),
          const SizedBox(height: 8),
          Row(
            children: [
              Expanded(
                flex: 3,
                child: menu('Style', font['style'] as String, fontStyles, (v) => change(weight: v)),
              ),
              const SizedBox(width: 10),
              Expanded(
                flex: 2,
                child: _input(
                  'Font size',
                  font['height'].toString(),
                  (v) => change(height: double.parse(v)),
                  numeric: true,
                  validate: (v) {
                    final n = double.tryParse(v);
                    return n != null && n >= 1 && n <= 256 ? null : '1–256';
                  },
                ),
              ),
            ],
          ),
        ],
        if (node['type'] == 'Label' && style?['justification'] is String)
          _textPosition(node, style!['justification']),
        if (style != null)
          _colour(
            context,
            'Text colour',
            style['colour'],
            (v) => doc.editProperty(node, {'op': 'setLabelColourValue', 'colour': v}),
          ),
        if (node['type'] == 'Label' && (doc.binding.reference || doc.activeProject != null))
          OutlinedButton(
            onPressed: doc.busy || doc.livePreview
                ? null
                : () async {
                    final project = doc.activeProject;
                    final current = doc.projection;
                    try {
                      final roles = doc.binding.reference
                          ? doc.activeRoles
                          : (await doc.bridge.call('projectThemeGet', {'skin': project!['path']})
                                    as Json)['colors']
                                as Json;
                      if (!context.mounted || current != doc.projection) return;
                      if (roles.isEmpty) {
                        final colour = await showDialog<String>(
                          context: context,
                          builder: (_) => InspectorColour(
                            title: 'Text colour',
                            initial: style?['colour']?.toString() ?? 'FF000000',
                          ),
                        );
                        if (colour == null ||
                            !context.mounted ||
                            current != doc.projection ||
                            project != doc.activeProject) {
                          return;
                        }
                        await doc.editProperty(node, {
                          'op': 'setLabelColourValue',
                          'colour': colour,
                        });
                        return;
                      }
                      final role = await showDialog<String>(
                        context: context,
                        builder: (_) => ColourPicker(roles: roles),
                      );
                      if (role == null ||
                          current != doc.projection ||
                          project != doc.activeProject) {
                        return;
                      }
                      await doc.editProperty(
                        node,
                        doc.binding.reference
                            ? {'op': 'setLabelColour', 'role': role}
                            : {
                                'op': 'setLabelColourValue',
                                'colour': 'ff${(roles[role] as String).substring(1)}',
                              },
                      );
                    } catch (e) {
                      if (context.mounted) doc.reportError(e);
                    }
                  },
            child: Text(doc.binding.reference ? 'Set colour role' : 'Apply theme colour'),
          ),
      ],
    );
  }
}

class _ScreenBackgroundSection extends StatefulWidget {
  const _ScreenBackgroundSection({
    super.key,
    required this.assetRoot,
    required this.image,
    required this.enabled,
    required this.canRemove,
    required this.colourEditor,
    required this.onPickImage,
    required this.onClearImage,
  });

  final String? assetRoot;
  final String image;
  final bool enabled;
  final bool canRemove;
  final Widget? colourEditor;
  final Future<void> Function() onPickImage;
  final Future<void> Function() onClearImage;

  @override
  State<_ScreenBackgroundSection> createState() => _ScreenBackgroundSectionState();
}

class _ScreenBackgroundSectionState extends State<_ScreenBackgroundSection> {
  late bool _useImage = widget.image.isNotEmpty;

  @override
  void didUpdateWidget(_ScreenBackgroundSection oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (oldWidget.image.isEmpty && widget.image.isNotEmpty) {
      _useImage = true;
    }
  }

  void _openFullImage(BuildContext context) {
    final root = widget.assetRoot;
    if (root == null || widget.image.isEmpty) return;
    final tokens = context.studio;
    showDialog<void>(
      context: context,
      builder: (_) => StudioModal(
        title: p.basename(widget.image),
        titleIcon: Icons.image_outlined,
        width: 720,
        height: 520,
        child: Container(
          decoration: BoxDecoration(
            color: tokens.canvasBg,
            borderRadius: BorderRadius.circular(tokens.radiusMd),
            border: Border.all(color: tokens.borderSubtle),
          ),
          clipBehavior: Clip.antiAlias,
          child: InteractiveViewer(
            minScale: 0.5,
            maxScale: 5.0,
            child: Center(child: assetImage(root, widget.image)),
          ),
        ),
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final hasImage = widget.image.isNotEmpty && widget.assetRoot != null;

    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Row(
          children: [
            Expanded(child: Text('Background', style: tokens.bodyStrong)),
            Text(
              'Image',
              style: tokens.caption.copyWith(color: tokens.textSecondary),
            ),
            const SizedBox(width: 6),
            Switch.adaptive(
              activeTrackColor: context.studio.accent,
              value: _useImage,
              onChanged: (value) => setState(() => _useImage = value),
            ),
          ],
        ),
        const SizedBox(height: 6),
        if (!_useImage) ...[
          if (widget.colourEditor != null)
            widget.colourEditor!
          else
            Text(
              'Background colour is fixed on this screen.',
              style: tokens.caption.copyWith(color: tokens.textMuted),
            ),
        ] else ...[
          if (hasImage) ...[
            Container(
              padding: EdgeInsets.all(tokens.spaceSm),
              decoration: BoxDecoration(
                color: tokens.surface2,
                borderRadius: BorderRadius.circular(tokens.radiusMd),
                border: Border.all(color: tokens.borderSubtle),
              ),
              child: Row(
                children: [
                  ClipRRect(
                    borderRadius: BorderRadius.circular(tokens.radiusSm),
                    child: SizedBox(
                      width: 44,
                      height: 44,
                      child: ColoredBox(
                        color: tokens.canvasBg,
                        child: assetImage(widget.assetRoot!, widget.image),
                      ),
                    ),
                  ),
                  SizedBox(width: tokens.spaceSm),
                  Expanded(
                    child: Text(
                      p.basename(widget.image),
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                      style: tokens.bodyStrong,
                    ),
                  ),
                  IconButton(
                    tooltip: 'View full size',
                    visualDensity: VisualDensity.compact,
                    icon: Icon(Icons.open_in_full_rounded, size: 18, color: tokens.accent),
                    onPressed: () => _openFullImage(context),
                  ),
                  if (widget.canRemove)
                    IconButton(
                      tooltip: 'Remove background image',
                      visualDensity: VisualDensity.compact,
                      icon: Icon(Icons.close, size: 18, color: tokens.textSecondary),
                      onPressed: widget.enabled ? widget.onClearImage : null,
                    ),
                ],
              ),
            ),
            const SizedBox(height: 8),
          ],
          OutlinedButton.icon(
            icon: const Icon(Icons.image_outlined, size: 18),
            label: Text(widget.image.isEmpty ? 'Add background image' : 'Replace background image'),
            onPressed: widget.enabled ? widget.onPickImage : null,
          ),
        ],
      ],
    );
  }
}
