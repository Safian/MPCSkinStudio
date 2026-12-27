// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:material_ui/material_ui.dart';

import '../core/bridge_types.dart';
import '../core/midi_cc_map.dart';
import '../document.dart';
import '../mpc/lan_stub.dart' if (dart.library.io) '../mpc/lan_dialog.dart' as lan;
import '../studio_theme.dart';
import 'studio_chrome.dart';

Future<void> showLivePlayOptionsDialog(BuildContext context, StudioDocument doc) =>
    showDialog<void>(
      context: context,
      builder: (_) => _LivePlayOptionsDialog(doc: doc),
    );

Future<void> showMidiCcDialog(BuildContext context, StudioDocument doc) => showDialog<void>(
  context: context,
  builder: (_) => _MidiCcDialog(doc: doc),
);

class _LivePlayOptionsDialog extends StatefulWidget {
  const _LivePlayOptionsDialog({required this.doc});
  final StudioDocument doc;

  @override
  State<_LivePlayOptionsDialog> createState() => _LivePlayOptionsDialogState();
}

class _LivePlayOptionsDialogState extends State<_LivePlayOptionsDialog> {
  @override
  Widget build(BuildContext context) {
    final doc = widget.doc;
    final caps = lan.activeMpcCapabilities();
    return ListenableBuilder(
      listenable: doc,
      builder: (context, _) {
        final tokens = context.studio;
        final transportHint = switch (doc.liveTransport) {
          LiveControlTransport.auto =>
            'Sends MIDI CC for mapped parameters (even behind MPC popups); '
                'unmapped controls use Touch while SynthyBoy is visible.',
          LiveControlTransport.touch =>
            'Touch injection only (/tmp/xtouch or /tmp/mtouch). Automatically '
                'paused whenever an MPC popup covers SynthyBoy.',
          LiveControlTransport.midi =>
            'MIDI CC only over ALSA/SSH. Works in the background regardless '
                'of which screen is shown on the MPC.',
        };
        return StudioModal(
          title: 'Live Play & MIDI CC',
          titleIcon: Icons.piano_outlined,
          width: 480,
          footer: Row(
            mainAxisAlignment: MainAxisAlignment.end,
            children: [
              TextButton(onPressed: () => Navigator.pop(context), child: const Text('Close')),
            ],
          ),
          child: SingleChildScrollView(
            child: Column(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                SwitchListTile(
                  contentPadding: EdgeInsets.zero,
                  title: const Text('Live MPC control'),
                  subtitle: const Text('Send Play-mode changes to the connected MPC'),
                  value: doc.liveControlEnabled,
                  onChanged: (v) => doc.setLiveControlEnabled(v),
                ),
                SwitchListTile(
                  contentPadding: EdgeInsets.zero,
                  title: const Text('Sync tabs from phone → MPC'),
                  subtitle: const Text(
                    'Tap the MPC bottom tab bar when switching screens in Play mode '
                    '(paused if an MPC popup is open)',
                  ),
                  value: doc.syncTabsToMpc,
                  onChanged: doc.liveControlEnabled ? (v) => doc.setSyncTabsToMpc(v) : null,
                ),
                SizedBox(height: tokens.spaceMd),
                Text('Control transport', style: tokens.bodyStrong),
                SizedBox(height: tokens.spaceSm),
                SegmentedButton<LiveControlTransport>(
                  showSelectedIcon: false,
                  segments: const [
                    ButtonSegment(value: LiveControlTransport.auto, label: Text('Auto')),
                    ButtonSegment(value: LiveControlTransport.touch, label: Text('Touch')),
                    ButtonSegment(value: LiveControlTransport.midi, label: Text('MIDI CC')),
                  ],
                  selected: {doc.liveTransport},
                  onSelectionChanged: (v) => doc.setLiveTransport(v.single),
                ),
                SizedBox(height: tokens.spaceSm),
                Text(transportHint, style: tokens.caption),
                if (lan.lanAvailable) ...[
                  Divider(height: 24, color: tokens.borderSubtle),
                  Row(
                    children: [
                      Expanded(
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Text(
                              'Touch helper: ${caps.touchBinary ?? 'not detected'}',
                              style: tokens.caption,
                            ),
                            const SizedBox(height: 2),
                            Text(
                              'MIDI output: ${doc.customMidiPort ?? caps.midiPort ?? 'not detected'}',
                              style: tokens.caption,
                            ),
                          ],
                        ),
                      ),
                    ],
                  ),
                ],
                SizedBox(height: tokens.spaceMd),
                FilledButton.tonalIcon(
                  onPressed: () => showMidiCcDialog(context, doc),
                  icon: const Icon(Icons.piano_outlined),
                  label: Text('Configure MIDI CC map (${doc.midiCcMap.length} mapped)…'),
                ),
              ],
            ),
          ),
        );
      },
    );
  }
}

class _MidiCcDialog extends StatefulWidget {
  const _MidiCcDialog({required this.doc});
  final StudioDocument doc;

  @override
  State<_MidiCcDialog> createState() => _MidiCcDialogState();
}

class _MidiCcDialogState extends State<_MidiCcDialog> {
  late final TextEditingController _portController = TextEditingController(
    text: widget.doc.customMidiPort ?? '',
  );
  bool _detecting = false;
  String? _statusNote;

  @override
  void dispose() {
    _portController.dispose();
    super.dispose();
  }

  Future<void> _detectPort() async {
    setState(() {
      _detecting = true;
      _statusNote = null;
    });
    try {
      final found = await lan.detectActiveMpcMidiPort();
      if (!mounted) return;
      setState(() {
        _statusNote = found == null
            ? 'No ALSA MIDI output port detected on the connected MPC.'
            : 'Detected MIDI output: $found';
      });
    } finally {
      if (mounted) setState(() => _detecting = false);
    }
  }

  Future<void> _loadPreset() async {
    final preset = MidiCcMap.synthyBoyStarterPreset(widget.doc.parameters);
    if (preset.isEmpty) {
      setState(() => _statusNote = 'No matching SynthyBoy parameters found in the open project.');
      return;
    }
    final merged = widget.doc.midiCcMap.withAll(preset.values);
    await widget.doc.setMidiCcMap(merged);
    if (!mounted) return;
    setState(() => _statusNote = 'Loaded ${preset.length} SynthyBoy starter CCs.');
  }

  Future<void> _editBinding({MidiCcBinding? existing}) async {
    final doc = widget.doc;
    final pageParamIds = <int>{
      for (final node in doc.nodes)
        if (node['previewParameter'] is int) node['previewParameter'] as int,
    };
    final rows = List<Json>.from(doc.parameters);
    rows.sort((a, b) {
      final aPage = pageParamIds.contains(a['index']) ? 0 : 1;
      final bPage = pageParamIds.contains(b['index']) ? 0 : 1;
      if (aPage != bPage) return aPage.compareTo(bPage);
      return (a['index'] as int? ?? 0).compareTo(b['index'] as int? ?? 0);
    });

    var selectedParam = existing?.parameterId ?? (rows.firstOrNull?['index'] as int? ?? 0);
    var channel = existing?.channel ?? 1;
    var cc = existing?.cc ?? 74;
    final ccController = TextEditingController(text: '$cc');
    final paramController = TextEditingController(text: '$selectedParam');

    try {
      final saved = await showDialog<MidiCcBinding>(
        context: context,
        builder: (c) => StatefulBuilder(
          builder: (c, setInner) {
            final tokens = c.studio;
            return StudioModal(
              title: existing == null ? 'Add MIDI CC mapping' : 'Edit MIDI CC mapping',
              titleIcon: Icons.tune,
              width: 420,
              footer: Row(
                mainAxisAlignment: MainAxisAlignment.end,
                children: [
                  TextButton(onPressed: () => Navigator.pop(c), child: const Text('Cancel')),
                  SizedBox(width: tokens.spaceSm),
                  FilledButton(
                    onPressed: () {
                      final parsedId = int.tryParse(paramController.text.trim()) ?? selectedParam;
                      final parsedCc = int.tryParse(ccController.text.trim()) ?? cc;
                      final matchedName = rows
                          .where((r) => r['index'] == parsedId)
                          .firstOrNull?['name']
                          ?.toString();
                      Navigator.pop(
                        c,
                        MidiCcBinding(
                          parameterId: parsedId < 0 ? 0 : parsedId,
                          channel: channel.clamp(1, 16),
                          cc: parsedCc.clamp(0, 127),
                          label: matchedName ?? existing?.label,
                        ),
                      );
                    },
                    child: const Text('Save'),
                  ),
                ],
              ),
              child: SingleChildScrollView(
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    if (rows.isNotEmpty)
                      DropdownButtonFormField<int>(
                        initialValue: rows.any((r) => r['index'] == selectedParam)
                            ? selectedParam
                            : null,
                        isExpanded: true,
                        decoration: const InputDecoration(labelText: 'Parameter'),
                        items: [
                          for (final r in rows)
                            if (r['index'] is int)
                              DropdownMenuItem<int>(
                                value: r['index'] as int,
                                child: Text(
                                  '${pageParamIds.contains(r['index']) ? '★ ' : ''}'
                                  '#${r['index']} ${r['name'] ?? 'Parameter'}',
                                  overflow: TextOverflow.ellipsis,
                                ),
                              ),
                        ],
                        onChanged: (v) {
                          if (v == null) return;
                          setInner(() {
                            selectedParam = v;
                            paramController.text = '$v';
                          });
                        },
                      )
                    else
                      TextField(
                        controller: paramController,
                        keyboardType: TextInputType.number,
                        decoration: const InputDecoration(labelText: 'Parameter ID'),
                        onChanged: (v) => selectedParam = int.tryParse(v.trim()) ?? selectedParam,
                      ),
                    SizedBox(height: tokens.spaceMd),
                    Row(
                      children: [
                        Expanded(
                          child: DropdownButtonFormField<int>(
                            initialValue: channel,
                            decoration: const InputDecoration(labelText: 'MIDI Channel'),
                            items: [
                              for (var ch = 1; ch <= 16; ch++)
                                DropdownMenuItem(value: ch, child: Text('Ch $ch')),
                            ],
                            onChanged: (v) {
                              if (v != null) setInner(() => channel = v);
                            },
                          ),
                        ),
                        SizedBox(width: tokens.spaceMd),
                        Expanded(
                          child: TextField(
                            controller: ccController,
                            keyboardType: TextInputType.number,
                            decoration: const InputDecoration(labelText: 'CC (0–127)'),
                            onChanged: (v) {
                              final parsed = int.tryParse(v.trim());
                              if (parsed != null) cc = parsed.clamp(0, 127);
                            },
                          ),
                        ),
                      ],
                    ),
                  ],
                ),
              ),
            );
          },
        ),
      );
      if (saved != null) {
        await doc.setMidiCcMap(doc.midiCcMap.withBinding(saved));
      }
    } finally {
      ccController.dispose();
      paramController.dispose();
    }
  }

  @override
  Widget build(BuildContext context) {
    final doc = widget.doc;
    final caps = lan.activeMpcCapabilities();
    return ListenableBuilder(
      listenable: doc,
      builder: (context, _) {
        final theme = Theme.of(context);
        final bindings = doc.midiCcMap.values.toList()
          ..sort((a, b) => a.parameterId.compareTo(b.parameterId));
        return StudioModal(
          title: 'MIDI CC Map',
          titleIcon: Icons.tune,
          width: 540,
          height: 480,
          footer: Row(
            children: [
              if (bindings.isNotEmpty)
                TextButton(
                  onPressed: () => doc.setMidiCcMap(const MidiCcMap({})),
                  child: const Text('Clear all'),
                ),
              const Spacer(),
              TextButton(onPressed: () => Navigator.pop(context), child: const Text('Close')),
            ],
          ),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
                if (lan.lanAvailable) ...[
                  Row(
                    children: [
                      Expanded(
                        child: Text(
                          'MPC ALSA output: ${caps.midiPort ?? 'not detected'}',
                          style: theme.textTheme.bodySmall,
                        ),
                      ),
                      TextButton.icon(
                        onPressed: _detecting ? null : _detectPort,
                        icon: _detecting
                            ? const SizedBox(
                                width: 14,
                                height: 14,
                                child: CircularProgressIndicator(strokeWidth: 2),
                              )
                            : const Icon(Icons.refresh, size: 16),
                        label: const Text('Detect'),
                      ),
                    ],
                  ),
                  const SizedBox(height: 6),
                  Row(
                    children: [
                      Expanded(
                        child: TextField(
                          controller: _portController,
                          decoration: const InputDecoration(
                            isDense: true,
                            labelText: 'Custom ALSA MIDI port (optional)',
                            hintText: 'e.g. hw:1,0 or /dev/snd/midiC0D0',
                          ),
                          onSubmitted: (v) => doc.setCustomMidiPort(v),
                        ),
                      ),
                      const SizedBox(width: 8),
                      TextButton(
                        onPressed: () => doc.setCustomMidiPort(_portController.text),
                        child: const Text('Apply'),
                      ),
                    ],
                  ),
                  const Divider(height: 20),
                ],
                Wrap(
                  spacing: 8,
                  runSpacing: 8,
                  children: [
                    FilledButton.tonalIcon(
                      onPressed: _loadPreset,
                      icon: const Icon(Icons.auto_fix_high, size: 18),
                      label: const Text('Load SynthyBoy CCs'),
                    ),
                    FilledButton.icon(
                      onPressed: () => _editBinding(),
                      icon: const Icon(Icons.add, size: 18),
                      label: const Text('Add mapping'),
                    ),
                  ],
                ),
                if (_statusNote != null) ...[
                  const SizedBox(height: 8),
                  Text(
                    _statusNote!,
                    style: theme.textTheme.bodySmall?.copyWith(color: theme.colorScheme.primary),
                  ),
                ],
                const SizedBox(height: 10),
                Expanded(
                  child: bindings.isEmpty
                      ? Center(
                          child: Padding(
                            padding: const EdgeInsets.all(16),
                            child: Text(
                              'No MIDI CC bindings yet.\n\n'
                              'Mapped controls send MIDI CC over SSH/ALSA even when SynthyBoy '
                              'is in the background or covered by an MPC popup.',
                              textAlign: TextAlign.center,
                              style: theme.textTheme.bodyMedium?.copyWith(
                                color: theme.colorScheme.onSurfaceVariant,
                              ),
                            ),
                          ),
                        )
                      : ListView.separated(
                          itemCount: bindings.length,
                          separatorBuilder: (_, _) => const Divider(height: 1),
                          itemBuilder: (context, i) {
                            final b = bindings[i];
                            final paramRow = doc.parameters
                                .where((r) => r['index'] == b.parameterId)
                                .firstOrNull;
                            final title =
                                paramRow?['name']?.toString() ??
                                b.label ??
                                'Parameter #${b.parameterId}';
                            return ListTile(
                              dense: true,
                              contentPadding: const EdgeInsets.symmetric(horizontal: 4),
                              title: Text(title, maxLines: 1, overflow: TextOverflow.ellipsis),
                              subtitle: Text('P${b.parameterId} · Ch ${b.channel} · CC ${b.cc}'),
                              trailing: Row(
                                mainAxisSize: MainAxisSize.min,
                                children: [
                                  IconButton(
                                    tooltip: 'Edit',
                                    icon: const Icon(Icons.edit_outlined, size: 18),
                                    onPressed: () => _editBinding(existing: b),
                                  ),
                                  IconButton(
                                    tooltip: 'Delete',
                                    icon: const Icon(Icons.delete_outline, size: 18),
                                    onPressed: () => doc.setMidiCcMap(
                                      doc.midiCcMap.withoutBinding(b.parameterId),
                                    ),
                                  ),
                                ],
                              ),
                            );
                          },
                        ),
                ),
              ],
            ),
          );
      },
    );
  }
}
