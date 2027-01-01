// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:convert';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/foundation.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';

import 'package:file_picker/file_picker.dart';
import 'package:material_ui/material_ui.dart';
import 'package:url_launcher/url_launcher.dart';

import 'core/skin_store.dart';
import 'core/studio_log.dart';
import 'diagnostic_log_dialog.dart';
import 'image_candidate.dart';
import 'platform/platform_info.dart';
import 'platform/skin_store_default.dart';
import 'widgets/studio_chrome.dart';

final issueScreenshotKey = GlobalKey();
const _defaultTitle = 'Issue';
const _maxImageBytes = 8 * 1024 * 1024;
const _clipboard = MethodChannel('studio/issue_screenshot');
bool _showingReporter = false;

Future<Uint8List?> _captureIssueScreen() async {
  await WidgetsBinding.instance.endOfFrame;
  final boundary = issueScreenshotKey.currentContext?.findRenderObject();
  if (boundary is! RenderRepaintBoundary || !boundary.hasSize || boundary.size.isEmpty) return null;
  final longest = boundary.size.longestSide;
  final ratio = math.min(2.0, 1920 / longest);
  final image = await boundary.toImage(pixelRatio: ratio);
  try {
    final data = await image.toByteData(format: ui.ImageByteFormat.png);
    if (data == null || data.lengthInBytes > _maxImageBytes) return null;
    return data.buffer.asUint8List(data.offsetInBytes, data.lengthInBytes);
  } finally {
    image.dispose();
  }
}

Future<void> showIssueReporter(
  BuildContext context, {
  String initialTitle = '',
  String initialDetails = '',
}) async {
  if (_showingReporter) return;
  _showingReporter = true;
  try {
    Uint8List? screenshot;
    try {
      screenshot = await _captureIssueScreen();
    } catch (error) {
      debugPrint('Issue screenshot unavailable: $error');
    }
    if (!context.mounted) return;
    await showDialog<void>(
      context: context,
      builder: (_) => _IssueReporter(initialTitle, initialDetails, screenshot),
    );
  } finally {
    _showingReporter = false;
  }
}

Uri skinStudioIssueUrl(String title, String body) =>
    Uri.https('github.com', '/Safian/TUISkinDeck/issues/new', {'title': title, 'body': body});

class _IssueReporter extends StatefulWidget {
  const _IssueReporter(this.initialTitle, this.initialDetails, this.screenshot);

  final String initialTitle, initialDetails;
  final Uint8List? screenshot;

  @override
  State<_IssueReporter> createState() => _IssueReporterState();
}

class _IssueReporterState extends State<_IssueReporter> {
  late final title = TextEditingController(
    text: widget.initialTitle.trim().isEmpty ? _defaultTitle : widget.initialTitle,
  );
  late final details = TextEditingController(text: widget.initialDetails);
  final drafts = <String, String>{};
  String? selected;
  late Uint8List? screenshot = widget.screenshot;
  bool busy = false;
  String? status;

  String get folder => storeJoin(storeRoot(), 'issue-reports');
  String get summary => title.text.trim().isEmpty ? _defaultTitle : title.text.trim();
  String get description {
    final text = details.text.trim();
    if (text.isEmpty) throw StateError('Enter a description.');
    return text;
  }

  Uint8List reportBytes() {
    final log = StudioLog.dump(limit: 100);
    return utf8.encode(
      jsonEncode({
        'version': 1,
        'title': summary,
        'details': description,
        if (screenshot != null) 'screenshot': base64Encode(screenshot!),
        if (log.isNotEmpty) 'diagnosticLog': log,
      }),
    );
  }

  bool get _clipboardSupported =>
      !kIsWeb &&
      (defaultTargetPlatform == TargetPlatform.iOS ||
          defaultTargetPlatform == TargetPlatform.macOS);

  @override
  void initState() {
    super.initState();
    run(loadDrafts);
  }

  @override
  void dispose() {
    title.dispose();
    details.dispose();
    super.dispose();
  }

  Future<void> run(Future<void> Function() task) async {
    if (busy) return;
    setState(() {
      busy = true;
      status = null;
    });
    try {
      await task();
    } catch (e) {
      if (mounted) setState(() => status = 'Issue report: $e');
    } finally {
      if (mounted) setState(() => busy = false);
    }
  }

  Future<void> loadDrafts() async {
    final existing = <String, String>{};
    for (final path in (await appStore.list(folder)).reversed) {
      if (!path.endsWith('.json')) continue;
      try {
        final bytes = await appStore.read(path);
        if (bytes == null) continue;
        final json = jsonDecode(utf8.decode(bytes)) as Map<String, dynamic>;
        final savedTitle = json['title'], savedDetails = json['details'];
        if (savedTitle is! String || savedDetails is! String) continue;
        final firstLine = savedDetails.split('\n').first.trim();
        existing[path] = savedTitle == _defaultTitle && firstLine.isNotEmpty
            ? '$_defaultTitle · $firstLine'
            : savedTitle;
      } on FormatException {
        continue;
      } on TypeError {
        continue;
      }
    }
    if (mounted) {
      setState(() {
        drafts
          ..clear()
          ..addAll(existing);
      });
    }
  }

  Future<void> openDraft(String path) async {
    final bytes = await appStore.read(path);
    if (bytes == null) throw StateError('This local draft is missing.');
    final json = jsonDecode(utf8.decode(bytes)) as Map<String, dynamic>;
    final png = json['screenshot'] as String?;
    if (!mounted) return;
    setState(() {
      selected = path;
      title.text = json['title'] as String;
      details.text = json['details'] as String;
      screenshot = png == null ? null : base64Decode(png);
    });
  }

  Future<void> attachScreenshot() async {
    final selection = await FilePicker.platform.pickFiles(
      type: FileType.custom,
      allowedExtensions: const ['png', 'jpg', 'jpeg', 'webp'],
      withData: true,
    );
    final source = selection?.files.single.bytes;
    if (source == null || !mounted) return;
    if (source.length > _maxImageBytes) throw StateError('Choose an image up to 8 MB.');
    final png = (await normalizeArtwork(source)).bytes;
    if (png.length > _maxImageBytes) throw StateError('The PNG exceeds 8 MB.');
    if (mounted) setState(() => screenshot = png);
  }

  Future<bool> _saveFile(String name, String extension, Uint8List bytes) async {
    final path = await FilePicker.platform.saveFile(
      dialogTitle: 'Save $name',
      fileName: '$name.$extension',
      type: FileType.custom,
      allowedExtensions: [extension],
      bytes: isDesktop ? null : bytes,
    );
    if (kIsWeb) return true;
    if (path == null) return false;
    if (isDesktop) {
      final destination = path.toLowerCase().endsWith('.$extension') ? path : '$path.$extension';
      await appStore.writeNew(destination, bytes);
    }
    return true;
  }

  Future<void> exportScreenshot() async {
    final bytes = screenshot;
    if (bytes != null && await _saveFile('studio-screenshot', 'png', bytes) && mounted) {
      setState(() => status = 'Screenshot saved.');
    }
  }

  Future<void> exportReport() async {
    if (await _saveFile('studio-issue', 'json', reportBytes()) && mounted) {
      setState(() => status = 'Report file saved.');
    }
  }

  Future<void> save() async {
    final bytes = reportBytes();
    final path = selected ?? storeJoin(folder, '${DateTime.now().microsecondsSinceEpoch}.json');
    if (selected == null) {
      await appStore.writeNew(path, bytes);
    } else {
      await appStore.write(path, bytes);
    }
    if (!mounted) return;
    setState(() {
      selected = path;
      title.text = summary;
      status = 'Saved in local drafts.';
    });
    await loadDrafts();
  }

  Future<void> openGitHub() async {
    final uri = skinStudioIssueUrl(summary, description);
    if (uri.toString().length > 7500) {
      throw StateError('Shorten the report before opening GitHub.');
    }
    String? saveError;
    Future<void> saveDraft() async {
      try {
        await save();
      } catch (error) {
        saveError = 'Local draft could not be saved: $error';
      }
    }

    if (!kIsWeb) await saveDraft();
    final image = screenshot;
    var copied = false;
    if (_clipboardSupported && image != null) {
      try {
        copied = await _clipboard.invokeMethod<bool>('copyPng', image) ?? false;
      } on PlatformException {
        // The PNG export is available if the system clipboard refuses it.
      } on MissingPluginException {
        // Older native runners can still open GitHub.
      }
    }
    // Launch directly on the original user gesture on the web.
    if (!await launchUrl(uri, mode: LaunchMode.externalApplication, webOnlyWindowName: '_blank')) {
      throw StateError(['Could not open GitHub.', if (saveError != null) saveError].join(' '));
    }
    if (kIsWeb) await saveDraft();
    if (mounted) {
      setState(
        () => status = [
          saveError ?? 'Saved in local drafts.',
          if (image != null)
            copied
                ? 'Screenshot copied. Paste it into the GitHub description.'
                : 'Attach the PNG in GitHub. Use Save PNG to export it.',
        ].join(' '),
      );
    }
  }

  @override
  Widget build(BuildContext context) => PopScope(
    canPop: !busy,
    child: StudioModal(
      title: 'Report a TUISkinDeck issue',
      titleIcon: Icons.bug_report_outlined,
      width: 540,
      canClose: !busy,
      footer: Wrap(
        spacing: 8,
        runSpacing: 8,
        alignment: WrapAlignment.end,
        children: [
          TextButton(
            onPressed: busy ? null : () => run(exportReport),
            child: const Text('Export file'),
          ),
          OutlinedButton(
            onPressed: busy ? null : () => run(openGitHub),
            child: const Text('Open GitHub'),
          ),
          FilledButton(
            onPressed: busy ? null : () => run(save),
            child: const Text('Save locally'),
          ),
        ],
      ),
      child: SingleChildScrollView(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            if (drafts.isNotEmpty) ...[
              Row(
                children: [
                  Expanded(
                    child: DropdownButtonFormField<String>(
                      isExpanded: true,
                      initialValue: drafts.containsKey(selected) ? selected : null,
                      decoration: const InputDecoration(hintText: 'Open a local draft'),
                      items: [
                        for (final item in drafts.entries)
                          DropdownMenuItem(
                            value: item.key,
                            child: Text(item.value, overflow: TextOverflow.ellipsis),
                          ),
                      ],
                      onChanged: busy
                          ? null
                          : (path) {
                              if (path != null) run(() => openDraft(path));
                            },
                    ),
                  ),
                  const SizedBox(width: 8),
                  TextButton(
                    onPressed: busy
                        ? null
                        : () => setState(() {
                            selected = null;
                            title.text = _defaultTitle;
                            details.clear();
                            screenshot = widget.screenshot;
                            status = null;
                          }),
                    child: const Text('New'),
                  ),
                ],
              ),
              const SizedBox(height: 12),
            ],
            TextField(
              controller: title,
              enabled: !busy,
              maxLength: 160,
              decoration: const InputDecoration(labelText: 'Title'),
            ),
            const SizedBox(height: 8),
            TextField(
              controller: details,
              enabled: !busy,
              minLines: 3,
              maxLines: 7,
              maxLength: 6000,
              decoration: const InputDecoration(
                labelText: 'Description',
                hintText: 'Steps to reproduce, what happened, and what you expected',
              ),
            ),
            const SizedBox(height: 8),
            if (screenshot != null)
              Container(
                padding: const EdgeInsets.all(8),
                decoration: BoxDecoration(
                  color: Theme.of(context).colorScheme.surfaceContainerLowest,
                  borderRadius: BorderRadius.circular(8),
                  border: Border.all(color: Theme.of(context).colorScheme.outlineVariant),
                ),
                child: Column(
                  children: [
                    ClipRRect(
                      borderRadius: BorderRadius.circular(6),
                      child: Image.memory(screenshot!, height: 110, fit: BoxFit.contain),
                    ),
                    const SizedBox(height: 6),
                    Wrap(
                      spacing: 6,
                      children: [
                        TextButton(
                          onPressed: busy ? null : () => run(attachScreenshot),
                          child: const Text('Replace'),
                        ),
                        TextButton(
                          onPressed: busy ? null : () => run(exportScreenshot),
                          child: const Text('Save PNG'),
                        ),
                        TextButton(
                          onPressed: busy ? null : () => setState(() => screenshot = null),
                          child: const Text('Remove'),
                        ),
                      ],
                    ),
                  ],
                ),
              )
            else
              Wrap(
                spacing: 8,
                children: [
                  OutlinedButton.icon(
                    onPressed: busy ? null : () => run(attachScreenshot),
                    icon: const Icon(Icons.image_outlined, size: 16),
                    label: const Text('Choose screenshot'),
                  ),
                  OutlinedButton.icon(
                    onPressed: busy ? null : () => showDiagnosticLog(context),
                    icon: const Icon(Icons.receipt_long_outlined, size: 16),
                    label: const Text('Diagnostic log'),
                  ),
                ],
              ),
            if (screenshot != null) ...[
              const SizedBox(height: 6),
              Align(
                alignment: Alignment.centerLeft,
                child: TextButton.icon(
                  onPressed: busy ? null : () => showDiagnosticLog(context),
                  icon: const Icon(Icons.receipt_long_outlined, size: 16),
                  label: const Text('Diagnostic log'),
                ),
              ),
              Text(
                _clipboardSupported
                    ? 'Open GitHub copies the screenshot. Paste it into the description before submitting.'
                    : 'Use Save PNG, then attach it in the GitHub form.',
                style: Theme.of(context).textTheme.bodySmall?.copyWith(
                  color: Theme.of(context).colorScheme.onSurfaceVariant,
                ),
              ),
            ],
            if (status != null) ...[
              const SizedBox(height: 8),
              Text(status!, style: Theme.of(context).textTheme.bodySmall),
            ],
            if (busy) ...[
              const SizedBox(height: 8),
              const LinearProgressIndicator(),
            ],
          ],
        ),
      ),
    ),
  );
}
