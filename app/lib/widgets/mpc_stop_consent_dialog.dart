// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../studio_theme.dart';
import 'studio_chrome.dart';

/// True when the user lets TUISkinDeck stop the MPC application to change installed plug-ins.
Future<bool> showMpcStopConsent(BuildContext context, List<String> folders) async {
  final names = folders.map(p.posix.basename).join(', ');
  return await showDialog<bool>(
        context: context,
        barrierDismissible: false,
        builder: (dialog) {
          final tokens = dialog.studio;
          return StudioModal(
            title: 'Stop the MPC application?',
            titleIcon: Icons.warning_amber_rounded,
            width: 440,
            footer: Wrap(
              alignment: WrapAlignment.end,
              spacing: tokens.spaceSm,
              runSpacing: tokens.spaceSm,
              children: [
                TextButton(
                  autofocus: true,
                  onPressed: () => Navigator.of(dialog).pop(false),
                  child: const Text('Cancel'),
                ),
                FilledButton(
                  onPressed: () => Navigator.of(dialog).pop(true),
                  child: const Text('Stop MPC and continue'),
                ),
              ],
            ),
            child: SingleChildScrollView(
              child: Text(
                'This changes an installed plug-in ($names). Doing that while the MPC application '
                'runs crashes it.\n\nTUISkinDeck can stop the application, make the change and '
                'start it again. An unsaved project on the MPC is lost.',
                style: tokens.body,
              ),
            ),
          );
        },
      ) ??
      false;
}
