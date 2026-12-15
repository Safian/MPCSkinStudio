// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';
import 'dart:convert';
import 'dart:ui';
import 'package:flutter/foundation.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:path/path.dart' as p;
import 'tool_bridge.dart';
import 'ai_settings.dart';
import 'geometry.dart';
import 'preview_state.dart';

final bridgeProvider = Provider<ToolBridge>((ref) => PythonToolBridge());
final documentProvider = ChangeNotifierProvider<StudioDocument>(
  (ref) => StudioDocument(ref.watch(bridgeProvider)),
);

class StudioDocument extends ChangeNotifier {
  StudioDocument(this.bridge);
  final ToolBridge bridge;
  final aiBudget=AiBudget();
  String? source;
  Json? inspection;
  Json? projection;
  Json? screen;
  String? selectedId;
  final Set<String> selectedIds = {};
  List<Json> catalogue = [];
  List<Json> variants = [];
  List<Json> parameters = [];
  Json colourRoles = {};
  final PreviewState preview = PreviewState();
  bool livePreview = false;
  int? previewParameter;
  bool previewPalette = true;
  Json get palette => projection?['palette'] as Json? ?? {};
  Json get activeRoles => palette['roles'] as Json? ?? colourRoles;
  List<Json> diagnostics = [];
  bool busy = false;
  bool generic = false;
  String gpuEndpoint = '';
  int gpuRefresh = 0;
  List<Json> get gpuViews => generic ? (inspection?['gpu'] as List? ?? []).cast<Json>() : [];
  void setGpuEndpoint(String endpoint) {
    final uri = Uri.tryParse(endpoint);
    if(endpoint.isNotEmpty && (uri == null || uri.scheme != 'http' ||
      !['127.0.0.1','::1'].contains(uri.host) || !uri.hasPort || uri.port == 0 ||
      uri.userInfo.isNotEmpty || uri.hasQuery || uri.hasFragment || !uri.path.startsWith('/'))) {
      throw const BridgeException('Use explicit HTTP loopback IP, port and render path.');
    }
    gpuEndpoint = endpoint;
    gpuRefresh++;
    notifyListeners();
  }
  Json get adapterArgs => generic ? {'adapter':'generic'} : {};
  String? error;
  String? notice;
  final List<(String, String)> _history = [];
  int _cursor = -1;
  Directory? _temp;
  Directory? _project;
  String? get projectPath => _project?.path;
  int _snapshotSequence = 0;
  bool _disposed = false;

  bool get canUndo => _cursor > 0;
  bool get canRedo => _cursor >= 0 && _cursor < _history.length - 1;
  bool get hasEdits => _cursor > 0;
  List<Json> get screens => (inspection?['screens'] as List? ?? []).cast<Json>();
  List<Json> get nodes => (projection?['nodes'] as List? ?? []).cast<Json>();
  Json? get selected {
    for (final node in nodes) {
      if (node['id'] == selectedId) return node;
    }
    return null;
  }

  List<Json> get selectedNodes => nodes.where((n) => selectedIds.contains(n['id'])).toList();
  Map<String, Rect> get editableSelection => {
    for (final node in selectedNodes)
      if (node['editable'] == true) node['id'] as String: nodeRect(node),
  };
  bool get allSelectedEditable => selectedIds.isNotEmpty && editableSelection.length == selectedIds.length;

  Future<void> _run(Future<void> Function() action) async {
    if (busy || _disposed) return;
    busy = true;
    error = null;
    notice = null;
    notifyListeners();
    try {
      await action();
      if (_project != null) await _checkpoint();
    } catch (e) {
      error = e.toString();
    } finally {
      busy = false;
      if (!_disposed) notifyListeners();
    }
  }

  void clearError() {
    error = null;
    notifyListeners();
  }

  void reportError(Object e) {
    error = e.toString();
    notifyListeners();
  }

  Future<void> loadCatalogue() => _run(() async {
    if (generic) throw const BridgeException('This operation requires a SynthyBoy document.');
    catalogue = (await bridge.call('catalogue') as List).cast<Json>();
    parameters = (await bridge.call('resolveParameters') as List).cast<Json>();
    colourRoles = await bridge.call('colourRoles') as Json;
  });

  Future<(Json, Json?, Json?, List<Json>)> _read(String path, Json? preferred, {bool? genericMode}) async {
    final mode = genericMode ?? generic;
    final args = mode ? {'adapter':'generic'} : <String,dynamic>{};
    final info = await bridge.call(mode ? 'openGeneric' : 'inspect', {'source': path}) as Json;
    final list = (info['screens'] as List).cast<Json>();
    Json? choice;
    for (final item in list) {
      if (item['tab'] == preferred?['tab'] && item['screen'] == preferred?['screen']) {
        choice = item;
        break;
      }
    }
    choice ??= list.isEmpty ? null : list.first;
    final data = choice == null ? null : await _projection(path, choice, genericMode:mode);
    if (data != null && data['revision'] != info['revision']) {
      throw const BridgeException('Document changed while opening. Reopen it.');
    }
    final factory = await bridge.call('componentFactory', {'source': path,...args}) as Json;
    if (factory['revision'] != info['revision']) throw const BridgeException('Factory revision changed.');
    return (info, choice, data, (factory['variants'] as List).cast<Json>());
  }

  Future<Json> _projection(String path, Json item, {bool? genericMode}) async =>
      await bridge.call('renderProjection', {
        'source': path, 'tab': item['tab'], 'screen': item['screen'],
        if (genericMode ?? generic) 'adapter':'generic',
      }) as Json;

  void _commit(String path, (Json, Json?, Json?, List<Json>) result) {
    source = path;
    inspection = result.$1;
    screen = result.$2;
    projection = result.$3;
    variants = result.$4;
    if (generic) parameters = (inspection?['parameters'] as List? ?? []).cast<Json>();
    selectedId = null;
    selectedIds.clear();
    diagnostics = [];
  }

  Future<void> open(String path, {bool genericMode = false}) => _run(() async {
    final result = await _read(path, null, genericMode:genericMode);
    if (genericMode) {
      catalogue = []; parameters = []; colourRoles = {};
    } else if (generic) {
      final newCatalogue = (await bridge.call('catalogue') as List).cast<Json>();
      final newParameters = (await bridge.call('resolveParameters') as List).cast<Json>();
      final newColours = await bridge.call('colourRoles') as Json;
      catalogue = newCatalogue; parameters = newParameters; colourRoles = newColours;
    }
    _project = null;
    _temp = null;
    generic = genericMode;
    gpuEndpoint = '';
    _commit(path, result);
    preview.clear();
    previewParameter = null;
    _history
      ..clear()
      ..add((path, result.$1['revision'] as String));
    _cursor = 0;
  });

  Future<void> _checkpoint() async {
    final project = _project;
    if (project == null) return;
    final manifest = File(p.join(project.path,'studio-project.json'));
    final staging=await project.createTemp('.studio-checkpoint-');
    try {
      final temp=File(p.join(staging.path,'manifest.json'));
      await temp.writeAsString(jsonEncode({'version':1,'generic':generic,'cursor':_cursor,
        'sequence':_snapshotSequence,'screen':screen==null?null:{'tab':screen!['tab'],'screen':screen!['screen']},
        'history':[for(final entry in _history) {'folder':p.basename(entry.$1),'revision':entry.$2}]}),flush:true);
      await temp.rename(manifest.path);
    } finally {await staging.delete(recursive:true);}
  }

  Future<void> saveProject(String output) => _run(() async {
    if (source==null) return;
    final target=Directory(output);
    if(await target.exists() || await File(output).exists()) throw const BridgeException('Choose a new project directory.');
    final parent=target.parent;
    final staged=await parent.createTemp('.studio-project-');
    final history=<(String,String)>[];
    try {
      for(var i=0;i<_history.length;i++){
        final folder='snapshot-${i+1}';
        final entry=_history[i];
        final result=await bridge.call('exportDocument',{'source':entry.$1,'output':p.join(staged.path,folder),
          'revision':entry.$2,'format':'source',...adapterArgs}) as Json;
        if(result['revision']!=entry.$2) throw const BridgeException('Project snapshot changed.');
        history.add((p.join(output,folder),entry.$2));
      }
      final manifest=File(p.join(staged.path,'studio-project.json'));
      await manifest.writeAsString(jsonEncode({'version':1,'generic':generic,'cursor':_cursor,'sequence':history.length,
        'screen':screen==null?null:{'tab':screen!['tab'],'screen':screen!['screen']},
        'history':[for(final entry in history) {'folder':p.basename(entry.$1),'revision':entry.$2}]}),flush:true);
      final check=await _read(p.join(staged.path,'snapshot-${_cursor+1}'),screen);
      if(check.$1['revision']!=history[_cursor].$2) throw const BridgeException('Project snapshot changed.');
      await staged.rename(output);
      _project=target;_temp=target;_snapshotSequence=history.length;
      _history..clear()..addAll(history);
      // Reload against final paths (projection assetRoot is absolute).
      _commit(history[_cursor].$1,await _read(history[_cursor].$1,screen));
      notice='Project saved; edits now autosave.';
    } finally {if(await staged.exists()) await staged.delete(recursive:true);}
  });

  Future<void> openProject(String directory) => _run(() async {
    final manifest=File(p.join(directory,'studio-project.json'));
    if(await FileSystemEntity.type(manifest.path,followLinks:false)!=FileSystemEntityType.file || await manifest.length()>1024*1024) {
      throw const BridgeException('Invalid project manifest.');
    }
    final data=jsonDecode(await manifest.readAsString()) as Json;
    if(data['version']!=1 || data['generic'] is! bool || data['cursor'] is! int || data['sequence'] is! int || data['history'] is! List) {
      throw const BridgeException('Invalid project fields.');
    }
    final history=<(String,String)>[];
    final folders=<String>{};
    final sequence=data['sequence'] as int;
    for(final entry in data['history'] as List){
      final folder=entry['folder'];
      final revision=entry['revision'];
      if(folder is! String || !RegExp(r'^snapshot-[1-9][0-9]*$').hasMatch(folder) || !folders.add(folder) ||
          int.parse(folder.split('-').last)>sequence || revision is! String ||
          await FileSystemEntity.type(p.join(directory,folder),followLinks:false)!=FileSystemEntityType.directory) {
        throw const BridgeException('Invalid project snapshot.');
      }
      history.add((p.join(directory,folder),revision));
    }
    final cursor=data['cursor'] as int;
    if(cursor<0 || cursor>=history.length) throw const BridgeException('Invalid project cursor.');
    final mode=data['generic'] as bool;
    final next=await _read(history[cursor].$1,data['screen'] as Json?,genericMode:mode);
    if(next.$1['revision']!=history[cursor].$2) throw const BridgeException('Changed project snapshot.');
    if(mode){catalogue=[];parameters=[];colourRoles={};} else if(generic){
      catalogue=(await bridge.call('catalogue') as List).cast<Json>();
      parameters=(await bridge.call('resolveParameters') as List).cast<Json>();
      colourRoles=await bridge.call('colourRoles') as Json;
    }
    generic=mode;gpuEndpoint='';preview.clear();previewParameter=null;
    _project=Directory(directory);_temp=_project;_snapshotSequence=sequence;_cursor=cursor;
    for(final entry in _project!.listSync(followLinks:false)){
      final match=RegExp(r'-(\d+)$').firstMatch(p.basename(entry.path));
      final n=match==null?null:int.tryParse(match.group(1)!);
      if(n!=null&&n>_snapshotSequence)_snapshotSequence=n;
    }
    _history..clear()..addAll(history);
    _commit(history[cursor].$1,next);
    notice='Project recovered.';
  });

  Future<void> restructurePages(Json operation) => _run(() async {
    if(!generic || source==null) return;
    _temp ??= await Directory.systemTemp.createTemp('synthyboy-studio-');
    final output=p.join(_temp!.path,'snapshot-${++_snapshotSequence}');
    final result=await bridge.call('restructurePages',{'source':source,'output':output,
      'revision':inspection!['revision'],'operation':operation,...adapterArgs}) as Json;
    final pages=(result['screens'] as List).cast<Json>();
    final next=await _read(output,pages.isEmpty?null:pages.first);
    if(next.$1['revision']!=result['revision']) throw const BridgeException('Page revision mismatch.');
    _commit(output,next);
    _history.removeRange(_cursor+1,_history.length);
    _history.add((output,result['revision'] as String));_cursor++;
    notice='Page edit staged; hardware compatibility unverified.';
  });

  Future<void> selectScreen(Json item) => _run(() async {
    final path = source;
    if (path == null) return;
    final data = await _projection(path, item);
    if (data['revision'] != inspection?['revision']) {
      throw const BridgeException('Source changed externally. Reopen the document.');
    }
    projection = data;
    previewParameter = null;
    screen = item;
    selectedId = null;
    selectedIds.clear();
  });

  void selectNode(String? id, {bool toggle = false}) {
    if (busy) return;
    if (!toggle) selectedIds.clear();
    if (id != null) {
      if (toggle && selectedIds.contains(id)) {
        selectedIds.remove(id);
      } else {
        selectedIds.add(id);
      }
    }
    selectedId = id != null && selectedIds.contains(id) ? id :
        (selectedIds.isEmpty ? null : selectedIds.last);
    notifyListeners();
  }

  Future<void> editBounds(List<int> rect) async {
    final node = selected;
    if (node == null || node['editable'] != true) {
      reportError(const BridgeException('This instance is read-only.'));
      return;
    }
    await _apply([{'op': 'setBounds', 'index': node['topIndex'], 'rect': rect}]);
  }

  Future<void> editBackgroundColour(String colour) async {
    if (generic) await _apply([{'op':'setBackgroundColour','colour':colour}]);
  }

  Future<void> editGeometry(Map<String, Rect> rects) async {
    if (rects.isEmpty || busy) return;
    final editable = {for (final node in nodes) if (node['editable'] == true) node['id']: node};
    if (rects.keys.any((id) => !editable.containsKey(id))) {
      reportError(const BridgeException('Selection contains a read-only instance.'));
      return;
    }
    await _apply([
      for (final entry in rects.entries)
        {'op': 'setBounds', 'index': editable[entry.key]!['topIndex'], 'rect': integerRect(entry.value)},
    ]);
  }

  Future<void> align(AlignEdge edge) => allSelectedEditable
      ? editGeometry(alignRects(editableSelection, edge)) : Future.value();
  Future<void> distribute({required bool horizontal}) => allSelectedEditable
      ? editGeometry(distributeRects(editableSelection, horizontal: horizontal)) : Future.value();

  Future<void> duplicate(Json template, Rect rect, String revision) async {
    if (template['editable'] != true || revision != inspection?['revision'] ||
        !nodes.any((n) => identical(n, template))) {
      return;
    }
    final index = template['topIndex'] as int;
    await _apply([{'op': 'duplicateInstance', 'index': index, 'rect': integerRect(rect)}],
        selection: {'root/${index+1}'});
  }

  Future<void> insertVariant(Json variant, Rect rect) async {
    if (busy || variant['revision'] != inspection?['revision'] ||
        !variants.any((v) => identical(v, variant)) || projection?['editablePage'] != true) {
      return;
    }
    await _apply([{'op': 'insertInstance',
      'template': {'tab': variant['tab'], 'screen': variant['screen'], 'index': variant['index']},
      'rect': integerRect(rect)}], selection: {});
  }

  Future<void> editProperty(Json node, Json operation) async {
    if (!identical(node, selected) || node['editable'] != true || selectedIds.length != 1) return;
    await _apply([{...operation, 'index': node['topIndex']}]);
  }

  void setLivePreview(bool enabled) {
    livePreview = enabled;
    notifyListeners();
  }

  void setPalettePreview(bool enabled) {
    previewPalette = enabled;
    notifyListeners();
  }

  void selectPreviewParameter(int? parameter, {bool toggle = false}) {
    previewParameter = parameter;
    if (toggle && parameter != null) preview.set(parameter, preview.value(parameter) >= 0.5 ? 0 : 1);
    notifyListeners();
  }

  void setPreviewValue(int parameter, double value) {
    preview.set(parameter, value);
    notifyListeners();
  }

  void resetPreview() {
    preview.clear();
    previewParameter = null;
    notifyListeners();
  }

  Future<void> setQLink(int slot, int parameter, Json expectedProjection) async {
    if (!identical(expectedProjection, projection)) return;
    await _apply([{'op':'setQLink','slot':slot,'parameter':parameter}]);
  }

  Future<void> setQLinkDirection(String direction, Json expectedProjection) async {
    if (!identical(expectedProjection, projection)) return;
    await _apply([{'op':'setQLinkDirection','direction':direction}]);
  }

  Future<void> editPalette(List<Json> edits, String expectedRevision) async {
    if (inspection?['revision'] != expectedRevision) return;
    await _apply(edits);
  }

  Future<Json> prepareAiDraft(String baseRevision, String catalogueDigest, List<dynamic> batches, {bool newScreens = false, bool fullRefactor = false}) async {
    final path = source;
    if (busy || path == null || inspection?['revision'] != baseRevision) {
      throw const BridgeException('Stale document. Recreate the proposal.');
    }
    _temp ??= await Directory.systemTemp.createTemp('synthyboy-studio-');
    final output = p.join(_temp!.path, 'ai-draft-${++_snapshotSequence}');
    return await bridge.call(newScreens ? 'aiNewScreens' : 'aiDraft', {'source':path, 'output':output,
      'revision':baseRevision, 'catalogueDigest':catalogueDigest, (newScreens ? 'screens' : 'batches'):batches,...adapterArgs, if(fullRefactor) 'preserveFunctions':true}) as Json;
  }

  Future<void> createScreen(String name, int tab) => _createPage('createScreens',
    {'screens':[{'name':name,'tab':tab,'placements':[],'qlinks':[]}]});

  Future<void> createDashboard(String name, List<Json> templates, {bool front = false}) => _createPage('createDashboard',
    {'name':name,'templates':templates,'front':front});

  Future<Json> prepareArtwork(String baseRevision, List<Json> replacements) async {
    if (!generic || busy || source == null || inspection?['revision'] != baseRevision) {
      throw const BridgeException('Stale generic document.');
    }
    _temp ??= await Directory.systemTemp.createTemp('synthyboy-studio-');
    return await bridge.call('artworkDraft', {'source':source,'output':p.join(_temp!.path,'art-draft-${++_snapshotSequence}'),
      'revision':baseRevision,'replacements':replacements,...adapterArgs}) as Json;
  }

  Future<void> importParameterCatalogue(String metadata) => _importCatalogue('importParameterCatalogue',{'metadata':metadata},
      'User-declared parameter metadata imported; hardware compatibility unverified.');

  Future<void> importGpuCatalogue(String directory) => _importCatalogue('importGpuCatalogue',{'directory':directory},
      'Foreign GPU catalogue imported; external renderer output is not hardware approval.');

  Future<void> editGpuPlacement(Json view,List<int> rect,String revision) =>
    _importCatalogue('editGpuPlacement',{'view':view['id'],'screen':view['screen'],'rect':rect},
      'GPU placement saved. Device support is declared by the plugin; hardware compatibility is unverified.',expected:revision);

  Future<void> _importCatalogue(String method, Json args, String message,{String? expected}) => _run(() async {
    final path = source;
    if (!generic || path == null) return;
    if(expected!=null&&inspection?['revision']!=expected)throw const BridgeException('Stale GPU placement gesture.');
    _temp ??= await Directory.systemTemp.createTemp('synthyboy-studio-');
    final output = p.join(_temp!.path,'snapshot-${++_snapshotSequence}');
    final result = await bridge.call(method, {'source':path,'output':output,
      'revision':inspection!['revision'],...args,...adapterArgs}) as Json;
    final next = await _read(output,screen);
    if (next.$1['revision'] != result['revision']) throw const BridgeException('Catalogue revision mismatch.');
    _commit(output,next);
    _history.removeRange(_cursor + 1,_history.length);
    _history.add((output,result['revision'] as String));
    _cursor++;
    notice = message;
  });

  Future<void> _createPage(String method, Json spec) => _run(() async {
    final path = source;
    if (path == null) return;
    _temp ??= await Directory.systemTemp.createTemp('synthyboy-studio-');
    final output = p.join(_temp!.path, 'snapshot-${++_snapshotSequence}');
    final result = await bridge.call(method, {'source':path, 'output':output,
      'revision':inspection!['revision'], ...spec,...adapterArgs}) as Json;
    final next = await _read(output, (result['screens'] as List).first as Json);
    if (next.$1['revision'] != result['revision']) throw const BridgeException('New screen revision mismatch.');
    _commit(output, next);
    _history.removeRange(_cursor + 1, _history.length);
    _history.add((output, result['revision'] as String));
    _cursor++;
    diagnostics = (result['diagnostics'] as List).cast<Json>();
    notice = 'New screen created. Hardware compatibility is not established.';
  });

  Future<void> approveAiDraft(Json draft) => _run(() async {
    final path = source;
    if (path == null || inspection?['revision'] != draft['baseRevision']) {
      throw const BridgeException('Stale proposal. Recreate it.');
    }
    final actual = await bridge.call(generic ? 'openGeneric' : 'inspect', {'source':path}) as Json;
    if (actual['revision'] != draft['baseRevision']) throw const BridgeException('Source changed externally.');
    final catalogue = await bridge.call('aiRegistry', {'source':path,...adapterArgs}) as Json;
    if (catalogue['digest'] != draft['catalogueDigest']) throw const BridgeException('Capability catalogue changed.');
    final output = p.join(_temp!.path, 'snapshot-${++_snapshotSequence}');
    final copy = await bridge.call('exportDocument', {'source':draft['output'], 'output':output,
      'revision':draft['revision'], 'format':'source',...adapterArgs}) as Json;
    final check = await bridge.call('validate', {'source':output,...adapterArgs}) as Json;
    if (check['revision'] != draft['revision'] || copy['revision'] != draft['revision'] ||
        (check['diagnostics'] as List).any((d) => d['severity'] == 'error')) {
      throw const BridgeException('Draft changed or failed validation.');
    }
    final created = (draft['screens'] as List?) ?? [];
    final next = await _read(output, created.isEmpty ? screen : created.first as Json);
    final latest = await bridge.call(generic ? 'openGeneric' : 'inspect', {'source':path}) as Json;
    if (latest['revision'] != draft['baseRevision'] || next.$1['revision'] != draft['revision']) {
      throw const BridgeException('Proposal revision changed.');
    }
    if (draft['revision'] == draft['baseRevision']) { notice = 'No changes.'; return; }
    _commit(output, next);
    _history.removeRange(_cursor + 1, _history.length);
    _history.add((output, draft['revision'] as String));
    _cursor++;
    notice = 'AI proposal approved. Undo restores the previous snapshot.';
  });

  Future<void> exportPalette(String output) => _run(() async {
    if (generic) throw const BridgeException('This operation requires a SynthyBoy document.');
    if (source == null) return;
    await bridge.call('exportPalette', {'source':source,'output':output,'revision':inspection!['revision']});
    notice = 'Palette exported to $output';
  });

  Future<void> renderPalette(String output) => _run(() async {
    if (generic) throw const BridgeException('This operation requires a SynthyBoy document.');
    if (source == null) return;
    final result = await bridge.call('renderPalette', {'source':source,'output':output,
      'revision':inspection!['revision']}) as Json;
    final report = result['report'] as Json;
    notice = 'Generated artwork exported to $output. ${(report['legacyImages'] as List).length} hand-kept images unchanged; not hardware approval.';
  });

  Future<void> applyInstalled(String action,String plugin,String? archive) => _run(() async {
    if(generic)return;
    if(action=='install'){
      if(archive==null)throw const BridgeException('Select a skin archive.');
      final result=await bridge.call('installArchive',{'plugin':plugin,'archive':archive,'stopped':true}) as Json;
      notice='Activated ${result['selected']} in the selected plugin folder.';
    }else if(action=='recover'){
      await bridge.call('recoverInstalled',{'plugin':plugin,'stopped':true});
      notice='Skin switch transaction recovered.';
    }
  });

  Future<Json?> inspectArchive(String archive) async {
    Json? result;
    await _run(() async { result = await bridge.call('inspectArchive', {'archive':archive}) as Json; });
    return result;
  }

  Future<List<Json>?> scanArchives(String directory) async {
    List<Json>? result;
    await _run(() async {
      result = (await bridge.call('scanArchives', {'directory':directory}) as List).cast<Json>();
    });
    return result;
  }

  Future<void> openArchive(String archive, String format) => _run(() async {
    if (generic) throw const BridgeException('This operation requires a SynthyBoy document.');
    final temporary = await Directory.systemTemp.createTemp('synthyboy-studio-');
    final output = p.join(temporary.path, 'import-${++_snapshotSequence}');
    final imported = await bridge.call('importArchive', {
      'archive':archive, 'output':output, 'format':format,
    }) as Json;
    final next = await _read(output, null);
    if (next.$1['revision'] != imported['revision']) {
      throw const BridgeException('Imported snapshot revision mismatch.');
    }
    _project = null;
    _temp = temporary;
    _commit(output, next);
    preview.clear();
    previewParameter = null;
    _history
      ..clear()
      ..add((output, next.$1['revision'] as String));
    _cursor = 0;
    notice = 'Imported archive into an editable snapshot. Original package unchanged.';
  });

  Future<void> exportArchive(String output, String name, String id, {String? materializedRoot}) => _run(() async {
    if (generic) throw const BridgeException('This operation requires a SynthyBoy document.');
    final path = materializedRoot ?? source;
    if (path == null) return;
    final result = await bridge.call('exportArchive', {
      'source':path, 'output':output, 'revision': materializedRoot == null ? inspection!['revision'] : null,
      'name':name, 'id':id, 'materialized':materializedRoot != null,
    }) as Json;
    notice = 'Archive exported to $output. ${result['referenceCompatible'] == true ? 'Reference UI matches.' : 'Different functional layout; desktop only.'} Not hardware approval.';
  });

  Future<void> removeSelected() async {
    final node = selected;
    if (selectedIds.length != 1 || node == null || node['editable'] != true) return;
    await _apply([{'op': 'removeInstance', 'index': node['topIndex']}], selection: {});
  }

  bool canReorder(int delta) {
    final node = selected;
    if (busy || selectedIds.length != 1 || node == null || node['editable'] != true) return false;
    final target = (node['topIndex'] as int) + delta;
    return nodes.any((n) => n['id'] == 'root/$target' && n['editable'] == true);
  }

  Future<void> reorderSelected(int delta) async {
    final node = selected;
    if (selectedIds.length != 1 || node == null || node['editable'] != true) return;
    final index = node['topIndex'] as int;
    final target = index + delta;
    if (!canReorder(delta)) return;
    await _apply([{'op': 'reorderInstance', 'index': index, 'target': target}],
        selection: {'root/$target'});
  }

  Future<void> _apply(List<Json> edits, {Set<String>? selection}) => _run(() async {
    final path = source;
    final current = screen;
    if (path == null || current == null) return;
    final keepSelection = selection ?? Set<String>.of(selectedIds);
    _temp ??= await Directory.systemTemp.createTemp('synthyboy-studio-');
    final output = p.join(_temp!.path, 'snapshot-${++_snapshotSequence}');
    final result = await bridge.call('applyEdits', {
      'source': path, 'output': output, 'revision': inspection!['revision'],
      'tab': current['tab'], 'screen': current['screen'], 'edits': edits,
      ...adapterArgs,
    }) as Json;
    if (result['revision'] == inspection!['revision']) {
      notice = 'No changes.';
      return;
    }
    final next = await _read(output, current);
    if (next.$1['revision'] != result['revision']) {
      throw const BridgeException('Snapshot revision mismatch.');
    }
    _commit(output, next);
    selectedIds.addAll(keepSelection.where((id) => nodes.any((n) => n['id'] == id)));
    selectedId = selectedIds.isEmpty ? null : selectedIds.last;
    _history.removeRange(_cursor + 1, _history.length);
    _history.add((output, result['revision'] as String));
    _cursor++;
    notice = 'Edited snapshot. Export to keep a permanent copy.';
  });

  Future<void> undo() => _navigate(-1);
  Future<void> redo() => _navigate(1);
  Future<void> _navigate(int delta) => _run(() async {
    final index = _cursor + delta;
    if (index < 0 || index >= _history.length) return;
    final (path, revision) = _history[index];
    final next = await _read(path, screen);
    if (next.$1['revision'] != revision) {
      throw const BridgeException('History snapshot changed externally.');
    }
    _commit(path, next);
    _cursor = index;
  });

  Future<void> auditLayout() => _run(() async {
    if(source==null||screen==null)return;
    final result=await bridge.call('auditLayout',{'source':source,'revision':inspection!['revision'],
      'tab':screen!['tab'],'screen':screen!['screen'],...adapterArgs}) as Json;
    if(result['revision']!=inspection?['revision'])throw const BridgeException('Stale layout review.');
    diagnostics=(result['diagnostics'] as List).cast<Json>();
    notice='Advisory visual review: ${diagnostics.length} findings.';
  });

  Future<void> validate() => _run(() async {
    if (source == null) return;
    final result = await bridge.call('validate', {'source': source,...adapterArgs}) as Json;
    if (result['revision'] != inspection?['revision']) {
      throw const BridgeException('Source changed during validation.');
    }
    diagnostics = (result['diagnostics'] as List).cast<Json>();
    notice = 'Schema and semantic check completed (not hardware approval).';
  });

  Future<void> exportDocument(String output, {bool native = false}) => _run(() async {
    if (source == null) return;
    await bridge.call('exportDocument', {'source': source, 'output': output,
      'revision': inspection!['revision'], 'format': native ? 'native' : 'source', ...adapterArgs});
    notice = 'Skin exported to $output';
  });

  @override
  void dispose() {
    _disposed = true;
    // Keep snapshots for recovery after process exit.
    super.dispose();
  }
}
