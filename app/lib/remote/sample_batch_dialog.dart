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

enum _ProcessFunction { normalize, gain, reverse, bpm, rootNote }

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
  _ProcessFunction _selectedFunction = _ProcessFunction.normalize;

  // Gain
  double _gainDb = 0.0;

  // BPM
  bool _autoDetectBpm = true;
  final TextEditingController _bpmController = TextEditingController(text: '120.0');

  // Root Note
  bool _autoDetectKey = true;
  int _notePitchClass = 0; // C
  int _noteOctave = 3; // C3
  String _keyScale = ''; // '', 'major', or 'minor'

  // Existing metadata + live auto-detect preview from the sample
  bool _loadingInfo = false;
  WavFormatInfo? _existingInfo;
  WavAnalysisResult? _detectedAnalysis;

  // Execution state
  bool _running = false;
  bool _finished = false;
  String? _runError;
  BatchCancelToken? _cancelToken;
  BatchRunProgress? _progress;

  static const _gainQuickPills = [-6.0, -3.0, 3.0, 6.0];
  static const _noteNames = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];

  @override
  void initState() {
    super.initState();
    if (_isSingleSample) {
      unawaited(_loadExistingMetadata());
    }
  }

  Future<void> _loadExistingMetadata() async {
    setState(() => _loadingInfo = true);
    final result = await remote_mpc.analyzeMpcWav(widget.endpoint, widget.samples.first);
    if (!mounted) return;
    setState(() {
      _loadingInfo = false;
      _existingInfo = result?.info;
      _detectedAnalysis = result?.analysis;
      final info = result?.info;
      final analysis = result?.analysis;
      if (info != null) {
        if (info.bpm != null && info.bpm! > 0) {
          _bpmController.text = info.bpm!.toStringAsFixed(1);
          _autoDetectBpm = false;
        } else if (analysis?.detectedBpm != null) {
          _bpmController.text = analysis!.detectedBpm!.toStringAsFixed(1);
        }
        if (info.rootNote != null) {
          final clamped = info.rootNote!.clamp(0, 127);
          _notePitchClass = clamped % 12;
          _noteOctave = ((clamped ~/ 12) - 2).clamp(-2, 8);
          final lowerKey = (info.keyLabel ?? '').toLowerCase();
          if (lowerKey.contains('minor') || RegExp(r'\bm\b').hasMatch(lowerKey)) {
            _keyScale = 'minor';
          } else if (lowerKey.contains('major') || lowerKey.contains('maj')) {
            _keyScale = 'major';
          }
          _autoDetectKey = false;
        } else if (analysis?.suggestedMidiNote != null) {
          final clamped = analysis!.suggestedMidiNote!.clamp(0, 127);
          _notePitchClass = clamped % 12;
          _noteOctave = ((clamped ~/ 12) - 2).clamp(-2, 8);
          if (analysis.isMinor != null) {
            _keyScale = analysis.isMinor! ? 'minor' : 'major';
          }
        }
      }
    });
  }

  @override
  void dispose() {
    _bpmController.dispose();
    super.dispose();
  }

  bool get _isSingleSample => widget.samples.length == 1;

  String get _dialogTitle =>
      _isSingleSample ? 'Process Sample' : 'Process ${widget.samples.length} Samples';

  String get _subtitleText =>
      _isSingleSample ? widget.samples.first.name : widget.projectName;

  int get _selectedMidiNote => ((_noteOctave + 2) * 12 + _notePitchClass).clamp(0, 127);

  String get _selectedNoteDisplay {
    final note = '${_noteNames[_notePitchClass]}$_noteOctave';
    if (_keyScale == 'major') return '$note Major';
    if (_keyScale == 'minor') return '$note Minor';
    return note;
  }

  double get _currentBpm {
    final parsed = double.tryParse(_bpmController.text.trim().replaceAll(',', '.'));
    return (parsed ?? 120.0).clamp(20.0, 300.0).toDouble();
  }

  void _nudgeBpm(double delta) {
    final next = (_currentBpm + delta).clamp(20.0, 300.0).toDouble();
    setState(() {
      _bpmController.text = next.toStringAsFixed(1);
    });
  }

  List<SampleProcessOp> _buildOps() {
    return switch (_selectedFunction) {
      _ProcessFunction.normalize => const [NormalizeOp(targetDb: 0.0)],
      _ProcessFunction.gain => [GainOp(gainDb: _gainDb)],
      _ProcessFunction.reverse => const [ReverseOp()],
      _ProcessFunction.bpm => _autoDetectBpm
          ? const [AutoDetectBpmOp()]
          : [SetBpmOp(bpm: _currentBpm)],
      _ProcessFunction.rootNote => _autoDetectKey
          ? const [AutoDetectKeyOp()]
          : [
              SetRootNoteOp(midiNote: _selectedMidiNote),
              if (_keyScale.isNotEmpty)
                SetKeyLabelOp(keyLabel: '${_noteNames[_notePitchClass]} $_keyScale'),
            ],
    };
  }

  Future<void> _start() async {
    if (_running) return;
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
      title: _dialogTitle,
      titleIcon: Icons.tune,
      width: 520,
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
          FilledButton(
            onPressed: () => unawaited(_start()),
            child: const Text('Do It'),
          ),
        ],
      );
    }

    if (_running) {
      return Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          OutlinedButton(
            onPressed: () => _cancelToken?.cancel(),
            child: const Text('Stop'),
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
          Row(
            children: [
              Icon(
                _isSingleSample ? Icons.audio_file_outlined : Icons.folder_outlined,
                size: 15,
                color: tokens.textSecondary,
              ),
              SizedBox(width: tokens.spaceSm),
              Expanded(
                child: Text(
                  _subtitleText,
                  style: tokens.caption,
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                ),
              ),
            ],
          ),
          SizedBox(height: tokens.spaceSm),
          Text(
            _isSingleSample
                ? 'Processing replaces the file on the MPC. There is no undo.'
                : 'Processing replaces the files on the MPC. There is no undo.',
            style: tokens.caption.copyWith(color: Theme.of(context).colorScheme.error),
          ),
          SizedBox(height: tokens.spaceMd),
          if (_isSingleSample && (_loadingInfo || _existingInfo != null)) ...[
            _buildExistingInfoStrip(tokens),
            SizedBox(height: tokens.spaceMd),
          ],
          _buildFunctionGrid(tokens),
          SizedBox(height: tokens.spaceMd),
          Container(
            padding: EdgeInsets.all(tokens.spaceLg),
            decoration: BoxDecoration(
              color: tokens.surface2,
              borderRadius: BorderRadius.circular(tokens.radiusMd),
              border: Border.all(color: tokens.borderSubtle),
            ),
            child: _buildSelectedFunctionSettings(tokens),
          ),
        ],
      ),
    );
  }

  Widget _buildExistingInfoStrip(StudioTokens tokens) {
    if (_loadingInfo) {
      return Row(
        children: [
          const SizedBox(
            width: 12,
            height: 12,
            child: CircularProgressIndicator(strokeWidth: 1.8),
          ),
          SizedBox(width: tokens.spaceSm),
          Text(
            'Reading sample info…',
            style: tokens.caption.copyWith(color: tokens.textMuted),
          ),
        ],
      );
    }
    final info = _existingInfo;
    if (info == null) return const SizedBox.shrink();
    final chips = <String>[];
    if (info.bpm != null && info.bpm! > 0) {
      chips.add('${info.bpm!.toStringAsFixed(1)} BPM');
    }
    if (info.rootNote != null) {
      final note = info.rootNote!.clamp(0, 127);
      final name = '${_noteNames[note % 12]}${(note ~/ 12) - 2}';
      final lowerKey = (info.keyLabel ?? '').toLowerCase();
      final scale = lowerKey.contains('minor')
          ? ' Minor'
          : (lowerKey.contains('major') ? ' Major' : '');
      chips.add('$name$scale');
    }
    if (info.sampleRate > 0) {
      final khz = (info.sampleRate / 1000.0);
      final khzStr = khz == khz.roundToDouble()
          ? '${khz.toInt()} kHz'
          : '${khz.toStringAsFixed(1)} kHz';
      chips.add('$khzStr · ${info.bitsPerSample}-bit');
    }
    if (chips.isEmpty) return const SizedBox.shrink();
    return Wrap(
      spacing: tokens.spaceXs,
      runSpacing: tokens.spaceXs,
      children: [
        for (final label in chips)
          Container(
            padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 3),
            decoration: BoxDecoration(
              color: tokens.surface2,
              borderRadius: BorderRadius.circular(tokens.radiusPill),
              border: Border.all(color: tokens.borderSubtle),
            ),
            child: Text(
              label,
              style: tokens.caption.copyWith(
                color: tokens.textSecondary,
                fontWeight: FontWeight.w600,
                fontFeatures: const [FontFeature.tabularFigures()],
              ),
            ),
          ),
      ],
    );
  }

  Widget _buildFunctionGrid(StudioTokens tokens) {
    return Column(
      children: [
        Row(
          children: [
            Expanded(
              child: _FunctionPad(
                icon: Icons.graphic_eq,
                label: 'Normalize',
                selected: _selectedFunction == _ProcessFunction.normalize,
                onTap: () => setState(() => _selectedFunction = _ProcessFunction.normalize),
              ),
            ),
            SizedBox(width: tokens.spaceSm),
            Expanded(
              child: _FunctionPad(
                icon: Icons.volume_up_outlined,
                label: 'Gain',
                selected: _selectedFunction == _ProcessFunction.gain,
                onTap: () => setState(() => _selectedFunction = _ProcessFunction.gain),
              ),
            ),
            SizedBox(width: tokens.spaceSm),
            Expanded(
              child: _FunctionPad(
                icon: Icons.swap_horiz,
                label: 'Reverse',
                selected: _selectedFunction == _ProcessFunction.reverse,
                onTap: () => setState(() => _selectedFunction = _ProcessFunction.reverse),
              ),
            ),
          ],
        ),
        SizedBox(height: tokens.spaceSm),
        Row(
          children: [
            Expanded(
              child: _FunctionPad(
                icon: Icons.speed,
                label: 'BPM',
                selected: _selectedFunction == _ProcessFunction.bpm,
                onTap: () => setState(() => _selectedFunction = _ProcessFunction.bpm),
              ),
            ),
            SizedBox(width: tokens.spaceSm),
            Expanded(
              child: _FunctionPad(
                icon: Icons.music_note_outlined,
                label: 'Root Note',
                selected: _selectedFunction == _ProcessFunction.rootNote,
                onTap: () => setState(() => _selectedFunction = _ProcessFunction.rootNote),
              ),
            ),
          ],
        ),
      ],
    );
  }

  Widget _buildSelectedFunctionSettings(StudioTokens tokens) {
    return switch (_selectedFunction) {
      _ProcessFunction.normalize => _buildSimpleDescription(
          tokens,
          'Raises the level to full volume.',
        ),
      _ProcessFunction.reverse => _buildSimpleDescription(
          tokens,
          'Plays the sample backwards.',
        ),
      _ProcessFunction.gain => _buildGainSettings(tokens),
      _ProcessFunction.bpm => _buildBpmSettings(tokens),
      _ProcessFunction.rootNote => _buildRootNoteSettings(tokens),
    };
  }

  Widget _buildSimpleDescription(StudioTokens tokens, String text) {
    return Padding(
      padding: EdgeInsets.symmetric(vertical: tokens.spaceSm),
      child: Text(
        text,
        textAlign: TextAlign.center,
        style: tokens.body.copyWith(color: tokens.textSecondary),
      ),
    );
  }

  Widget _buildGainSettings(StudioTokens tokens) {
    final sign = _gainDb > 0 ? '+' : '';
    final formatted = '$sign${_gainDb.toStringAsFixed(1)} dB';
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Text(
          formatted,
          textAlign: TextAlign.center,
          style: tokens.heading.copyWith(
            fontSize: 24,
            color: _gainDb.abs() < 0.05 ? tokens.textPrimary : tokens.accent,
            fontFeatures: const [FontFeature.tabularFigures()],
          ),
        ),
        SizedBox(height: tokens.spaceSm),
        Slider(
          min: -18.0,
          max: 18.0,
          divisions: 72,
          value: _gainDb.clamp(-18.0, 18.0),
          onChanged: (v) => setState(() => _gainDb = v),
        ),
        SizedBox(height: tokens.spaceSm),
        Row(
          mainAxisAlignment: MainAxisAlignment.center,
          children: [
            for (var i = 0; i < _gainQuickPills.length; i++) ...[
              if (i > 0) SizedBox(width: tokens.spaceSm),
              _QuickPill(
                label: '${_gainQuickPills[i] > 0 ? '+' : ''}${_gainQuickPills[i].toInt()} dB',
                selected: (_gainDb - _gainQuickPills[i]).abs() < 0.05,
                onTap: () => setState(() => _gainDb = _gainQuickPills[i]),
              ),
            ],
          ],
        ),
      ],
    );
  }

  Widget _buildBpmSettings(StudioTokens tokens) {
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SizedBox(
          width: double.infinity,
          child: SegmentedButton<bool>(
            segments: const [
              ButtonSegment<bool>(value: true, label: Text('Auto Detect')),
              ButtonSegment<bool>(value: false, label: Text('Manual')),
            ],
            selected: {_autoDetectBpm},
            onSelectionChanged: (selection) {
              if (selection.isNotEmpty) {
                setState(() => _autoDetectBpm = selection.first);
              }
            },
          ),
        ),
        SizedBox(height: tokens.spaceLg),
        if (_autoDetectBpm) ...[
          if (_isSingleSample && _detectedAnalysis?.detectedBpm != null) ...[
            Text(
              '${_detectedAnalysis!.detectedBpm!.toStringAsFixed(1)} BPM',
              textAlign: TextAlign.center,
              style: tokens.heading.copyWith(
                fontSize: 24,
                color: tokens.accent,
                fontFeatures: const [FontFeature.tabularFigures()],
              ),
            ),
            SizedBox(height: tokens.spaceXs),
            Text(
              'Detected tempo — tap Do It to save, or switch to Manual to adjust.',
              textAlign: TextAlign.center,
              style: tokens.caption.copyWith(color: tokens.textSecondary),
            ),
          ] else
            Text(
              _loadingInfo
                  ? 'Detecting tempo…'
                  : 'Detects tempo automatically and saves it to the sample.',
              textAlign: TextAlign.center,
              style: tokens.body.copyWith(color: tokens.textSecondary),
            ),
        ] else ...[
          Row(
            mainAxisAlignment: MainAxisAlignment.center,
            children: [
              _StepperButton(
                icon: Icons.remove,
                tooltip: 'Decrease BPM',
                onTap: () => _nudgeBpm(-1.0),
              ),
              SizedBox(width: tokens.spaceMd),
              SizedBox(
                width: 132,
                child: TextField(
                  controller: _bpmController,
                  textAlign: TextAlign.center,
                  style: tokens.heading.copyWith(
                    fontSize: 22,
                    fontFeatures: const [FontFeature.tabularFigures()],
                  ),
                  keyboardType: const TextInputType.numberWithOptions(decimal: true),
                  decoration: InputDecoration(
                    isDense: true,
                    suffixText: 'BPM',
                    suffixStyle: tokens.caption,
                    border: const OutlineInputBorder(),
                    contentPadding: const EdgeInsets.symmetric(horizontal: 12, vertical: 10),
                  ),
                ),
              ),
              SizedBox(width: tokens.spaceMd),
              _StepperButton(
                icon: Icons.add,
                tooltip: 'Increase BPM',
                onTap: () => _nudgeBpm(1.0),
              ),
            ],
          ),
          if (_isSingleSample && _detectedAnalysis?.detectedBpm != null) ...[
            SizedBox(height: tokens.spaceMd),
            Center(
              child: ActionChip(
                avatar: Icon(Icons.auto_awesome, size: 15, color: tokens.accent),
                label: Text(
                  'Use detected: ${_detectedAnalysis!.detectedBpm!.toStringAsFixed(1)} BPM',
                  style: tokens.caption.copyWith(fontWeight: FontWeight.w600),
                ),
                onPressed: () => setState(() {
                  _bpmController.text = _detectedAnalysis!.detectedBpm!.toStringAsFixed(1);
                }),
              ),
            ),
          ],
        ],
      ],
    );
  }

  Widget _buildRootNoteSettings(StudioTokens tokens) {
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SizedBox(
          width: double.infinity,
          child: SegmentedButton<bool>(
            segments: const [
              ButtonSegment<bool>(value: true, label: Text('Auto Detect')),
              ButtonSegment<bool>(value: false, label: Text('Manual')),
            ],
            selected: {_autoDetectKey},
            onSelectionChanged: (selection) {
              if (selection.isNotEmpty) {
                setState(() => _autoDetectKey = selection.first);
              }
            },
          ),
        ),
        SizedBox(height: tokens.spaceLg),
        if (_autoDetectKey) ...[
          if (_isSingleSample && _detectedAnalysis?.detectedKeyLabel != null) ...[
            Text(
              _detectedAnalysis!.detectedKeyLabel!,
              textAlign: TextAlign.center,
              style: tokens.heading.copyWith(fontSize: 24, color: tokens.accent),
            ),
            SizedBox(height: tokens.spaceXs),
            Text(
              'Detected key — tap Do It to save, or switch to Manual to adjust.',
              textAlign: TextAlign.center,
              style: tokens.caption.copyWith(color: tokens.textSecondary),
            ),
          ] else
            Text(
              _loadingInfo
                  ? 'Detecting root note…'
                  : 'Detects the root note automatically and saves it to the sample.',
              textAlign: TextAlign.center,
              style: tokens.body.copyWith(color: tokens.textSecondary),
            ),
        ] else ...[
          Text(
            _selectedNoteDisplay,
            textAlign: TextAlign.center,
            style: tokens.heading.copyWith(fontSize: 20, color: tokens.accent),
          ),
          SizedBox(height: tokens.spaceMd),
          _buildPitchRow(tokens, 0, 6),
          SizedBox(height: tokens.spaceXs + 2),
          _buildPitchRow(tokens, 6, 12),
          SizedBox(height: tokens.spaceMd),
          Row(
            children: [
              Text('Octave', style: tokens.caption),
              SizedBox(width: tokens.spaceSm),
              _StepperButton(
                icon: Icons.remove,
                tooltip: 'Octave down',
                onTap: _noteOctave > -2 ? () => setState(() => _noteOctave--) : null,
              ),
              SizedBox(
                width: 36,
                child: Text(
                  '$_noteOctave',
                  textAlign: TextAlign.center,
                  style: tokens.bodyStrong.copyWith(
                    fontFeatures: const [FontFeature.tabularFigures()],
                  ),
                ),
              ),
              _StepperButton(
                icon: Icons.add,
                tooltip: 'Octave up',
                onTap: _noteOctave < 8 ? () => setState(() => _noteOctave++) : null,
              ),
              const Spacer(),
              _QuickPill(
                label: 'Major',
                selected: _keyScale == 'major',
                onTap: () => setState(() {
                  _keyScale = _keyScale == 'major' ? '' : 'major';
                }),
              ),
              SizedBox(width: tokens.spaceXs + 2),
              _QuickPill(
                label: 'Minor',
                selected: _keyScale == 'minor',
                onTap: () => setState(() {
                  _keyScale = _keyScale == 'minor' ? '' : 'minor';
                }),
              ),
            ],
          ),
          if (_isSingleSample &&
              _detectedAnalysis?.suggestedMidiNote != null &&
              _detectedAnalysis?.detectedKeyLabel != null) ...[
            SizedBox(height: tokens.spaceMd),
            Center(
              child: ActionChip(
                avatar: Icon(Icons.auto_awesome, size: 15, color: tokens.accent),
                label: Text(
                  'Use detected: ${_detectedAnalysis!.detectedKeyLabel!}',
                  style: tokens.caption.copyWith(fontWeight: FontWeight.w600),
                ),
                onPressed: () => setState(() {
                  final midi = _detectedAnalysis!.suggestedMidiNote!.clamp(0, 127);
                  _notePitchClass = midi % 12;
                  _noteOctave = ((midi ~/ 12) - 2).clamp(-2, 8);
                  if (_detectedAnalysis!.isMinor != null) {
                    _keyScale = _detectedAnalysis!.isMinor! ? 'minor' : 'major';
                  }
                }),
              ),
            ),
          ],
        ],
      ],
    );
  }

  Widget _buildPitchRow(StudioTokens tokens, int start, int end) {
    return Row(
      children: [
        for (var i = start; i < end; i++) ...[
          if (i > start) SizedBox(width: tokens.spaceXs + 2),
          Expanded(
            child: _PitchTile(
              label: _noteNames[i],
              selected: _notePitchClass == i,
              onTap: () => setState(() => _notePitchClass = i),
            ),
          ),
        ],
      ],
    );
  }

  Widget _buildProgressBody(StudioTokens tokens) {
    final p = _progress;
    final total = p?.total ?? widget.samples.length;
    final completed = p?.completed ?? 0;
    final succeeded = p?.succeeded ?? 0;
    final failed = p?.failed ?? 0;
    final errors = [
      if (p != null)
        for (final item in p.outcomes.values)
          if (item.status == BatchItemStatus.error) item,
    ];

    if (_running) {
      final statusLine = total > 1 ? 'Processing… $completed / $total' : 'Processing…';
      return Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Text(statusLine, style: tokens.bodyStrong),
          if (p?.currentFile != null) ...[
            const SizedBox(height: 4),
            Text(
              p!.currentFile!,
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
              style: tokens.caption,
            ),
          ],
          SizedBox(height: tokens.spaceMd),
          LinearProgressIndicator(value: total > 0 ? completed / total : null),
        ],
      );
    }

    final hasErrors = _runError != null || failed > 0;
    final wasCancelled = p?.cancelled == true;

    return Column(
      mainAxisSize: MainAxisSize.min,
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Container(
          padding: EdgeInsets.all(tokens.spaceMd),
          decoration: BoxDecoration(
            color: (hasErrors
                    ? tokens.danger
                    : wasCancelled
                        ? tokens.warning
                        : tokens.success)
                .withValues(alpha: 0.10),
            borderRadius: BorderRadius.circular(tokens.radiusMd),
            border: Border.all(
              color: (hasErrors
                      ? tokens.danger
                      : wasCancelled
                          ? tokens.warning
                          : tokens.success)
                  .withValues(alpha: 0.40),
            ),
          ),
          child: Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Icon(
                hasErrors
                    ? Icons.error_outline
                    : wasCancelled
                        ? Icons.info_outline
                        : Icons.check_circle_outline,
                size: 20,
                color: hasErrors
                    ? tokens.danger
                    : wasCancelled
                        ? tokens.warning
                        : tokens.success,
              ),
              SizedBox(width: tokens.spaceSm),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(
                      hasErrors
                          ? 'Finished with errors'
                          : wasCancelled
                              ? 'Stopped'
                              : 'Done!',
                      style: tokens.bodyStrong.copyWith(
                        color: hasErrors
                            ? tokens.danger
                            : wasCancelled
                                ? tokens.warning
                                : tokens.success,
                      ),
                    ),
                    const SizedBox(height: 2),
                    Text(
                      succeeded > 0
                          ? 'Reload the project on your MPC to hear changes.'
                          : 'No changes were needed.',
                      style: tokens.caption,
                    ),
                  ],
                ),
              ),
            ],
          ),
        ),
        if (_runError != null) ...[
          SizedBox(height: tokens.spaceMd),
          Text(_runError!, style: tokens.body.copyWith(color: tokens.danger)),
        ],
        if (errors.isNotEmpty) ...[
          SizedBox(height: tokens.spaceMd),
          ConstrainedBox(
            constraints: const BoxConstraints(maxHeight: 160),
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

class _FunctionPad extends StatelessWidget {
  const _FunctionPad({
    required this.icon,
    required this.label,
    required this.selected,
    required this.onTap,
  });

  final IconData icon;
  final String label;
  final bool selected;
  final VoidCallback onTap;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return Material(
      color: selected ? tokens.accent.withValues(alpha: 0.16) : tokens.surface2,
      borderRadius: BorderRadius.circular(tokens.radiusMd),
      child: InkWell(
        onTap: onTap,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        child: Container(
          height: 64,
          padding: EdgeInsets.symmetric(horizontal: tokens.spaceSm, vertical: tokens.spaceSm),
          decoration: BoxDecoration(
            borderRadius: BorderRadius.circular(tokens.radiusMd),
            border: Border.all(
              color: selected ? tokens.accent : tokens.borderSubtle,
              width: selected ? 1.5 : 1.0,
            ),
          ),
          child: Column(
            mainAxisAlignment: MainAxisAlignment.center,
            children: [
              Icon(
                icon,
                size: 20,
                color: selected ? tokens.accent : tokens.textSecondary,
              ),
              const SizedBox(height: 5),
              Text(
                label,
                maxLines: 1,
                overflow: TextOverflow.ellipsis,
                style: tokens.bodyStrong.copyWith(
                  fontSize: 12.5,
                  color: selected ? tokens.textPrimary : tokens.textSecondary,
                ),
              ),
            ],
          ),
        ),
      ),
    );
  }
}

class _QuickPill extends StatelessWidget {
  const _QuickPill({
    required this.label,
    required this.selected,
    required this.onTap,
  });

  final String label;
  final bool selected;
  final VoidCallback onTap;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return Material(
      color: selected ? tokens.accent.withValues(alpha: 0.18) : tokens.surface3,
      borderRadius: BorderRadius.circular(tokens.radiusPill),
      child: InkWell(
        onTap: onTap,
        borderRadius: BorderRadius.circular(tokens.radiusPill),
        child: Container(
          padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 6),
          decoration: BoxDecoration(
            borderRadius: BorderRadius.circular(tokens.radiusPill),
            border: Border.all(
              color: selected ? tokens.accent : tokens.borderSubtle,
            ),
          ),
          child: Text(
            label,
            style: tokens.caption.copyWith(
              fontWeight: FontWeight.w600,
              color: selected ? tokens.accent : tokens.textPrimary,
            ),
          ),
        ),
      ),
    );
  }
}

class _PitchTile extends StatelessWidget {
  const _PitchTile({
    required this.label,
    required this.selected,
    required this.onTap,
  });

  final String label;
  final bool selected;
  final VoidCallback onTap;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return Material(
      color: selected ? tokens.accent.withValues(alpha: 0.20) : tokens.surface3,
      borderRadius: BorderRadius.circular(tokens.radiusSm),
      child: InkWell(
        onTap: onTap,
        borderRadius: BorderRadius.circular(tokens.radiusSm),
        child: Container(
          height: 34,
          alignment: Alignment.center,
          decoration: BoxDecoration(
            borderRadius: BorderRadius.circular(tokens.radiusSm),
            border: Border.all(
              color: selected ? tokens.accent : tokens.borderSubtle,
              width: selected ? 1.5 : 1.0,
            ),
          ),
          child: Text(
            label,
            style: tokens.bodyStrong.copyWith(
              fontSize: 12.5,
              color: selected ? tokens.accent : tokens.textPrimary,
            ),
          ),
        ),
      ),
    );
  }
}

class _StepperButton extends StatelessWidget {
  const _StepperButton({
    required this.icon,
    required this.tooltip,
    required this.onTap,
  });

  final IconData icon;
  final String tooltip;
  final VoidCallback? onTap;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final enabled = onTap != null;
    return Tooltip(
      message: tooltip,
      child: Material(
        color: tokens.surface3,
        borderRadius: BorderRadius.circular(tokens.radiusSm),
        child: InkWell(
          onTap: onTap,
          borderRadius: BorderRadius.circular(tokens.radiusSm),
          child: Container(
            width: 34,
            height: 34,
            alignment: Alignment.center,
            decoration: BoxDecoration(
              borderRadius: BorderRadius.circular(tokens.radiusSm),
              border: Border.all(color: tokens.borderSubtle),
            ),
            child: Icon(
              icon,
              size: 18,
              color: enabled ? tokens.textPrimary : tokens.textMuted,
            ),
          ),
        ),
      ),
    );
  }
}
