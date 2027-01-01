// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../core/wav_processor.dart';
import '../mpc/mpc_remote_models.dart';
import '../mpc/mpc_remote_stub.dart'
    if (dart.library.io) '../mpc/mpc_remote_projects.dart'
    as remote_mpc;
import '../studio_theme.dart';
import '../widgets/studio_chrome.dart';

Future<BatchRunProgress?> showSampleBatchProcessDialog(
  BuildContext context, {
  required String endpoint,
  required String projectName,
  required List<MpcRemoteSample> samples,
}) => showDialog<BatchRunProgress>(
  context: context,
  barrierDismissible: false,
  builder: (_) => _SampleBatchDialog(
    endpoint: endpoint,
    projectName: projectName,
    samples: samples,
  ),
);

class _SampleBatchDialog extends StatefulWidget {
  const _SampleBatchDialog({
    required this.endpoint,
    required this.projectName,
    required this.samples,
  });

  final String endpoint;
  final String projectName;
  final List<MpcRemoteSample> samples;

  @override
  State<_SampleBatchDialog> createState() => _SampleBatchDialogState();
}

class _SampleBatchDialogState extends State<_SampleBatchDialog> {
  // Normalize
  bool _enableNormalize = true;
  double _targetDb = 0.0;
  bool _removeDcOffset = false;
  final TextEditingController _customDbController = TextEditingController(text: '0.0');

  // Set BPM
  bool _enableBpm = false;
  bool _autoDetectBpm = false;
  final TextEditingController _bpmController = TextEditingController(text: '120');

  // Set Root Note
  bool _enableRootNote = false;
  bool _autoDetectKey = false;
  int _notePitchClass = 0; // C
  int _noteOctave = 3; // C3 = MIDI 60 (Akai MPC convention)
  String _keyScale = ''; // '', 'major', or 'minor'

  // Gain
  bool _enableGain = false;
  double _gainDb = 0.0;

  // Reverse
  bool _enableReverse = false;

  // Execution state
  bool _running = false;
  bool _finished = false;
  String? _runError;
  BatchCancelToken? _cancelToken;
  BatchRunProgress? _progress;

  static const _peakPresets = [0.0, -0.1, -0.3, -1.0, -3.0];
  static const _noteNames = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];

  @override
  void dispose() {
    _customDbController.dispose();
    _bpmController.dispose();
    super.dispose();
  }

  int get _selectedMidiNote => ((_noteOctave + 2) * 12 + _notePitchClass).clamp(0, 127);

  bool get _hasAnyOp =>
      _enableNormalize || _enableBpm || _enableRootNote || _enableGain || _enableReverse;

  List<SampleProcessOp> _buildOps() {
    final ops = <SampleProcessOp>[];
    if (_enableNormalize) {
      final parsed = double.tryParse(_customDbController.text.trim().replaceAll(',', '.'));
      final db = (parsed ?? _targetDb).clamp(-48.0, 0.0).toDouble();
      ops.add(NormalizeOp(targetDb: db, removeDcOffset: _removeDcOffset));
    }
    if (_enableGain) {
      ops.add(GainOp(gainDb: _gainDb));
    }
    if (_enableReverse) {
      ops.add(const ReverseOp());
    }
    if (_enableBpm) {
      if (_autoDetectBpm) {
        ops.add(const AutoDetectBpmOp());
      } else {
        final parsedBpm = double.tryParse(_bpmController.text.trim().replaceAll(',', '.'));
        final bpm = (parsedBpm ?? 120.0).clamp(20.0, 300.0).toDouble();
        ops.add(SetBpmOp(bpm: bpm));
      }
    }
    if (_enableRootNote) {
      if (_autoDetectKey) {
        ops.add(const AutoDetectKeyOp());
      } else {
        ops.add(SetRootNoteOp(midiNote: _selectedMidiNote));
        if (_keyScale.isNotEmpty) {
          ops.add(SetKeyLabelOp(keyLabel: '${_noteNames[_notePitchClass]} $_keyScale'));
        }
      }
    }
    return ops;
  }

  Future<void> _start() async {
    if (_running || !_hasAnyOp) return;
    final ops = _buildOps();
    final token = BatchCancelToken();
    setState(() {
      _running = true;
      _finished = false;
      _runError = null;
      _cancelToken = token;
      _progress = BatchRunProgress(
        total: widget.samples.length,
        completed: 0,
        succeeded: 0,
        skipped: 0,
        failed: 0,
        currentFile: widget.samples.isNotEmpty ? widget.samples.first.name : null,
        outcomes: const {},
      );
    });

    try {
      final result = await remote_mpc.batchProcessSamples(
        endpoint: widget.endpoint,
        samples: widget.samples,
        ops: ops,
        cancelToken: token,
        onProgress: (p) {
          if (mounted) {
            setState(() => _progress = p);
          }
        },
      );
      if (!mounted) return;
      setState(() {
        _progress = result;
        _running = false;
        _finished = true;
      });
    } catch (error) {
      if (!mounted) return;
      setState(() {
        _runError = error.toString();
        _running = false;
        _finished = true;
      });
    }
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final inRunView = _running || _finished;

    return StudioModal(
      title: inRunView
          ? 'Processing ${widget.samples.length} samples'
          : 'Batch Process (${widget.samples.length} WAVs)',
      titleIcon: Icons.tune,
      width: 560,
      canClose: !_running,
      onClose: () => Navigator.of(context).pop(_progress),
      footer: _buildFooter(tokens, inRunView),
      child: inRunView ? _buildProgressBody(tokens) : _buildConfigBody(tokens),
    );
  }

  Widget _buildFooter(StudioTokens tokens, bool inRunView) {
    if (!inRunView) {
      return Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          TextButton(
            onPressed: () => Navigator.of(context).pop(),
            child: const Text('Cancel'),
          ),
          SizedBox(width: tokens.spaceSm),
          FilledButton.icon(
            onPressed: _hasAnyOp ? () => unawaited(_start()) : null,
            icon: const Icon(Icons.play_arrow_rounded, size: 18),
            label: Text('Process ${widget.samples.length} samples'),
          ),
        ],
      );
    }

    if (_running) {
      return Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          OutlinedButton.icon(
            onPressed: () => _cancelToken?.cancel(),
            icon: const Icon(Icons.stop_rounded, size: 18),
            label: const Text('Stop after current'),
          ),
        ],
      );
    }

    return Row(
      mainAxisAlignment: MainAxisAlignment.end,
      children: [
        FilledButton(
          onPressed: () => Navigator.of(context).pop(_progress),
          child: const Text('Done'),
        ),
      ],
    );
  }

  Widget _buildConfigBody(StudioTokens tokens) {
    return SingleChildScrollView(
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Container(
            padding: EdgeInsets.all(tokens.spaceMd),
            decoration: BoxDecoration(
              color: tokens.surface2,
              borderRadius: BorderRadius.circular(tokens.radiusMd),
              border: Border.all(color: tokens.borderSubtle),
            ),
            child: Row(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Icon(Icons.info_outline, size: 16, color: tokens.accent),
                SizedBox(width: tokens.spaceSm),
                Expanded(
                  child: Text(
                    'Selected WAVs in "${widget.projectName}" are updated atomically on the MPC. '
                    'Reload the project on your MPC afterwards to hear the changes.',
                    style: tokens.caption,
                  ),
                ),
              ],
            ),
          ),
          SizedBox(height: tokens.spaceMd),
          _OpCard(
            title: 'Normalize',
            subtitle: 'Scale peak level to a target dBFS (linked stereo)',
            enabled: _enableNormalize,
            onToggle: (v) => setState(() => _enableNormalize = v),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Wrap(
                  spacing: tokens.spaceXs,
                  runSpacing: tokens.spaceXs,
                  crossAxisAlignment: WrapCrossAlignment.center,
                  children: [
                    for (final preset in _peakPresets)
                      ChoiceChip(
                        label: Text('${preset.toStringAsFixed(1)} dB'),
                        selected: (_targetDb - preset).abs() < 0.01,
                        onSelected: (_) {
                          setState(() {
                            _targetDb = preset;
                            _customDbController.text = preset.toStringAsFixed(1);
                          });
                        },
                      ),
                    SizedBox(
                      width: 92,
                      child: TextField(
                        controller: _customDbController,
                        keyboardType: const TextInputType.numberWithOptions(
                          decimal: true,
                          signed: true,
                        ),
                        decoration: const InputDecoration(
                          isDense: true,
                          suffixText: 'dB',
                          border: OutlineInputBorder(),
                          contentPadding: EdgeInsets.symmetric(horizontal: 8, vertical: 8),
                        ),
                        onChanged: (value) {
                          final v = double.tryParse(value.trim().replaceAll(',', '.'));
                          if (v != null) {
                            setState(() => _targetDb = v.clamp(-48.0, 0.0));
                          }
                        },
                      ),
                    ),
                  ],
                ),
                SizedBox(height: tokens.spaceXs),
                CheckboxListTile(
                  dense: true,
                  contentPadding: EdgeInsets.zero,
                  controlAffinity: ListTileControlAffinity.leading,
                  title: Text('Remove DC offset', style: tokens.body),
                  value: _removeDcOffset,
                  onChanged: (v) => setState(() => _removeDcOffset = v ?? false),
                ),
              ],
            ),
          ),
          SizedBox(height: tokens.spaceSm),
          _OpCard(
            title: 'Set BPM / Tempo',
            subtitle: 'Write tempo metadata (ACID + LIST/INFO TBPM) into each WAV',
            enabled: _enableBpm,
            onToggle: (v) => setState(() => _enableBpm = v),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Wrap(
                  spacing: tokens.spaceXs,
                  runSpacing: tokens.spaceXs,
                  children: [
                    ChoiceChip(
                      label: const Text('Manual'),
                      selected: !_autoDetectBpm,
                      onSelected: (_) => setState(() => _autoDetectBpm = false),
                    ),
                    ChoiceChip(
                      label: const Text('Auto-detect BPM per file'),
                      selected: _autoDetectBpm,
                      onSelected: (_) => setState(() => _autoDetectBpm = true),
                    ),
                  ],
                ),
                SizedBox(height: tokens.spaceSm),
                if (_autoDetectBpm)
                  Text(
                    'Analyzes each WAV individually (65–180 BPM) and writes ACID + TBPM metadata.',
                    style: tokens.caption,
                  )
                else
                  Row(
                    children: [
                      SizedBox(
                        width: 120,
                        child: TextField(
                          controller: _bpmController,
                          keyboardType: const TextInputType.numberWithOptions(decimal: true),
                          decoration: const InputDecoration(
                            isDense: true,
                            labelText: 'BPM (20–300)',
                            border: OutlineInputBorder(),
                            contentPadding: EdgeInsets.symmetric(horizontal: 10, vertical: 10),
                          ),
                        ),
                      ),
                      SizedBox(width: tokens.spaceMd),
                      Text('Time signature: 4/4', style: tokens.caption),
                    ],
                  ),
              ],
            ),
          ),
          SizedBox(height: tokens.spaceSm),
          _OpCard(
            title: 'Set Root Note / Key',
            subtitle: 'Write MIDI unity note (SMPL/ACID + LIST/INFO IKEY, Akai C3 = 60)',
            enabled: _enableRootNote,
            onToggle: (v) => setState(() => _enableRootNote = v),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Wrap(
                  spacing: tokens.spaceXs,
                  runSpacing: tokens.spaceXs,
                  children: [
                    ChoiceChip(
                      label: const Text('Manual'),
                      selected: !_autoDetectKey,
                      onSelected: (_) => setState(() => _autoDetectKey = false),
                    ),
                    ChoiceChip(
                      label: const Text('Auto-detect Key / Root Note'),
                      selected: _autoDetectKey,
                      onSelected: (_) => setState(() => _autoDetectKey = true),
                    ),
                  ],
                ),
                SizedBox(height: tokens.spaceSm),
                if (_autoDetectKey)
                  Text(
                    'Detects musical key (major/minor) per WAV and writes SMPL, ACID, and IKEY.',
                    style: tokens.caption,
                  )
                else
                  Wrap(
                    spacing: tokens.spaceMd,
                    runSpacing: tokens.spaceXs,
                    crossAxisAlignment: WrapCrossAlignment.center,
                    children: [
                      DropdownButton<int>(
                        value: _notePitchClass,
                        items: [
                          for (var i = 0; i < _noteNames.length; i++)
                            DropdownMenuItem(value: i, child: Text(_noteNames[i])),
                        ],
                        onChanged: (v) {
                          if (v != null) setState(() => _notePitchClass = v);
                        },
                      ),
                      DropdownButton<int>(
                        value: _noteOctave,
                        items: [
                          for (var oct = -2; oct <= 8; oct++)
                            DropdownMenuItem(value: oct, child: Text('Octave $oct')),
                        ],
                        onChanged: (v) {
                          if (v != null) setState(() => _noteOctave = v);
                        },
                      ),
                      DropdownButton<String>(
                        value: _keyScale,
                        items: const [
                          DropdownMenuItem(value: '', child: Text('Note only')),
                          DropdownMenuItem(value: 'major', child: Text('Major')),
                          DropdownMenuItem(value: 'minor', child: Text('Minor')),
                        ],
                        onChanged: (v) {
                          if (v != null) setState(() => _keyScale = v);
                        },
                      ),
                      Text(
                        _keyScale.isEmpty
                            ? midiNoteLabel(_selectedMidiNote)
                            : '${_noteNames[_notePitchClass]} $_keyScale · '
                                '${midiNoteLabel(_selectedMidiNote)}',
                        style: tokens.bodyStrong.copyWith(color: tokens.accent),
                      ),
                    ],
                  ),
              ],
            ),
          ),
          SizedBox(height: tokens.spaceSm),
          _OpCard(
            title: 'Gain',
            subtitle: 'Apply fixed gain adjustment before clipping at 0 dBFS',
            enabled: _enableGain,
            onToggle: (v) => setState(() => _enableGain = v),
            child: Row(
              children: [
                Expanded(
                  child: Slider(
                    min: -24.0,
                    max: 24.0,
                    divisions: 96,
                    value: _gainDb,
                    label: '${_gainDb >= 0 ? '+' : ''}${_gainDb.toStringAsFixed(1)} dB',
                    onChanged: (v) => setState(() => _gainDb = v),
                  ),
                ),
                SizedBox(
                  width: 72,
                  child: Text(
                    '${_gainDb >= 0 ? '+' : ''}${_gainDb.toStringAsFixed(1)} dB',
                    textAlign: TextAlign.end,
                    style: tokens.mono,
                  ),
                ),
              ],
            ),
          ),
          SizedBox(height: tokens.spaceSm),
          _OpCard(
            title: 'Reverse',
            subtitle: 'Reverse sample audio frames',
            enabled: _enableReverse,
            onToggle: (v) => setState(() => _enableReverse = v),
          ),
        ],
      ),
    );
  }

  Widget _buildProgressBody(StudioTokens tokens) {
    final p = _progress;
    final total = p?.total ?? widget.samples.length;
    final completed = p?.completed ?? 0;
    final succeeded = p?.succeeded ?? 0;
    final skipped = p?.skipped ?? 0;
    final failed = p?.failed ?? 0;
    final errors = [
      if (p != null)
        for (final item in p.outcomes.values)
          if (item.status == BatchItemStatus.error) item,
    ];

    return Column(
      mainAxisSize: MainAxisSize.min,
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        LinearProgressIndicator(value: total > 0 ? completed / total : null),
        SizedBox(height: tokens.spaceMd),
        Row(
          children: [
            Text('$completed / $total', style: tokens.bodyStrong),
            SizedBox(width: tokens.spaceMd),
            if (_running && p?.currentFile != null)
              Expanded(
                child: Text(
                  p!.currentFile!,
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  style: tokens.caption,
                ),
              )
            else if (p?.cancelled == true)
              Text('Cancelled', style: tokens.caption.copyWith(color: tokens.warning))
            else if (_finished)
              Text('Completed', style: tokens.caption.copyWith(color: tokens.success)),
          ],
        ),
        SizedBox(height: tokens.spaceMd),
        Wrap(
          spacing: tokens.spaceSm,
          runSpacing: tokens.spaceXs,
          children: [
            _StatusPill(label: 'Updated: $succeeded', color: tokens.success),
            _StatusPill(label: 'Skipped: $skipped', color: tokens.textSecondary),
            _StatusPill(
              label: 'Errors: $failed',
              color: failed > 0 ? tokens.danger : tokens.textSecondary,
            ),
          ],
        ),
        if (_runError != null) ...[
          SizedBox(height: tokens.spaceMd),
          Text(_runError!, style: tokens.body.copyWith(color: tokens.danger)),
        ],
        if (errors.isNotEmpty) ...[
          SizedBox(height: tokens.spaceMd),
          Text('Errors', style: tokens.sectionHeader),
          SizedBox(height: tokens.spaceXs),
          ConstrainedBox(
            constraints: const BoxConstraints(maxHeight: 180),
            child: Container(
              decoration: BoxDecoration(
                color: tokens.surface1,
                borderRadius: BorderRadius.circular(tokens.radiusSm),
                border: Border.all(color: tokens.borderSubtle),
              ),
              child: ListView.separated(
                shrinkWrap: true,
                padding: EdgeInsets.all(tokens.spaceSm),
                itemCount: errors.length,
                separatorBuilder: (_, _) => Divider(height: 12, color: tokens.borderSubtle),
                itemBuilder: (_, i) {
                  final e = errors[i];
                  return Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(e.sample.name, style: tokens.bodyStrong),
                      Text(e.message, style: tokens.caption.copyWith(color: tokens.danger)),
                    ],
                  );
                },
              ),
            ),
          ),
        ],
      ],
    );
  }
}

class _OpCard extends StatelessWidget {
  const _OpCard({
    required this.title,
    required this.subtitle,
    required this.enabled,
    required this.onToggle,
    this.child,
  });

  final String title;
  final String subtitle;
  final bool enabled;
  final ValueChanged<bool> onToggle;
  final Widget? child;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return Container(
      decoration: BoxDecoration(
        color: enabled ? tokens.surface2 : tokens.surface1,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: enabled ? tokens.accent.withValues(alpha: 0.5) : tokens.borderSubtle),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          SwitchListTile(
            dense: true,
            value: enabled,
            onChanged: onToggle,
            title: Text(title, style: tokens.bodyStrong),
            subtitle: Text(subtitle, style: tokens.caption),
          ),
          if (enabled && child != null)
            Padding(
              padding: EdgeInsets.fromLTRB(tokens.spaceLg, 0, tokens.spaceLg, tokens.spaceMd),
              child: child!,
            ),
        ],
      ),
    );
  }
}

class _StatusPill extends StatelessWidget {
  const _StatusPill({required this.label, required this.color});

  final String label;
  final Color color;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return Container(
      padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 4),
      decoration: BoxDecoration(
        color: color.withValues(alpha: 0.14),
        borderRadius: BorderRadius.circular(tokens.radiusPill),
        border: Border.all(color: color.withValues(alpha: 0.35)),
      ),
      child: Text(label, style: tokens.caption.copyWith(color: color, fontWeight: FontWeight.w600)),
    );
  }
}
