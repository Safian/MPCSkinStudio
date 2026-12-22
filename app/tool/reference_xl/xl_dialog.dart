// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';
import 'dart:typed_data';

import 'package:file_picker/file_picker.dart';
import 'package:flutter/foundation.dart' show mapEquals;
import 'package:material_ui/material_ui.dart';

import 'package:synthyboy_skin_studio/core/lossless_json.dart';
import 'package:synthyboy_skin_studio/core/plugin_export.dart';
import 'package:synthyboy_skin_studio/core/plugin_export_layout.dart';

import 'xl_device.dart';

import 'package:synthyboy_skin_studio/mpc/xl_plan.dart' show digest;

import 'xl_session.dart';

import 'package:synthyboy_skin_studio/core/bridge_types.dart';

export 'xl_session.dart' show xlLinked;

import 'package:synthyboy_skin_studio/mpc/xl_screen.dart';

bool get xlAvailable => Platform.isMacOS || Platform.isLinux;
Directory? _lastTools;

Future<String?> applyToXl(
  BuildContext context,
  Future<PluginExportPlan> Function() prepare,
  void Function() check,
) => showDialog<String>(
  context: context,
  barrierDismissible: false,
  builder: (_) => _XlDialog(prepare, check),
);

Future<Json?> newFromXl(BuildContext context) async {
  Json? record;
  await showDialog<String>(
    context: context,
    barrierDismissible: false,
    builder: (_) => _XlDialog(null, () {}, create: (r) => record = r),
  );
  return record;
}

class _XlDialog extends StatefulWidget {
  const _XlDialog(this.prepare, this.check, {this.create});
  final void Function(Json)? create;
  final Future<PluginExportPlan> Function()? prepare;
  final void Function() check;
  @override
  State<_XlDialog> createState() => _XlState();
}

class _XlState extends State<_XlDialog> {
  Directory? tools = _lastTools ?? toolsDirectory();
  bool busy = false, restore = false, temporary = true;
  bool get creating => widget.create != null;
  bool get linked => currentSession != null;
  Future<void> connect({bool backup = false}) async {
    if (busy || tools == null) return;
    setState(() {
      busy = true;
      error = null;
      photo = null;
      status = 'Connecting…';
    });
    Json? project;
    try {
      final xl = XlDevice(tools!, xlHost(tools!), progress);
      await xl.locked(() async {
        if (backup) {
          if (currentSession != null &&
              !currentSession!.directory.endsWith('/${await xl.identity()}')) {
            throw const CoreError('Wrong device or plugin build. Reconnect first.');
          }
          progress('Saving installed skin as a new Studio project…');
          final files = await checkedDownload(xl, await xl.active());
          project = await saveXlProject(files, backup: true);
          progress('Saved in Skin Projects · ${project!["name"]}');
          return;
        }
        final session = await XlSession.connect(xl);
        _lastTools = tools;
        if (creating) {
          progress('Creating editable project…');
          final current = session.changed
              ? await checkedDownload(xl, await xl.active())
              : session.original;
          project = await saveXlProject(current, backup: false);
        }
        progress('XL linked · original skin backed up locally.');
      }, touches: false);
      if (creating && project != null && mounted) {
        widget.create!(project!);
        Navigator.pop(context);
      }
    } on XlConflict catch (conflict) {
      if (!mounted) return;
      final reset = await showDialog<bool>(
        context: context,
        builder: (c) => AlertDialog(
          title: const Text('The XL skin changed outside Studio'),
          content: const Text(
            'Archive the previous session and reconnect to back up the current XL skin? Your previous ZIP stays on this computer. Nothing on the XL will be replaced.',
          ),
          actions: [
            TextButton(onPressed: () => Navigator.pop(c, false), child: const Text('Cancel')),
            FilledButton(
              onPressed: () => Navigator.pop(c, true),
              child: const Text('Archive session'),
            ),
          ],
        ),
      );
      if (reset == true) {
        try {
          await conflict.archiveJournal();
          progress('Previous backup retained. Connect again to start a new session.');
        } catch (_) {
          progress('Could not archive this session. Reconnect to check it again.');
        }
      } else {
        progress('Connection cancelled.');
      }
    } catch (e) {
      if (mounted) {
        setState(() {
          status = '';
          error = e is CoreError
              ? e.message
              : 'Could not save the XL skin. Check your connection and free space.';
        });
      }
    } finally {
      if (mounted) setState(() => busy = false);
    }
  }

  Future<void> disconnect() async {
    final session = currentSession;
    if (session == null || busy) return;
    final choice = await showDialog<String>(
      context: context,
      builder: (c) => AlertDialog(
        title: const Text('Disconnect MPC XL?'),
        scrollable: true,
        content: Text(
          session.preview
              ? 'A preview is installed on the XL. Restore the original or keep the current skin for use.'
              : 'Keep the installed skin or restore the original from the start of this session. The local backup stays available.',
        ),
        actions: [
          TextButton(onPressed: () => Navigator.pop(c), child: const Text('Cancel')),
          if (session.preview) ...[
            TextButton(
              onPressed: () => Navigator.pop(c, 'keep'),
              child: const Text('Keep installed skin'),
            ),
            FilledButton(
              onPressed: () => Navigator.pop(c, 'restore'),
              child: const Text('Restore original'),
            ),
          ] else ...[
            TextButton(
              onPressed: () => Navigator.pop(c, 'restore'),
              child: const Text('Restore original'),
            ),
            FilledButton(
              onPressed: () => Navigator.pop(c, 'keep'),
              child: const Text('Keep installed skin'),
            ),
          ],
        ],
      ),
    );
    if (!mounted || choice == null) return;
    if (choice == 'restore') {
      await run(original: true);
    } else {
      try {
        await session.disconnect();
        if (mounted) Navigator.pop(context, 'Disconnected · installed skin kept.');
      } catch (_) {
        if (mounted) setState(() => error = 'Could not close the local recovery record.');
      }
    }
  }

  String? error;
  String status = '';
  Uint8List? photo;

  void progress(String s) {
    if (mounted) setState(() => status = s);
  }

  Future<bool> review(XlScreen screen, List<String> files) async {
    final bytes = await screen.png();
    if (!mounted) return false;
    return await showDialog<bool>(
          context: context,
          barrierDismissible: false,
          builder: (c) => AlertDialog(
            title: Text(
              restore
                  ? 'Restore and disconnect?'
                  : temporary
                  ? 'Preview on MPC XL?'
                  : 'Apply Skin for use on XL?',
            ),
            scrollable: true,
            content: SizedBox(
              width: 560,
              child: Column(
                mainAxisSize: MainAxisSize.min,
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Center(
                    child: Image.memory(
                      bytes,
                      height: (MediaQuery.sizeOf(c).height * .38).clamp(120.0, 350.0),
                      fit: BoxFit.contain,
                    ),
                  ),
                  const SizedBox(height: 12),
                  const Text(
                    'Verify that SynthyBoy is selected, [NONE] is first and this is your only SynthyBoy instance. Leave the XL untouched during transfer.',
                  ),
                  const SizedBox(height: 8),
                  const Text(
                    'The instrument will unload. Unsaved sound settings will be lost. The installed skin will change for all projects.',
                  ),
                  const SizedBox(height: 12),
                  Text(
                    '${files.length} changed ${files.length == 1 ? 'file' : 'files'}',
                    style: Theme.of(c).textTheme.titleSmall,
                  ),
                  ConstrainedBox(
                    constraints: const BoxConstraints(maxHeight: 150),
                    child: SingleChildScrollView(child: SelectableText(files.join('\n'))),
                  ),
                ],
              ),
            ),
            actions: [
              TextButton(onPressed: () => Navigator.pop(c, false), child: const Text('Cancel')),
              FilledButton(
                onPressed: () => Navigator.pop(c, true),
                child: Text(
                  restore
                      ? 'Restore and disconnect'
                      : temporary
                      ? 'Preview and reload'
                      : 'Apply Skin',
                ),
              ),
            ],
          ),
        ) ??
        false;
  }

  Future<void> run({bool original = false, bool preview = false}) async {
    restore = original;
    temporary = preview;
    if (busy || tools == null) return;
    setState(() {
      busy = true;
      error = null;
      photo = null;
      status = 'Preparing preview…';
    });
    bool unloaded = false, switched = false;
    try {
      final source = restore ? null : await (await widget.prepare!()).runtimeSnapshot();
      if (!mounted) return;
      final xl = XlDevice(tools!, xlHost(tools!), progress);
      await xl.locked(() async {
        final session = await XlSession.connect(xl);
        progress('Comparing installed artwork and controls…');
        final installed = await xl.active();
        if (treeId(installed) != session.installed) {
          throw const CoreError('XL changed during review.');
        }
        final PluginFiles changes = await xl.changes(source ?? session.original, installed);
        final expected = restore
            ? hashes(session.original)
            : {...installed, for (final e in changes.entries) e.key: digest(e.value)};
        final names = {
          ...installed.keys,
          ...expected.keys,
        }.where((k) => installed[k] != expected[k]).toList()..sort();
        if (names.isEmpty) {
          if (restore) {
            await session.disconnect();
            if (mounted) Navigator.pop(context, 'Disconnected · original skin already installed.');
          } else if (!temporary) {
            await session.complete(installed, false);
            progress('Applied · this skin is already installed on the XL.');
          } else {
            progress('The installed skin already matches.');
          }
          return;
        }
        var menu = await xl.screen();
        // Track Edit may already be visible after a prior preview. Ask before
        // entering the chooser and recheck both visible header and footer.
        if (!menu.menu(true) && loaded(menu)) {
          final header = menu;
          final snapshot = await header.png();
          if (!mounted) return;
          final open = await showDialog<bool>(
            context: context,
            builder: (c) => AlertDialog(
              title: const Text('Open the plugin chooser?'),
              scrollable: true,
              content: SizedBox(
                width: 510,
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    Image.memory(snapshot),
                    const Text(
                      'Continue only if this is Track Edit with SynthyBoy in the plugin field at the top.',
                    ),
                  ],
                ),
              ),
              actions: [
                TextButton(onPressed: () => Navigator.pop(c, false), child: const Text('Cancel')),
                FilledButton(
                  onPressed: () => Navigator.pop(c, true),
                  child: const Text('Open chooser'),
                ),
              ],
            ),
          );
          if (open != true || !mounted) {
            progress('Cancelled.');
            return;
          }
          menu = await xl.tap(
            467,
            67,
            (s) =>
                loaded(s) &&
                s.sameArea(header, 4, 10, 676, 82) &&
                s.sameArea(header, 10, 745, 1250, 50),
          );
        }
        if (!menu.menu(true)) {
          throw const CoreError(
            'Open the plugin chooser in Track Edit. Use Manufacturer view with only the SynthyBoy group expanded, [NONE] first and SynthyBoy selected.',
          );
        }
        if (!await review(menu, names)) {
          progress('Cancelled. The installed skin was left in place.');
          return;
        }
        if (!mounted) return;
        if (!restore) widget.check();
        {
          progress('Staging and verifying ${changes.length} files…');
          await xl.stage(changes, remove: installed.keys.toSet().difference(expected.keys.toSet()));
          if (!mapEquals(expected, await xl.staged())) {
            throw const CoreError('Staged files differ. Apply cancelled.');
          }
        }
        if (!mapEquals(installed, await xl.active())) {
          throw const CoreError('XL files changed during review. Check again.');
        }
        if (!mounted) return;
        if (!restore) widget.check();
        if (!restore) {
          final current = await widget.prepare!();
          if (current.fileCount != source!.length) {
            throw const CoreError('Source changed during review.');
          }
        }
        if (!mounted) return;
        progress('Unloading SynthyBoy…');
        final blank = await xl.tap(270, 115, (s) => s.menu(true) && s.sameMenu(menu));
        unloaded = true;
        if (!blank.blankTrack) throw const CoreError('Could not confirm an empty plugin slot.');
        progress('Switching the skin folder…');
        await session.prepare(expected, temporary);
        await xl.swap();
        switched = true;
        if (!mapEquals(expected, await xl.active())) {
          throw const CoreError('Installed files differ. Reconnect to recover the original.');
        }
        await session.complete(expected, temporary);
        progress('Reloading SynthyBoy…');
        final selector = await xl.tap(
          467,
          67,
          (s) => s.blankTrack && s.sameArea(blank, 365, 12, 320, 81),
        );
        if (!selector.menu(false) || !selector.sameRows(menu)) {
          throw const CoreError('Plugin list changed. Select SynthyBoy manually.');
        }
        var result = await xl.tap(353, 533, (s) => s.menu(false) && s.sameMenu(selector));
        for (var i = 0; i < 5 && !loaded(result); i++) {
          await Future<void>.delayed(const Duration(milliseconds: 600));
          result = await xl.screen();
        }
        if (!loaded(result)) {
          throw const CoreError('Could not confirm Track Edit. Check the XL before retrying.');
        }
        unloaded = false;
        if (restore) {
          await session.disconnect();
          if (mounted) Navigator.pop(context, 'Disconnected · original skin restored.');
          return;
        }
        final bytes = await result.png();
        if (mounted) setState(() => photo = bytes);
        progress(
          '${temporary ? "Preview installed" : "Skin applied"} · ${names.length} ${names.length == 1 ? 'file' : 'files'} changed. Check the result on your XL.',
        );
      });
    } catch (e) {
      if (mounted) {
        setState(() {
          status = '';
          error =
              '${switched ? "Skin switched. The previous skin remains available. " : ""}${unloaded ? "Check the slot and load SynthyBoy if empty. " : ""}${e is CoreError ? e : "XL operation interrupted. Check the connection, tools and device state before retrying."}';
        });
      }
    } finally {
      if (mounted) setState(() => busy = false);
    }
  }

  bool loaded(XlScreen s) => s.trackLoaded;

  @override
  Widget build(BuildContext context) => PopScope<String>(
    canPop: !busy,
    child: AlertDialog(
      title: Text(creating || !linked ? 'Connect to MPC' : 'MPC XL · SynthyBoy'),
      scrollable: true,
      content: SizedBox(
        width: 510,
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            const Text('SynthyBoy  •  MPC OS 3.11.0.12  •  Experimental'),
            const SizedBox(height: 12),
            if (creating || !linked) ...[
              Text(
                creating
                    ? 'Start a new editable project from the skin installed on your XL. Studio saves the original separately before editing.'
                    : 'Keep your open project. Connect to save the original XL skin before your first preview.',
              ),
              const SizedBox(height: 12),
              OutlinedButton.icon(
                icon: const Icon(Icons.folder_open),
                label: Text(
                  tools == null ? 'Choose trusted mpc-tools folder' : 'Change mpc-tools folder',
                ),
                onPressed: busy || linked
                    ? null
                    : () async {
                        final path = await FilePicker.platform.getDirectoryPath(
                          dialogTitle: 'Choose trusted XL tools and devices.env',
                        );
                        if (mounted && path != null) {
                          setState(() {
                            tools = _lastTools = Directory(path);
                            error = null;
                          });
                        }
                      },
              ),
              if (tools != null) Text(tools!.path, style: Theme.of(context).textTheme.bodySmall),
            ] else ...[
              Text(
                currentSession!.preview
                    ? 'Preview installed · choose what to keep on disconnect'
                    : 'Original skin backed up locally',
                style: Theme.of(context).textTheme.titleSmall,
              ),
              SelectableText(currentSession!.archive, style: Theme.of(context).textTheme.bodySmall),
              const SizedBox(height: 8),
              OutlinedButton.icon(
                onPressed: busy ? null : () => connect(backup: true),
                icon: const Icon(Icons.save_alt),
                label: const Text('Save MPC backup to Skin Projects'),
              ),
              const Divider(height: 24),
              const Text(
                'Stop playback. In a saved test project with one SynthyBoy, open SynthyBoy in Track Edit. In the plugin chooser keep [NONE] first and only the SynthyBoy group expanded.',
              ),
              const SizedBox(height: 8),
              const Text(
                'Preview changes the installed skin until you restore it. Apply Skin keeps it for use. Closing this panel keeps the session open.',
              ),
            ],
            const SizedBox(height: 12),
            const Text(
              'Use a trusted studio network or direct USB network connection. Screen capture adds load to the MPC, may cause audio dropouts and can reveal project names. No internet required.',
            ),
            if (busy) ...[const SizedBox(height: 12), const LinearProgressIndicator()],
            if (status.isNotEmpty)
              Padding(padding: const EdgeInsets.only(top: 10), child: Text(status)),
            if (error != null)
              SelectableText(error!, style: TextStyle(color: Theme.of(context).colorScheme.error)),
            if (photo != null) ...[
              Image.memory(photo!),
              const Text('Host screen • separate GPU graphics omitted'),
            ],
          ],
        ),
      ),
      actions: [
        TextButton(
          onPressed: busy ? null : () => Navigator.pop(context, photo == null ? null : status),
          child: const Text('Close'),
        ),
        if (!linked || creating)
          FilledButton(
            onPressed: busy || tools == null ? null : () => connect(),
            child: Text(creating ? 'Connect & open' : 'Connect to MPC'),
          )
        else ...[
          TextButton(onPressed: busy ? null : disconnect, child: const Text('Disconnect…')),
          OutlinedButton(
            onPressed: busy ? null : () => run(preview: true),
            child: const Text('Preview on XL'),
          ),
          FilledButton(onPressed: busy ? null : () => run(), child: const Text('Apply Skin')),
        ],
      ],
    ),
  );
}
