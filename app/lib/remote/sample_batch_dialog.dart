// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';
import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

import '../core/wav_envelope.dart';
import '../core/wav_processor.dart';
import '../mpc/mpc_remote_models.dart';
import '../mpc/mpc_remote_stub.dart'
    if (dart.library.io) '../mpc/mpc_remote_projects.dart'
    as remote_mpc;
import '../studio_theme.dart';
import '../widgets/studio_chrome.dart';
import '../widgets/waveform_view.dart';

/// Replaces the reading of a sample from the MPC in a harness, such as tool/render_screens.dart.
@visibleForTesting
Future<({WavFormatInfo info, WavAnalysisResult analysis, WavSamples? samples})?> Function(
  MpcRemoteSample,
)?
sampleAnalysisOverride;

/// [SampleProcessPanel] as a dialog, for the Files page.
Future<BatchRunProgress?> showSampleBatchProcessDialog(
  BuildContext context, {
  required String endpoint,
  required List<MpcRemoteSample> samples,
}) => showDialog<BatchRunProgress>(
  context: context,
  barrierDismissible: false,
  builder: (_) => _SampleBatchDialog(endpoint: endpoint, samples: samples),
);

String _processTitle(int count) => count == 1 ? 'Process 1 sample' : 'Process $count samples';

class _SampleBatchDialog extends StatefulWidget {
  const _SampleBatchDialog({required this.endpoint, required this.samples});

  final String endpoint;
  final List<MpcRemoteSample> samples;

  @override
  State<_SampleBatchDialog> createState() => _SampleBatchDialogState();
}

class _SampleBatchDialogState extends State<_SampleBatchDialog> {
  bool _running = false;
  BatchRunProgress? _result;

  @override
  Widget build(BuildContext context) => PopScope<BatchRunProgress>(
    // A back gesture has no result of its own; close with the run's, so that the caller
    // refreshes the files that were changed. During a run the dialog stays.
    canPop: false,
    onPopInvokedWithResult: (popped, _) {
      if (!popped && !_running) Navigator.of(context).pop(_result);
    },
    child: StudioModal(
      title: _processTitle(widget.samples.length),
      titleIcon: Icons.tune,
      width: 440,
      canClose: !_running,
      onClose: () => Navigator.of(context).pop(_result),
      child: SampleProcessPanel(
        endpoint: widget.endpoint,
        samples: widget.samples,
        showTitle: false,
        onRunningChanged: (running) {
          if (mounted) setState(() => _running = running);
        },
        onFinished: (result) => _result = result,
        onDone: () => Navigator.of(context).pop(_result),
      ),
    ),
  );
}

/// What happens to a value stored in the WAV file.
enum _ValueMode { keep, detect, set }

enum _Setting { gain, bpm, rootNote }

/// The settings of one processing run and the run itself. Processing replaces
/// files on the MPC.
class SampleProcessPanel extends StatefulWidget {
  const SampleProcessPanel({
    super.key,
    required this.endpoint,
    required this.samples,
    this.fill = false,
    this.phone = false,
    this.showTitle = true,
    this.onRunningChanged,
    this.onFinished,
    this.onDone,
  });

  final String endpoint;

  /// The selected samples; never empty.
  final List<MpcRemoteSample> samples;

  /// True in a full-height column: the confirmation stays at the bottom.
  final bool fill;

  /// Phone sheet: no waveform, the values side by side.
  final bool phone;
  final bool showTitle;
  final ValueChanged<bool>? onRunningChanged;
  final ValueChanged<BatchRunProgress>? onFinished;

  /// The result was acknowledged.
  final VoidCallback? onDone;

  @override
  State<SampleProcessPanel> createState() => _SampleProcessPanelState();
}

class _SampleProcessPanelState extends State<SampleProcessPanel> {
  bool _normalize = true;
  bool _reverse = false;
  bool _keepOriginals = true;
  _Setting? _open;

  // Gain
  double _gainDb = 0.0;

  // BPM
  _ValueMode _bpmMode = _ValueMode.keep;
  final TextEditingController _bpmController = TextEditingController(text: '120.0');

  // Root Note
  _ValueMode _keyMode = _ValueMode.keep;
  int _notePitchClass = 0; // C
  int _noteOctave = 3; // C3
  String _keyScale = ''; // '', 'major', or 'minor'

  // Existing metadata and analysis of the first selected sample
  bool _loadingInfo = false;
  String? _infoPath;
  WavFormatInfo? _existingInfo;
  WavAnalysisResult? _detectedAnalysis;

  /// Kept while the next sample is read, so that the waveform changes from one to the other.
  WavSamples? _wave;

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
    unawaited(_loadExistingMetadata());
  }

  @override
  void didUpdateWidget(covariant SampleProcessPanel oldWidget) {
    super.didUpdateWidget(oldWidget);
    final changed =
        widget.samples.length != oldWidget.samples.length ||
        [for (final s in widget.samples) s.remotePath].join('\n') !=
            [for (final s in oldWidget.samples) s.remotePath].join('\n');
    if (!changed || _running) return;
    _finished = false;
    _progress = null;
    _runError = null;
    unawaited(_loadExistingMetadata());
  }

  /// The waveform shows the first selected sample; the stored values are only
  /// offered when exactly one is selected.
  Future<void> _loadExistingMetadata() async {
    final sample = widget.samples.first;
    if (widget.phone && !_isSingleSample) return;
    if (sample.remotePath == _infoPath) return;
    setState(() {
      _infoPath = sample.remotePath;
      _loadingInfo = true;
      _existingInfo = null;
      _detectedAnalysis = null;
      _bpmController.text = '120.0';
    });
    final result =
        await (sampleAnalysisOverride?.call(sample) ??
            remote_mpc.analyzeMpcWav(widget.endpoint, sample, withSamples: !widget.phone));
    if (!mounted || _infoPath != sample.remotePath) return;
    setState(() {
      _loadingInfo = false;
      _wave = result?.samples;
      _existingInfo = result?.info;
      _detectedAnalysis = result?.analysis;
      final info = result?.info;
      final analysis = result?.analysis;
      if (info != null) {
        if (info.bpm != null && info.bpm! > 0) {
          _bpmController.text = info.bpm!.toStringAsFixed(1);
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
    // A run whose panel is gone stops after the file it is working on.
    _cancelToken?.cancel();
    _bpmController.dispose();
    super.dispose();
  }

  bool get _isSingleSample => widget.samples.length == 1;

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

  List<SampleProcessOp> _buildOps() => [
    if (_normalize) const NormalizeOp(targetDb: 0.0),
    if (_gainDb.abs() >= 0.05) GainOp(gainDb: _gainDb),
    if (_reverse) const ReverseOp(),
    if (_bpmMode == _ValueMode.detect) const AutoDetectBpmOp(),
    if (_bpmMode == _ValueMode.set) SetBpmOp(bpm: _currentBpm),
    if (_keyMode == _ValueMode.detect) const AutoDetectKeyOp(),
    if (_keyMode == _ValueMode.set) ...[
      SetRootNoteOp(midiNote: _selectedMidiNote),
      if (_keyScale.isNotEmpty)
        SetKeyLabelOp(keyLabel: '${_noteNames[_notePitchClass]} $_keyScale'),
    ],
  ];

  Future<void> _start() async {
    if (_running) return;
    final ops = _buildOps();
    final samples = List<MpcRemoteSample>.of(widget.samples);
    final token = BatchCancelToken();
    setState(() {
      _running = true;
      _finished = false;
      _runError = null;
      _cancelToken = token;
      _progress = BatchRunProgress(
        total: samples.length,
        completed: 0,
        succeeded: 0,
        skipped: 0,
        failed: 0,
        currentFile: samples.first.name,
        outcomes: const {},
      );
    });
    // Reported even if this panel is gone by the end of the run.
    final reportRunning = widget.onRunningChanged;
    reportRunning?.call(true);

    BatchRunProgress? result;
    String? failure;
    try {
      result = await remote_mpc.batchProcessSamples(
        endpoint: widget.endpoint,
        samples: samples,
        ops: ops,
        cancelToken: token,
        keepOriginals: _keepOriginals,
        onProgress: (p) {
          if (mounted) setState(() => _progress = p);
        },
      );
    } catch (error) {
      failure = error.toString();
    }
    if (!mounted) {
      reportRunning?.call(false);
      return;
    }
    setState(() {
      _progress = result ?? _progress;
      _runError = failure;
      _running = false;
      _finished = true;
    });
    reportRunning?.call(false);
    if (result != null) widget.onFinished?.call(result);
  }

  void _acknowledge() {
    // The dialog closes; only the docked panel goes back to its settings.
    if (widget.onDone case final done?) return done();
    setState(() {
      _finished = false;
      _progress = null;
      _runError = null;
      _infoPath = null;
    });
    unawaited(_loadExistingMetadata());
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final scroll = SingleChildScrollView(
      child: _running || _finished ? _buildProgressBody(tokens) : _buildConfigBody(tokens),
    );
    return Column(
      mainAxisSize: widget.fill ? MainAxisSize.max : MainAxisSize.min,
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (widget.showTitle) ...[
          Text(_processTitle(widget.samples.length), style: tokens.title),
          SizedBox(height: widget.phone ? tokens.spaceSm : tokens.spaceMd),
        ],
        if (widget.fill) Expanded(child: scroll) else Flexible(child: scroll),
        SizedBox(height: tokens.spaceSm),
        _buildFooter(tokens),
      ],
    );
  }

  Widget _buildFooter(StudioTokens tokens) {
    if (_running) {
      return OutlinedButton(onPressed: () => _cancelToken?.cancel(), child: const Text('Stop'));
    }
    if (_finished) return FilledButton(onPressed: _acknowledge, child: const Text('Done'));
    final count = widget.samples.length;
    final one = count == 1;
    final warning = Text(
      one ? 'This changes the file on your MPC.' : 'This changes the files on your MPC.',
      style: tokens.bodyStrong.copyWith(color: tokens.warning),
    );
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (widget.phone)
          warning
        else
          Container(
            padding: EdgeInsets.all(tokens.spaceMd),
            decoration: BoxDecoration(
              borderRadius: BorderRadius.circular(tokens.radiusMd),
              border: Border.all(color: tokens.warning),
            ),
            child: warning,
          ),
        _buildCheck(
          tokens,
          'Keep a copy of the originals',
          _keepOriginals,
          (value) => _keepOriginals = value,
        ),
        FilledButton(
          onPressed: _buildOps().isEmpty ? null : () => unawaited(_start()),
          style: FilledButton.styleFrom(minimumSize: const Size.fromHeight(40)),
          child: Text('Change $count ${one ? 'file' : 'files'} on the MPC'),
        ),
      ],
    );
  }

  Widget _buildCheck(StudioTokens tokens, String label, bool value, ValueChanged<bool> apply) =>
      InkWell(
        onTap: () => setState(() => apply(!value)),
        borderRadius: BorderRadius.circular(tokens.radiusSm),
        child: Padding(
          padding: const EdgeInsets.symmetric(vertical: 2),
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Checkbox(
                value: value,
                visualDensity: VisualDensity.compact,
                onChanged: (next) => setState(() => apply(next ?? false)),
              ),
              Flexible(child: Text(label, style: tokens.body)),
            ],
          ),
        ),
      );

  Widget _buildConfigBody(StudioTokens tokens) {
    final normalize = _buildCheck(tokens, 'Normalize', _normalize, (v) => _normalize = v);
    final reverse = _buildCheck(tokens, 'Reverse', _reverse, (v) => _reverse = v);
    final sign = _gainDb > 0 ? '+' : '';
    final values = [
      (_Setting.gain, 'Gain', _gainDb.abs() < 0.05 ? '0 dB' : '$sign${_gainDb.toStringAsFixed(1)} dB'),
      (
        _Setting.bpm,
        'BPM',
        switch (_bpmMode) {
          _ValueMode.keep => 'keep',
          _ValueMode.detect => 'detect',
          _ValueMode.set => _currentBpm.toStringAsFixed(1),
        },
      ),
      (
        _Setting.rootNote,
        widget.phone ? 'Root' : 'Root note',
        switch (_keyMode) {
          _ValueMode.keep => 'keep',
          _ValueMode.detect => 'detect',
          _ValueMode.set => _selectedNoteDisplay,
        },
      ),
    ];
    Widget field(_Setting setting, String text) => OutlinedButton(
      onPressed: () => setState(() => _open = _open == setting ? null : setting),
      style: OutlinedButton.styleFrom(
        backgroundColor: tokens.surface0,
        side: BorderSide(color: _open == setting ? tokens.accent : tokens.borderSubtle),
        padding: const EdgeInsets.symmetric(horizontal: 10),
      ),
      child: Text(text, maxLines: 1, overflow: TextOverflow.ellipsis),
    );
    final settings = switch (_open) {
      null => null,
      _Setting.gain => _buildGainSettings(tokens),
      _Setting.bpm => _buildBpmSettings(tokens),
      _Setting.rootNote => _buildRootNoteSettings(tokens),
    };
    final settingsBox = settings == null
        ? null
        : Container(
            margin: EdgeInsets.only(top: tokens.spaceSm, bottom: tokens.spaceSm),
            padding: EdgeInsets.all(tokens.spaceMd),
            decoration: BoxDecoration(
              color: tokens.surface3,
              borderRadius: BorderRadius.circular(tokens.radiusMd),
              border: Border.all(color: tokens.borderSubtle),
            ),
            child: settings,
          );

    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (!widget.phone) ...[
          _buildWaveform(tokens),
          SizedBox(height: tokens.spaceSm),
        ],
        if (_isSingleSample && (_loadingInfo || _existingInfo != null)) ...[
          _buildExistingInfoStrip(tokens),
          SizedBox(height: tokens.spaceSm),
        ],
        if (widget.phone) ...[
          Row(
            mainAxisAlignment: MainAxisAlignment.spaceBetween,
            children: [Flexible(child: normalize), Flexible(child: reverse)],
          ),
          SizedBox(height: tokens.spaceXs),
          Row(
            children: [
              for (final (index, (setting, label, value)) in values.indexed) ...[
                if (index > 0) SizedBox(width: tokens.spaceSm),
                Expanded(child: field(setting, '$label $value')),
              ],
            ],
          ),
          ?settingsBox,
        ] else ...[
          Align(alignment: Alignment.centerLeft, child: normalize),
          Align(alignment: Alignment.centerLeft, child: reverse),
          for (final (setting, label, value) in values) ...[
            Padding(
              padding: EdgeInsets.only(top: tokens.spaceSm),
              child: Row(
                children: [
                  Expanded(child: Text(label, style: tokens.body)),
                  SizedBox(width: 110, child: field(setting, value)),
                ],
              ),
            ),
            if (_open == setting) ?settingsBox,
          ],
        ],
        if (_normalize && _gainDb >= 0.05) ...[
          SizedBox(height: tokens.spaceXs),
          Text('Gain is applied after Normalize and can clip.', style: tokens.caption),
        ],
      ],
    );
  }

  /// The linear gain that Normalize and Gain together apply to [wave].
  double _previewGain(WavSamples wave) {
    final normalize = _normalize && wave.peak > 1e-12 ? 1 / wave.peak : 1.0;
    return _gainDb.abs() < 0.05 ? normalize : normalize * math.pow(10, _gainDb / 20);
  }

  Widget _buildWaveform(StudioTokens tokens) {
    final wave = _wave;
    const spinner = SizedBox(
      width: 16,
      height: 16,
      child: CircularProgressIndicator(strokeWidth: 2),
    );
    return Container(
      height: 148,
      padding: EdgeInsets.all(tokens.spaceSm),
      decoration: BoxDecoration(
        color: tokens.surface2,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: tokens.borderSubtle),
      ),
      child: wave == null
          ? Center(
              child: _loadingInfo
                  ? spinner
                  : Text('No waveform preview', style: tokens.caption),
            )
          : Stack(
              fit: StackFit.expand,
              children: [
                WaveformView(samples: wave, gain: _previewGain(wave), reversed: _reverse),
                if (_loadingInfo) const Center(child: spinner),
              ],
            ),
    );
  }

  Widget _buildModeSelector(_ValueMode mode, ValueChanged<_ValueMode> onChanged) =>
      SegmentedButton<_ValueMode>(
        showSelectedIcon: false,
        segments: const [
          ButtonSegment(value: _ValueMode.keep, label: Text('Keep')),
          ButtonSegment(value: _ValueMode.detect, label: Text('Detect')),
          ButtonSegment(value: _ValueMode.set, label: Text('Set')),
        ],
        selected: {mode},
        onSelectionChanged: (selection) {
          if (selection.isNotEmpty) setState(() => onChanged(selection.first));
        },
      );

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
        Wrap(
          alignment: WrapAlignment.center,
          spacing: tokens.spaceSm,
          runSpacing: tokens.spaceXs,
          children: [
            for (final pill in _gainQuickPills)
              _QuickPill(
                label: '${pill > 0 ? '+' : ''}${pill.toInt()} dB',
                selected: (_gainDb - pill).abs() < 0.05,
                onTap: () => setState(() => _gainDb = pill),
              ),
          ],
        ),
      ],
    );
  }

  Widget _buildBpmSettings(StudioTokens tokens) {
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        _buildModeSelector(_bpmMode, (mode) => _bpmMode = mode),
        if (_bpmMode != _ValueMode.keep) SizedBox(height: tokens.spaceLg),
        if (_bpmMode == _ValueMode.detect) ...[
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
              'Detected tempo. Choose Set to adjust it.',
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
        ] else if (_bpmMode == _ValueMode.set) ...[
          Row(
            mainAxisAlignment: MainAxisAlignment.center,
            children: [
              _StepperButton(
                icon: Icons.remove,
                tooltip: 'Decrease BPM',
                onTap: () => _nudgeBpm(-1.0),
              ),
              SizedBox(width: tokens.spaceMd),
              Flexible(
                child: TextField(
                  controller: _bpmController,
                  onChanged: (_) => setState(() {}),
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
        _buildModeSelector(_keyMode, (mode) => _keyMode = mode),
        if (_keyMode != _ValueMode.keep) SizedBox(height: tokens.spaceLg),
        if (_keyMode == _ValueMode.detect) ...[
          if (_isSingleSample && _detectedAnalysis?.detectedKeyLabel != null) ...[
            Text(
              _detectedAnalysis!.detectedKeyLabel!,
              textAlign: TextAlign.center,
              style: tokens.heading.copyWith(fontSize: 24, color: tokens.accent),
            ),
            SizedBox(height: tokens.spaceXs),
            Text(
              'Detected key. Choose Set to adjust it.',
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
        ] else if (_keyMode == _ValueMode.set) ...[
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
          Wrap(
            alignment: WrapAlignment.center,
            crossAxisAlignment: WrapCrossAlignment.center,
            spacing: tokens.spaceXs,
            runSpacing: tokens.spaceSm,
            children: [
              Text('Octave', style: tokens.caption),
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
              _QuickPill(
                label: 'Major',
                selected: _keyScale == 'major',
                onTap: () => setState(() {
                  _keyScale = _keyScale == 'major' ? '' : 'major';
                }),
              ),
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
