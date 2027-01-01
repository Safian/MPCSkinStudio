// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../../core/lossless_json.dart' show CoreError;
import '../../mpc/mpc_remote_models.dart';
import '../../studio_theme.dart';
import '../../widgets/studio_chrome.dart';
import 'stem_separator.dart';

/// Opens the audio stem separation modal for an MPC or local audio file.
/// Returns the [StemSeparationResult] when completed, or `null` if cancelled.
Future<StemSeparationResult?> showStemSeparationDialog(
  BuildContext context, {
  required String? endpoint,
  required MpcFileEntry entry,
  bool isLocal = false,
}) {
  return showDialog<StemSeparationResult>(
    context: context,
    barrierDismissible: false,
    builder: (dialogContext) => _StemSeparationDialog(
      endpoint: endpoint,
      entry: entry,
      isLocal: isLocal,
    ),
  );
}

class _StemSeparationDialog extends StatefulWidget {
  const _StemSeparationDialog({
    required this.endpoint,
    required this.entry,
    required this.isLocal,
  });

  final String? endpoint;
  final MpcFileEntry entry;
  final bool isLocal;

  @override
  State<_StemSeparationDialog> createState() => _StemSeparationDialogState();
}

class _StemSeparationDialogState extends State<_StemSeparationDialog> {
  StemEngineStatus? _engineStatus;
  bool _checkingEngine = true;
  bool _copiedHint = false;

  final Set<StemTrack> _selectedStems = Set<StemTrack>.from(StemTrack.values);
  StemQuality _quality = StemQuality.fast;
  bool _createSubfolder = true;

  bool _running = false;
  String _statusText = '';
  double? _progress;
  BatchCancelToken? _cancelToken;
  String? _errorMessage;
  StemSeparationResult? _result;

  String get _baseName => p.posix.basenameWithoutExtension(widget.entry.name);

  @override
  void initState() {
    super.initState();
    unawaited(_loadEngineStatus());
  }

  Future<void> _loadEngineStatus() async {
    setState(() {
      _checkingEngine = true;
      _errorMessage = null;
    });
    final status = await checkStemEngine();
    if (!mounted) return;
    setState(() {
      _engineStatus = status;
      _checkingEngine = false;
    });
  }

  Future<void> _copyInstallHint(String command) async {
    await Clipboard.setData(ClipboardData(text: command));
    if (!mounted) return;
    setState(() => _copiedHint = true);
    await Future<void>.delayed(const Duration(seconds: 2));
    if (!mounted) return;
    setState(() => _copiedHint = false);
  }

  void _toggleStem(StemTrack track) {
    if (_running) return;
    setState(() {
      if (_selectedStems.contains(track)) {
        _selectedStems.remove(track);
      } else {
        _selectedStems.add(track);
      }
    });
  }

  Future<void> _startSeparation() async {
    if (_running || _selectedStems.isEmpty) return;
    if (!widget.isLocal && (widget.endpoint == null || widget.endpoint!.isEmpty)) {
      setState(() => _errorMessage = 'No MPC device connected.');
      return;
    }

    final token = BatchCancelToken();
    setState(() {
      _running = true;
      _cancelToken = token;
      _errorMessage = null;
      _statusText = 'Starting…';
      _progress = null;
    });

    try {
      final result = widget.isLocal
          ? await separateLocalAudioToStems(
              localFilePath: widget.entry.remotePath,
              selectedStems: Set<StemTrack>.from(_selectedStems),
              quality: _quality,
              createSubfolder: _createSubfolder,
              cancelToken: token,
              onProgress: (status, progress) {
                if (!mounted) return;
                setState(() {
                  _statusText = status;
                  _progress = progress;
                });
              },
            )
          : await separateMpcAudioToStems(
              endpoint: widget.endpoint!,
              entry: widget.entry,
              selectedStems: Set<StemTrack>.from(_selectedStems),
              quality: _quality,
              createSubfolder: _createSubfolder,
              cancelToken: token,
              onProgress: (status, progress) {
                if (!mounted) return;
                setState(() {
                  _statusText = status;
                  _progress = progress;
                });
              },
            );

      if (!mounted) return;
      setState(() {
        _running = false;
        _cancelToken = null;
        _result = result;
      });
    } on MpcTransferCancelled {
      if (!mounted) return;
      setState(() {
        _running = false;
        _cancelToken = null;
        _statusText = '';
        _progress = null;
        _errorMessage = 'Cancelled.';
      });
    } on CoreError catch (error) {
      if (!mounted) return;
      setState(() {
        _running = false;
        _cancelToken = null;
        _errorMessage = error.message;
      });
    } catch (error) {
      if (!mounted) return;
      setState(() {
        _running = false;
        _cancelToken = null;
        _errorMessage = error.toString();
      });
    }
  }

  void _cancelRun() {
    _cancelToken?.cancel();
    setState(() => _statusText = 'Stopping…');
  }

  String _formatDuration(int durationMs) {
    final seconds = durationMs / 1000.0;
    if (seconds < 60) {
      return '${seconds.toStringAsFixed(1)}s';
    }
    final mins = seconds ~/ 60;
    final rem = (seconds % 60).round();
    return '${mins}m ${rem}s';
  }

  static IconData _stemIcon(StemTrack track) => switch (track) {
    StemTrack.vocals => Icons.mic_none,
    StemTrack.drums => Icons.album_outlined,
    StemTrack.bass => Icons.graphic_eq,
    StemTrack.other => Icons.piano,
  };

  static String _qualityLabel(StemQuality quality) => switch (quality) {
    StemQuality.fast => 'Fast',
    StemQuality.high => 'Studio',
  };

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final status = _engineStatus;
    final engineAvailable = status?.available ?? false;
    final canStart =
        !_checkingEngine &&
        !_running &&
        engineAvailable &&
        _selectedStems.isNotEmpty &&
        (widget.isLocal || (widget.endpoint != null && widget.endpoint!.isNotEmpty));

    return StudioModal(
      title: 'Separate Stems',
      titleIcon: Icons.graphic_eq,
      width: 480,
      canClose: !_running,
      onClose: () => Navigator.of(context).pop(_result),
      footer: _buildFooter(context, canStart: canStart),
      child: SingleChildScrollView(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            _buildSampleSubtitle(tokens),
            if (_checkingEngine) ...[
              SizedBox(height: tokens.spaceMd),
              _buildCheckingBanner(tokens),
            ] else if (status != null && !status.available) ...[
              SizedBox(height: tokens.spaceMd),
              _buildUnavailableCard(tokens, status),
            ],
            SizedBox(height: tokens.spaceMd),
            if (_result != null)
              _buildSuccessSummary(tokens, _result!)
            else ...[
              _buildStemPadGrid(tokens),
              SizedBox(height: tokens.spaceLg),
              _buildQualitySelector(tokens),
              SizedBox(height: tokens.spaceSm),
              SwitchListTile(
                contentPadding: EdgeInsets.zero,
                dense: true,
                title: Text(
                  'Save in "${_baseName}_Stems" folder',
                  style: tokens.body,
                ),
                value: _createSubfolder,
                onChanged: _running ? null : (v) => setState(() => _createSubfolder = v),
              ),
              if (_running) ...[
                SizedBox(height: tokens.spaceMd),
                _buildProgressCard(tokens),
              ],
              if (_errorMessage != null) ...[
                SizedBox(height: tokens.spaceMd),
                _buildErrorBanner(tokens, _errorMessage!),
              ],
            ],
          ],
        ),
      ),
    );
  }

  Widget _buildSampleSubtitle(StudioTokens tokens) {
    return Row(
      children: [
        Icon(Icons.audio_file_outlined, size: 15, color: tokens.textSecondary),
        SizedBox(width: tokens.spaceSm),
        Expanded(
          child: Text(
            widget.entry.name,
            style: tokens.caption,
            maxLines: 1,
            overflow: TextOverflow.ellipsis,
          ),
        ),
      ],
    );
  }

  Widget _buildCheckingBanner(StudioTokens tokens) {
    return Container(
      padding: EdgeInsets.symmetric(horizontal: tokens.spaceMd, vertical: 10),
      decoration: BoxDecoration(
        color: tokens.surface2,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: tokens.borderSubtle),
      ),
      child: Row(
        children: [
          const SizedBox(
            width: 14,
            height: 14,
            child: CircularProgressIndicator(strokeWidth: 2),
          ),
          SizedBox(width: tokens.spaceSm),
          Text('Checking computer readiness…', style: tokens.caption),
        ],
      ),
    );
  }

  Widget _buildUnavailableCard(StudioTokens tokens, StemEngineStatus status) {
    final hint = status.installHint;
    return Container(
      padding: EdgeInsets.all(tokens.spaceMd),
      decoration: BoxDecoration(
        color: tokens.surface2,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: tokens.warning.withValues(alpha: 0.45)),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Icon(Icons.info_outline, size: 18, color: tokens.warning),
              SizedBox(width: tokens.spaceSm),
              Expanded(
                child: Text(
                  'Not set up on this computer yet',
                  style: tokens.bodyStrong.copyWith(color: tokens.warning),
                ),
              ),
            ],
          ),
          const SizedBox(height: 6),
          Text(
            'Stems requires the Mac helper to separate audio on this computer.',
            style: tokens.caption,
          ),
          SizedBox(height: tokens.spaceSm),
          Row(
            children: [
              if (hint != null && hint.isNotEmpty)
                OutlinedButton.icon(
                  onPressed: () => unawaited(_copyInstallHint(hint)),
                  icon: Icon(
                    _copiedHint ? Icons.check : Icons.copy,
                    size: 15,
                    color: _copiedHint ? tokens.success : null,
                  ),
                  label: Text(_copiedHint ? 'Copied' : 'Copy setup command'),
                ),
              const Spacer(),
              TextButton.icon(
                onPressed: _running ? null : _loadEngineStatus,
                icon: const Icon(Icons.refresh, size: 15),
                label: const Text('Check again'),
              ),
            ],
          ),
        ],
      ),
    );
  }

  Widget _buildStemPadGrid(StudioTokens tokens) {
    return Column(
      children: [
        Row(
          children: [
            Expanded(
              child: _StemPad(
                icon: _stemIcon(StemTrack.vocals),
                label: StemTrack.vocals.label,
                selected: _selectedStems.contains(StemTrack.vocals),
                enabled: !_running,
                onTap: () => _toggleStem(StemTrack.vocals),
              ),
            ),
            SizedBox(width: tokens.spaceSm),
            Expanded(
              child: _StemPad(
                icon: _stemIcon(StemTrack.drums),
                label: StemTrack.drums.label,
                selected: _selectedStems.contains(StemTrack.drums),
                enabled: !_running,
                onTap: () => _toggleStem(StemTrack.drums),
              ),
            ),
          ],
        ),
        SizedBox(height: tokens.spaceSm),
        Row(
          children: [
            Expanded(
              child: _StemPad(
                icon: _stemIcon(StemTrack.bass),
                label: StemTrack.bass.label,
                selected: _selectedStems.contains(StemTrack.bass),
                enabled: !_running,
                onTap: () => _toggleStem(StemTrack.bass),
              ),
            ),
            SizedBox(width: tokens.spaceSm),
            Expanded(
              child: _StemPad(
                icon: _stemIcon(StemTrack.other),
                label: StemTrack.other.label,
                selected: _selectedStems.contains(StemTrack.other),
                enabled: !_running,
                onTap: () => _toggleStem(StemTrack.other),
              ),
            ),
          ],
        ),
      ],
    );
  }

  Widget _buildQualitySelector(StudioTokens tokens) {
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text('QUALITY', style: tokens.sectionHeader),
        SizedBox(height: tokens.spaceSm),
        SizedBox(
          width: double.infinity,
          child: SegmentedButton<StemQuality>(
            segments: [
              for (final preset in StemQuality.values)
                ButtonSegment<StemQuality>(
                  value: preset,
                  label: Text(_qualityLabel(preset)),
                ),
            ],
            selected: {_quality},
            onSelectionChanged: _running
                ? null
                : (selection) {
                    if (selection.isNotEmpty) {
                      setState(() => _quality = selection.first);
                    }
                  },
          ),
        ),
      ],
    );
  }

  Widget _buildProgressCard(StudioTokens tokens) {
    return Container(
      padding: EdgeInsets.all(tokens.spaceMd),
      decoration: BoxDecoration(
        color: tokens.surface2,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: tokens.borderSubtle),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Expanded(
                child: Text(
                  _statusText.isEmpty ? 'Working…' : _statusText,
                  style: tokens.bodyStrong,
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                ),
              ),
              if (_progress != null)
                Text(
                  '${(_progress! * 100).round()}%',
                  style: tokens.mono.copyWith(color: tokens.accent),
                ),
            ],
          ),
          SizedBox(height: tokens.spaceSm),
          LinearProgressIndicator(value: _progress),
        ],
      ),
    );
  }

  Widget _buildErrorBanner(StudioTokens tokens, String message) {
    return Container(
      padding: EdgeInsets.all(tokens.spaceMd),
      decoration: BoxDecoration(
        color: tokens.danger.withValues(alpha: 0.12),
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: tokens.danger.withValues(alpha: 0.45)),
      ),
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Icon(Icons.error_outline, size: 18, color: tokens.danger),
          SizedBox(width: tokens.spaceSm),
          Expanded(
            child: Text(
              message,
              style: tokens.body.copyWith(color: tokens.danger),
            ),
          ),
        ],
      ),
    );
  }

  Widget _buildSuccessSummary(StudioTokens tokens, StemSeparationResult result) {
    return Container(
      padding: EdgeInsets.all(tokens.spaceMd),
      decoration: BoxDecoration(
        color: tokens.success.withValues(alpha: 0.10),
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        border: Border.all(color: tokens.success.withValues(alpha: 0.40)),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Icon(Icons.check_circle_outline, size: 20, color: tokens.success),
              SizedBox(width: tokens.spaceSm),
              Expanded(
                child: Text(
                  'Done! Created ${result.stemPaths.length} stems in '
                  '${_formatDuration(result.durationMs)}',
                  style: tokens.bodyStrong.copyWith(color: tokens.success),
                ),
              ),
            ],
          ),
          SizedBox(height: tokens.spaceSm),
          for (final entry in result.stemPaths.entries)
            Padding(
              padding: const EdgeInsets.symmetric(vertical: 2),
              child: Row(
                children: [
                  Icon(_stemIcon(entry.key), size: 14, color: tokens.textSecondary),
                  const SizedBox(width: 8),
                  Expanded(
                    child: Text(
                      widget.isLocal
                          ? p.basename(entry.value)
                          : p.posix.basename(entry.value),
                      style: tokens.caption.copyWith(color: tokens.textPrimary),
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                    ),
                  ),
                ],
              ),
            ),
        ],
      ),
    );
  }

  Widget _buildFooter(BuildContext context, {required bool canStart}) {
    if (_result != null) {
      return Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          FilledButton(
            onPressed: () => Navigator.of(context).pop(_result),
            child: const Text('Done'),
          ),
        ],
      );
    }

    if (_running) {
      return Row(
        mainAxisAlignment: MainAxisAlignment.end,
        children: [
          OutlinedButton(
            onPressed: _cancelRun,
            child: const Text('Cancel'),
          ),
        ],
      );
    }

    return Row(
      mainAxisAlignment: MainAxisAlignment.end,
      children: [
        TextButton(
          onPressed: () => Navigator.of(context).pop(),
          child: const Text('Cancel'),
        ),
        const SizedBox(width: 8),
        FilledButton(
          onPressed: canStart ? () => unawaited(_startSeparation()) : null,
          child: const Text('Do It'),
        ),
      ],
    );
  }
}

class _StemPad extends StatelessWidget {
  const _StemPad({
    required this.icon,
    required this.label,
    required this.selected,
    required this.enabled,
    required this.onTap,
  });

  final IconData icon;
  final String label;
  final bool selected;
  final bool enabled;
  final VoidCallback onTap;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    return Material(
      color: selected ? tokens.accent.withValues(alpha: 0.16) : tokens.surface2,
      borderRadius: BorderRadius.circular(tokens.radiusMd),
      child: InkWell(
        onTap: enabled ? onTap : null,
        borderRadius: BorderRadius.circular(tokens.radiusMd),
        child: Container(
          height: 82,
          padding: EdgeInsets.all(tokens.spaceMd),
          decoration: BoxDecoration(
            borderRadius: BorderRadius.circular(tokens.radiusMd),
            border: Border.all(
              color: selected ? tokens.accent : tokens.borderSubtle,
              width: selected ? 1.5 : 1.0,
            ),
          ),
          child: Stack(
            children: [
              Align(
                alignment: Alignment.topRight,
                child: Container(
                  width: 8,
                  height: 8,
                  decoration: BoxDecoration(
                    shape: BoxShape.circle,
                    color: selected ? tokens.accent : tokens.borderStrong.withValues(alpha: 0.4),
                  ),
                ),
              ),
              Center(
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    Icon(
                      icon,
                      size: 24,
                      color: selected ? tokens.accent : tokens.textSecondary,
                    ),
                    const SizedBox(height: 6),
                    Text(
                      label,
                      style: tokens.bodyStrong.copyWith(
                        color: selected ? tokens.textPrimary : tokens.textSecondary,
                      ),
                    ),
                  ],
                ),
              ),
            ],
          ),
        ),
      ),
    );
  }
}
