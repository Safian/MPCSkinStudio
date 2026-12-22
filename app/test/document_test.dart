// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';

import 'package:path/path.dart' as p;
import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/document.dart';
import 'package:synthyboy_skin_studio/tool_bridge.dart';

class FakeBridge implements ToolBridge {
  final revisions = <String, String>{'factory': 'r1'};
  final bounds = <String, List<int>>{
    'factory': [10, 20, 30, 40],
  };
  final page = <String, dynamic>{'tab': 0, 'screen': 0, 'name': 'Play'};
  final calls = <String>[];
  final arguments = <Json>[];
  bool fail = false;
  List<Json> mockVariants = [];
  List<Json> mockParameters = [];

  @override
  Future<dynamic> call(String method, [Json args = const {}]) async {
    calls.add(method);
    arguments.add(args);
    if (fail) throw const BridgeException('Failed');
    final source = args['source'];
    switch (method) {
      case 'projectList':
      case 'resolveParameters':
        return <Json>[];
      case 'colourRoles':
        return <String, dynamic>{};
      case 'componentFactory':
        return {'revision': revisions[source], 'variants': mockVariants};
      case 'catalogue':
        return <Json>[];
      case 'inspect':
      case 'openGeneric':
        if (!revisions.containsKey(source)) throw const BridgeException('Missing');
        return {
          'revision': revisions[source],
          'format': 'native',
          'screens': [page],
          'parameters': mockParameters,
        };
      case 'renderProjection':
        return {
          'revision': revisions[source],
          'nodes': <Json>[
            {
              'id': 'root/0',
              'editable': true,
              'topIndex': 0,
              'name': 'Dial',
              'type': 'Knob',
              'rect': bounds[source],
              'gates': [],
            },
          ],
        };
      case 'applyEdits':
        final output = args['output'] as String;
        expect(args['revision'], revisions[source]);
        revisions[output] = 'r2';
        bounds[output] = ((args['edits'] as List).first['rect'] as List).cast<int>();
        return {'revision': 'r2', 'output': output};
      case 'aiDraft':
        final draftOutput = args['output'] as String;
        revisions[draftOutput] = 'draft-r2';
        bounds[draftOutput] = [12, 20, 30, 40];
        return {
          'revision': 'draft-r2',
          'baseRevision': args['revision'],
          'output': draftOutput,
          'diagnostics': <Json>[],
          'catalogueDigest': 'digest',
        };
      case 'aiRegistry':
        return {'digest': 'digest'};
      case 'validate':
        return {'revision': revisions[source], 'diagnostics': <Json>[]};
      case 'exportDocument':
        expect(args['revision'], revisions[source]);
        revisions[args['output'] as String] = revisions[source]!;
        bounds[args['output'] as String] = bounds[source]!;
        return {'revision': revisions[source], 'output': args['output']};
      default:
        throw StateError(method);
    }
  }
}

class GpuBridge extends FakeBridge {
  final gpu = <String, List<Json>>{
    'factory': [
      {
        'id': 'movable',
        'screen': 'Play',
        'rect': [20, 30, 100, 70],
        'parameters': <int>[],
        'frames': <Json>[],
        'placement': {
          'mode': 'runtime-manifest',
          'move': true,
          'resize': true,
          'bounds': [0, 0, 500, 400],
          'minSize': [20, 20],
        },
      },
    ],
  };
  @override
  Future<dynamic> call(String method, [Json args = const {}]) async {
    final source = args['source'];
    if (method == 'editGpuPlacement') {
      calls.add(method);
      arguments.add(args);
      expect(args['revision'], revisions[source]);
      final output = args['output'] as String;
      revisions[output] = 'gpu-r2';
      bounds[output] = bounds[source]!;
      gpu[output] = [
        for (final v in gpu[source]!)
          if (v['id'] == args['view']) {...v, 'rect': args['rect']} else v,
      ];
      return {'revision': 'gpu-r2', 'output': output};
    }
    if (method == 'renderGpuPreview') throw const BridgeException('No captured samples');
    final result = await super.call(method, args);
    if (method == 'openGeneric') return {...result as Json, 'gpu': gpu[source] ?? []};
    if (method == 'renderProjection') {
      return {
        ...result as Json,
        'rect': [0, 0, 1280, 628],
        'name': 'Play',
        'assetRoot': '',
        'nodes': <Json>[],
      };
    }
    return result;
  }
}

class SharedBridge extends FakeBridge {
  @override
  Future<dynamic> call(String method, [Json args = const {}]) async {
    final result = await super.call(method, args);
    if (method == 'renderProjection') {
      return {
        ...result as Json,
        'rect': [0, 0, 1280, 628],
        'name': 'FX',
        'assetRoot': '',
        'overlays': <String, dynamic>{},
        'nodes': <Json>[
          {
            'id': 'root/0/1',
            'editable': false,
            'topIndex': 0,
            'name': 'Title',
            'type': 'Label',
            'rect': [5, 6, 70, 20],
            'localRect': [5, 6, 70, 20],
            'gates': [],
            'definitionEditable': true,
            'definitionOwner': 'fxHeader',
            'definitionIndex': 1,
            'definitionInstances': 3,
          },
          {
            'id': 'root/0/2',
            'editable': false,
            'topIndex': 0,
            'name': 'Marker',
            'type': 'Image',
            'rect': [0, 0, 2, 2],
            'gates': [],
            'definitionEditable': false,
          },
        ],
      };
    }
    return result;
  }
}

class DiskBridge extends FakeBridge {
  @override
  Future<dynamic> call(String method, [Json args = const {}]) async {
    final source = args['source'];
    if (method == 'projectSave') {
      await File(p.join(source as String, 'fixture.json'))
          .copy(p.join(args['skin'] as String, 'fixture.json'));
      return {'saved': true};
    }
    if (source is String && File(p.join(source, 'fixture.json')).existsSync()) {
      final data = jsonDecode(File(p.join(source, 'fixture.json')).readAsStringSync()) as Json;
      revisions[source] = data['revision'] as String;
      bounds[source] = (data['bounds'] as List).cast<int>();
    }
    final result = await super.call(method, args);
    if (['applyEdits', 'exportDocument'].contains(method)) {
      final output = args['output'] as String;
      await Directory(output).create(recursive: true);
      await File(p.join(output, 'fixture.json'))
          .writeAsString(jsonEncode({'revision': revisions[output], 'bounds': bounds[output]}));
    }
    return result;
  }
}

void main() {
  test(
    'skin autosave preserves the first undo and detaches when recovering another project',
    () async {
      final root = await Directory.systemTemp.createTemp('studio-switch-');
      addTearDown(() => root.delete(recursive: true));
      final live = File(p.join(root.path, 'fixture.json'));
      await live.writeAsString(
        jsonEncode({
          'revision': 'r1',
          'bounds': [10, 20, 30, 40],
        }),
      );
      final doc = StudioDocument(DiskBridge());
      addTearDown(doc.dispose);
      final project = p.join(root.path, 'B');
      final sentinel = File('$project.staging');
      await sentinel.writeAsString('keep');
      await doc.open('factory', genericMode: true);
      await doc.saveProject(project);
      expect(doc.error, isNull);
      expect(await sentinel.readAsString(), 'keep');
      await doc.openSkinProject({'path': root.path, 'format': 'generic'});
      doc.selectNode('root/0');
      await doc.editBounds([11, 20, 30, 40]);
      expect(doc.error, isNull);
      expect(jsonDecode(await live.readAsString())['revision'], 'r2');
      await doc.undo();
      expect(doc.error, isNull);
      expect(jsonDecode(await live.readAsString())['revision'], 'r1');
      await doc.redo();
      await doc.openProject(project);
      expect(doc.error, isNull);
      expect(doc.activeProject, isNull);
      expect(jsonDecode(await live.readAsString())['revision'], 'r2');
    },
  );

  test('save as redirects later edits without overwriting the original project', () async {
    final root = await Directory.systemTemp.createTemp('studio-save-as-');
    addTearDown(() => root.delete(recursive: true));
    final live = File(p.join(root.path, 'fixture.json'));
    await live.writeAsString(
      jsonEncode({
        'revision': 'r1',
        'bounds': [10, 20, 30, 40],
      }),
    );
    final doc = StudioDocument(DiskBridge());
    addTearDown(doc.dispose);
    await doc.openSkinProject({'path': root.path, 'format': 'generic'});
    await doc.saveProject(p.join(root.parent.path, '${p.basename(root.path)}-saved'));
    final saved = doc.projectPath!;
    addTearDown(() => Directory(saved).delete(recursive: true));
    expect(doc.activeProject, isNull);
    doc.selectNode('root/0');
    await doc.editBounds([21, 20, 30, 40]);
    expect(doc.error, isNull);
    expect(doc.needsSave, isFalse);
    expect(jsonDecode(await live.readAsString())['revision'], 'r1');
    expect(doc.inspection!['revision'], 'r2');
  });

  test('radio preview selects the middle step even on repeated taps', () {
    final doc = StudioDocument(FakeBridge());
    addTearDown(doc.dispose);
    for (var i = 0; i < 2; i++) {
      doc.selectPreviewParameter(7, toggle: true, button: {'numButtonsInGroup': 3, 'buttonId': 1});
      expect(doc.preview.value(7), 0.5);
    }
  });

  test('GPU placements are undoable and stale commands rejected', () async {
    final bridge = GpuBridge();
    final doc = StudioDocument(bridge);
    addTearDown(doc.dispose);
    await doc.open('factory', genericMode: true);
    final view = doc.gpuViews.single;
    await doc.editGpuPlacement(view, [80, 60, 100, 70], 'r1');
    expect(doc.error, isNull);
    expect(doc.gpuViews.single['rect'], [80, 60, 100, 70]);
    expect(doc.canUndo, true);
    await doc.editGpuPlacement(view, [80, 80, 100, 70], 'r1');
    expect(doc.error, contains('Stale'));
    await doc.undo();
    expect(doc.gpuViews.single['rect'], view['rect']);
    await doc.redo();
    expect(doc.gpuViews.single['rect'], [80, 60, 100, 70]);
  });
  test(
    'shared definition children are edited through the definition, protected ones stay read-only',
    () async {
      final bridge = SharedBridge();
      final doc = StudioDocument(bridge);
      addTearDown(doc.dispose);
      await doc.open('factory');
      expect(doc.sharedChildren.map((n) => n['id']), ['root/0/1']);
      doc.selectNode('root/0/2');
      await doc.editBounds([1, 1, 2, 2]);
      expect(bridge.calls.contains('applyEdits'), false);
      expect(doc.error, isNotNull);
      doc.selectNode('root/0/1');
      await doc.editBounds([8, 6, 70, 20]);
      final edit =
          ((bridge.arguments[bridge.calls.lastIndexOf('applyEdits')]['edits']) as List).single
              as Json;
      expect(edit, {
        'op': 'setDefinitionBounds',
        'definition': 'fxHeader',
        'index': 1,
        'rect': [8, 6, 70, 20],
      });
    },
  );
  test('project recovery restores history after saving and subsequent edits', () async {
    final root = await Directory.systemTemp.createTemp('studio-project-test-');
    addTearDown(() => root.delete(recursive: true));
    final project = p.join(root.path, 'project');
    final doc = StudioDocument(DiskBridge());
    addTearDown(doc.dispose);
    await doc.open('factory', genericMode: true);
    doc.selectNode('root/0');
    await doc.editBounds([11, 20, 30, 40]);
    await doc.saveProject(project);
    expect(doc.error, isNull);
    expect(doc.projectPath, project);
    await doc.undo();
    expect(doc.error, isNull);
    final reopened = StudioDocument(DiskBridge());
    addTearDown(reopened.dispose);
    await reopened.openProject(project);
    expect(reopened.error, isNull);
    expect(reopened.generic, true);
    expect(reopened.canRedo, true);
    await reopened.redo();
    expect(reopened.error, isNull);
    expect(reopened.nodes.first['rect'], [11, 20, 30, 40]);
  });
  test('generic draft routes edits, undo and export without product catalogue', () async {
    final bridge = FakeBridge();
    final doc = StudioDocument(bridge);
    addTearDown(doc.dispose);
    await doc.open('factory', genericMode: true);
    expect(doc.generic, true);
    expect(doc.parameters, isEmpty);
    expect(bridge.calls, isNot(contains('resolveParameters')));
    doc.selectNode('root/0');
    await doc.editBounds([11, 20, 30, 40]);
    expect(doc.canUndo, true);
    await doc.undo();
    expect(doc.generic, true);
    await doc.exportDocument('destination', native: true);
    for (var i = 0; i < bridge.calls.length; i++) {
      if ([
        'renderProjection',
        'componentFactory',
        'applyEdits',
        'exportDocument',
      ].contains(bridge.calls[i])) {
        expect(bridge.arguments[i]['adapter'], 'generic');
      }
    }
  });
  test('generic AI proposals route approval through the generic adapter', () async {
    final bridge = FakeBridge();
    final doc = StudioDocument(bridge);
    addTearDown(doc.dispose);
    await doc.open('factory', genericMode: true);
    final draft = await doc.prepareAiDraft('r1', 'digest', [], fullRefactor: true);
    expect(doc.source, 'factory');
    await doc.approveAiDraft(draft);
    expect(doc.error, isNull);
    expect(doc.generic, true);
    expect(doc.canUndo, true);
    for (var i = 0; i < bridge.calls.length; i++) {
      if (['aiDraft', 'aiRegistry', 'validate', 'exportDocument'].contains(bridge.calls[i])) {
        expect(bridge.arguments[i]['adapter'], 'generic');
      }
    }
    await doc.undo();
    expect(doc.source, 'factory');
  });
  test('AI draft requires approval, then one undo restores source', () async {
    final bridge = FakeBridge();
    final doc = StudioDocument(bridge);
    addTearDown(doc.dispose);
    await doc.open('factory');
    final draft = await doc.prepareAiDraft('r1', 'digest', []);
    expect(doc.source, 'factory');
    expect(doc.canUndo, false);
    await doc.approveAiDraft(draft);
    expect(doc.error, isNull);
    expect(doc.nodes.first['rect'], [12, 20, 30, 40]);
    expect(doc.canUndo, true);
    await doc.undo();
    expect(doc.source, 'factory');
    await doc.redo();
    await doc.approveAiDraft(draft);
    expect(doc.error, contains('Stale'));
  });
  test('open, edit, undo, redo and export are revisioned', () async {
    final bridge = FakeBridge();
    final doc = StudioDocument(bridge);
    addTearDown(doc.dispose);
    await doc.open('factory');
    expect(doc.source, 'factory');
    doc.selectNode('root/0');
    await doc.editBounds([11, 20, 30, 40]);
    expect(doc.canUndo, true);
    expect(doc.nodes.first['rect'], [11, 20, 30, 40]);
    await doc.undo();
    expect(doc.source, 'factory');
    expect(doc.canRedo, true);
    await doc.redo();
    expect(doc.nodes.first['rect'], [11, 20, 30, 40]);
    await doc.exportDocument('destination');
    expect(bridge.calls.last, 'exportDocument');
  });

  test('failed open preserves the selected document', () async {
    final bridge = FakeBridge();
    final doc = StudioDocument(bridge);
    addTearDown(doc.dispose);
    await doc.open('factory');
    await doc.open('missing');
    expect(doc.source, 'factory');
    expect(doc.error, isNotNull);
    expect(doc.busy, false);
  });

  test('undo rejects externally modified history', () async {
    final bridge = FakeBridge();
    final doc = StudioDocument(bridge);
    addTearDown(doc.dispose);
    await doc.open('factory');
    doc.selectNode('root/0');
    await doc.editBounds([11, 20, 30, 40]);
    final edited = doc.source;
    bridge.revisions['factory'] = 'external';
    await doc.undo();
    expect(doc.source, edited);
    expect(doc.error, contains('changed externally'));
  });
}
