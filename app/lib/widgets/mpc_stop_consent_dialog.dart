// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

/// True when the user lets TUISkinDeck stop the MPC application to change installed plug-ins.
Future<bool> showMpcStopConsent(BuildContext context, List<String> folders) async {
  final names = folders.map(p.posix.basename).join(', ');
  return await showDialog<bool>(
        context: context,
        barrierDismissible: false,
        builder: (dialog) => AlertDialog(
          title: const Text('Stop the MPC application?'),
          content: Text(
            'This changes an installed plug-in ($names). Doing that while the MPC application '
            'runs crashes it.\n\nTUISkinDeck can stop the application, make the change and start '
            'it again. An unsaved project on the MPC is lost.',
          ),
          actions: [
            TextButton(onPressed: () => Navigator.of(dialog).pop(false), child: const Text('Cancel')),
            FilledButton(
              onPressed: () => Navigator.of(dialog).pop(true),
              child: const Text('Stop MPC and continue'),
            ),
          ],
        ),
      ) ??
      false;
}
