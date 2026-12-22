// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:code_assets/code_assets.dart';
import 'package:hooks/hooks.dart';
import 'package:native_toolchain_c/native_toolchain_c.dart';

Future<void> main(List<String> args) => build(args, (input, output) async {
  if (!input.config.buildCodeAssets) return;
  await CBuilder.library(
    name: 'studio_materials',
    assetName: 'studio_materials.dart',
    language: Language.cpp,
    std: 'c++17',
    sources: ['native/studio_materials.cpp'],
  ).run(input: input, output: output);
});
