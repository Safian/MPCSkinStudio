// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:path/path.dart' as p;
import 'package:synthyboy_skin_studio/core/dart_bridge.dart';
import 'package:synthyboy_skin_studio/core/skin_core.dart';
import 'package:synthyboy_skin_studio/core/skin_store_io.dart';
import 'package:synthyboy_skin_studio/plugin_preview_provider.dart';
import 'package:synthyboy_skin_studio/routing_bridge.dart';
import 'package:synthyboy_skin_studio/studio_runtime.dart';

class _CustomPluginPreviewProvider implements PluginPreviewProvider {
  _CustomPluginPreviewProvider({required this.id, required this.regions, this.palette});

  @override
  final String id;
  final List<Json> regions;
  final Json? palette;
  final calls = <String>[];

  @override
  bool supports(String method, Json args) {
    if (method == 'gpuPreviewOptions' || method == 'renderGpuPreview') {
      return args['adapter'] != 'generic';
    }
    return const {'catalogue', 'colourRoles', 'deviceReference'}.contains(method);
  }

  @override
  Future<dynamic> call(String method, Json args) async {
    calls.add(method);
    switch (method) {
      case 'gpuPreviewOptions':
        return {
          'kinds': ['custom-osc'],
          'preferred': 'custom-osc',
        };
      case 'renderGpuPreview':
        return {'kind': args['kind'], 'provider': id};
      case 'catalogue':
        return [
          {'id': '$id-knob'},
        ];
      case 'colourRoles':
        return {'accent': '#112233'};
      case 'deviceReference':
        return await deviceReference((args['name'] as String?) ?? '');
      default:
        throw BridgeException('Unsupported custom operation: $method');
    }
  }

  @override
  Future<List<Json>> fixtureRegions(String screenName) async => regions;

  @override
  Future<Json?> referencePalette() async => palette;

  @override
  Future<Json> deviceReference(String name) async => {
    'available': ['play'],
    'image': null,
  };

  @override
  Future<Json> validateSchemas(SkinStore store, String source, Json report) async => {
    ...report,
    'scope': 'custom-$id-schema',
    'valid': true,
  };
}

void main() {
  test('EmptyPluginPreviewProvider runs generic workflows without a reference root', () async {
    final scratch = await Directory.systemTemp.createTemp('empty-provider-');
    addTearDown(() => scratch.delete(recursive: true));
    final store = IoSkinStore();
    final bridge = RoutingBridge(
      DartToolBridge(store, SdkKit([])),
      StudioRuntime.discover(),
      previewProvider: const EmptyPluginPreviewProvider(),
    );

    final source = p.join(scratch.path, 'skin');
    await bridge.call('blankSkin', {'output': source});
    final opened = await bridge.call('openGeneric', {'source': source}) as Json;
    expect(opened['screens'], isNotEmpty);

    final output = p.join(scratch.path, 'edited');
    final edited = await bridge.call('applyEdits', {
      'source': source,
      'output': output,
      'revision': opened['revision'],
      'tab': 0,
      'screen': 0,
      'adapter': 'generic',
      'edits': [
        {'op': 'setBackgroundColour', 'colour': 'ff112233'},
      ],
    }) as Json;
    expect(edited['output'], output);

    final projection =
        await bridge.call('renderProjection', {'source': output, 'tab': 0, 'screen': 0}) as Json;
    expect(projection['fixtureRegions'], isEmpty);
    expect(projection['palette'], isEmpty);

    final genericProjection =
        await bridge.call('renderProjection', {
              'source': output,
              'tab': 0,
              'screen': 0,
              'adapter': 'generic',
            })
            as Json;
    expect(genericProjection['fixtureRegions'], isEmpty);

    expect(await bridge.call('catalogue'), isEmpty);
    expect(await bridge.call('colourRoles'), isEmpty);
    final device = await bridge.call('deviceReference', {'name': 'Play'}) as Json;
    expect(device['available'], isEmpty);
    expect(device['image'], isNull);

    await expectLater(
      bridge.call('validate', {'source': output, 'requireSchema': true}),
      throwsA(isA<BridgeException>()),
    );
    await expectLater(
      bridge.call('gpuPreviewOptions', {'tab': 'Play'}),
      throwsA(isA<BridgeException>()),
    );
    await expectLater(bridge.call('studioReference'), throwsA(isA<BridgeException>()));
  });

  test('RoutingBridge delegates plugin-specific operations to a custom provider', () async {
    final scratch = await Directory.systemTemp.createTemp('custom-provider-');
    addTearDown(() => scratch.delete(recursive: true));
    final store = IoSkinStore();
    final provider = _CustomPluginPreviewProvider(
      id: 'acme-synth',
      regions: [
        {
          'id': 'custom-view',
          'kind': 'custom-osc',
          'rect': [10, 20, 100, 50],
        },
      ],
      palette: {
        'version': 1,
        'colors': {'accent': '#112233'},
      },
    );
    final bridge = RoutingBridge(
      DartToolBridge(store, SdkKit([])),
      StudioRuntime.discover(),
      previewProvider: provider,
    );

    final source = p.join(scratch.path, 'skin');
    await bridge.call('blankSkin', {'output': source});

    final options = await bridge.call('gpuPreviewOptions', {'tab': 'Play'}) as Json;
    expect(options['kinds'], ['custom-osc']);
    expect(options['preferred'], 'custom-osc');

    final genericOptions =
        await bridge.call('gpuPreviewOptions', {
              'tab': 'Play',
              'source': source,
              'adapter': 'generic',
            })
            as Json;
    expect(genericOptions['views'], isEmpty);
    expect(provider.calls, ['gpuPreviewOptions']);

    final projection =
        await bridge.call('renderProjection', {'source': source, 'tab': 0, 'screen': 0}) as Json;
    expect(projection['fixtureRegions'], hasLength(1));
    expect((projection['fixtureRegions'] as List).single['id'], 'custom-view');
    expect((projection['palette'] as Json)['roles'], {'accent': '#112233'});

    final schemaResult =
        await bridge.call('validate', {'source': source, 'requireSchema': true}) as Json;
    expect(schemaResult['scope'], 'custom-acme-synth-schema');
    expect(schemaResult['valid'], isTrue);
    expect(await bridge.call('catalogue'), [
      {'id': 'acme-synth-knob'},
    ]);
    expect(await bridge.call('colourRoles'), {'accent': '#112233'});
    expect((await bridge.call('deviceReference', {'name': 'Play'}))['available'], ['play']);
  });
}
