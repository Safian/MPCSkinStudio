// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

/// The one entry point through which the application shell uses Skin Studio.
/// Nothing in the shell imports the editor or the skin library directly.
library;

import 'dart:async' show unawaited;

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:material_ui/material_ui.dart';

import '../../github_accounts.dart' show savedGitHubRepoCount;
import '../../github_picker_dialog.dart' show showAddGitHubRepoFlow;
import '../../last_skin.dart';
import '../../platform/project_share.dart';
import '../../projects.dart';
import '../../state/project_library_cubit.dart';
import '../../state/ui_effect_cubit.dart';
import 'recent_skins.dart';

/// The skin library page. [headerActions] follow the page's own actions.
Widget skinStudioHome({List<Widget> headerActions = const []}) =>
    ProjectsScreen(embedded: true, headerActions: headerActions);

/// Loads the saved skins.
void refreshSkins(BuildContext context) {
  context.read<ProjectLibraryCubit>().refresh();
  unawaited(loadLastSkin());
}

/// The row that leads back to the last edited skin.
Widget continueSkinCard({required VoidCallback onAllSkins}) =>
    ContinueSkinCard(onAllSkins: onAllSkins);

/// Previews of the recent skins.
Widget recentSkinsColumn({required VoidCallback onAllSkins}) =>
    RecentSkinsColumn(onAllSkins: onAllSkins);

/// Imports skins shared with the app from outside; call the result to stop.
VoidCallback? listenForSharedSkins(BuildContext context) => listenForSharedProjects(
  (name, bytes) async {
    if (!context.mounted) return;
    await context.read<ProjectLibraryCubit>().importSharedArchive(name, bytes);
  },
  onError: (failure) {
    if (!context.mounted) return;
    context.read<UiEffectCubit>().showError(failure, prefix: 'Could not import the shared skin:');
  },
);

Future<void> addSkinRepository(BuildContext context) async {
  await showAddGitHubRepoFlow(context);
}

Future<int> savedSkinRepositoryCount() => savedGitHubRepoCount();
