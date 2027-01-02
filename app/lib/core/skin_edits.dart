// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The document edits: a port of `apply_edits` of tools/reference/skin_document.py for a skin of no known plugin.
// Every edit writes a new snapshot folder and leaves the source untouched.
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:crypto/crypto.dart';

import 'bridge_types.dart';
import 'control_compatibility.dart';
import 'control_surfaces.dart';
import 'lossless_json.dart';
import 'skin_document.dart';
import 'skin_files.dart';
import 'skin_edit_palette.dart';
import 'skin_kit.dart';
import 'skin_store.dart';
import 'skin_structure.dart';

part 'dial_strip.dart';

// Only edit existing scalar properties. Never add keys to an SDK widget.
const nativeColourKeys = {
  'colour',
  'backgroundColour',
  'outlineColour',
  'valueColour',
  'lineColour',
  'clipColour',
  'fillColour',
  'highlightColour',
  'scaleColour',
  'handleLineColour',
  'handleFillColour',
  'handleTextColour',
  'handleArrowLineColourOnPressed',
  'handleArrowFillColourOnPressed',
  'handleLineColourOnPressed',
  'handleFillColourOnPressed',
  'handleTextColourOnPressed',
  'fillColourStart',
  'fillColourEnd',
  'lineColourStart',
  'lineColourEnd',
  'peakHoldColour',
};
const nativeImageKeys = {
  'image',
  'onImage',
  'offImage',
  'inactiveImage',
  'peakImage',
  'rmsImage',
  'thumbImage',
  'revealedImage',
  'backgroundImage',
  'foregroundImage',
};

const _structural = {
  'bindControl',
  'placeElements',
  'duplicateInstance',
  'removeInstance',
  'reorderInstance',
  'insertInstance',
  'replaceControl',
  'detachInstance',
  'groupToComponent',
  'makeUnique',
  'setComponentLabelFont',
  'pasteInstance',
  'linkDials',
};
const _entryOps = {
  'setDefinitionBounds',
  'setBounds',
  'fitLabelBounds',
  'setBinding',
  'setLabelText',
  'setLabelColour',
  'setLabelColourValue',
  'setLabelFont',
  'setLabelAlignment',
  'setWaveStrip',
  'setDialStrip',
  'setElementColour',
  'setElementImage',
  'setDirectBinding',
  'setGates',
  'renameInstance',
  'setCaption',
};
const _labelOps = {
  'setLabelText',
  'setLabelColour',
  'setLabelColourValue',
  'setLabelFont',
  'setLabelAlignment',
};

final _directHandle = RegExp(r'^Parameter [0-9]+$');
final _labelAlignment = RegExp(
  r'^(left|horizontallyCentred|right) (top|verticallyCentred|bottom)$',
);
final _argb = RegExp(r'^[0-9a-fA-F]{8}$');

/// A PNG chosen by the user, staged into the skin under a content-derived name; returns the file name.
Future<String> _stageImage(SkinStore store, String stage, Json edit, {String prefix = 'bg'}) async {
  if (edit['clear'] == true) return '';
  Uint8List? data;
  final given = edit['bytes'];
  if (given is Uint8List) {
    data = given;
  } else if (given is List<int>) {
    data = Uint8List.fromList(given);
  } else if (edit['path'] is String && (edit['path'] as String).isNotEmpty) {
    data = await store.read(edit['path'] as String);
  }
  if (data == null || data.length > 8 * 1024 * 1024) {
    throw const CoreError('Choose a PNG file up to 8 MB');
  }
  const signature = [0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a];
  if (data.length < 8 || !List.generate(8, (i) => data![i] == signature[i]).every((v) => v)) {
    throw const CoreError('Only PNG pictures are supported');
  }
  final name = '${prefix}_${sha256.convert(data).toString().substring(0, 12)}.png';
  final target = storeJoin(stage, name);
  if (await store.read(target) == null) await store.write(target, data);
  return name;
}

Obj _definition(Obj doc, String owner, bool pageDocument) {
  final holder = pageDocument
      ? get(get(doc, 'pageData'), 'componentDefinitions')
      : get(doc, 'componentDefinitions');
  for (final item in get(holder, 'localComponentDefinitions') as List) {
    if (get(item, 'key') == owner) {
      return get(item, 'value') as Obj;
    }
  }
  throw const CoreError('Unknown definition');
}

Obj _definitionChild(Obj doc, String owner, Object? index, bool pageDocument) {
  return _childAt(_definition(doc, owner, pageDocument), index);
}

Obj _childAt(Obj definition, Object? index) {
  final children = get(definition, 'componentsData') as List;
  if (index is! int || index < 0 || index >= children.length) {
    throw const CoreError('Invalid definition child index');
  }
  return children[index] as Obj;
}

String _coordText(Object? coords) => (coords as List).join(' ');

bool _validRect(Object? coords) =>
    coords is List &&
    coords.length == 4 &&
    coords.every((v) => v is int) &&
    (coords[2] as int) > 0 &&
    (coords[3] as int) > 0;

String _fmt(double v) {
  if (!v.isFinite) throw const CoreError('Invalid component bounds');
  return v == v.truncateToDouble() ? BigInt.from(v).toString() : pythonFloatText(v);
}

/// Mirrors Python's str(int(v)) for integers, str(round(v, 3)) otherwise.
/// The only exact binary ties at three decimal places are odd multiples
/// of 1/16: (2n+1)/2000 must cancel the factor 125. For (4k+1)/16 the
/// lower thousandth is even; truncate the exact fourth digit instead of
/// rounding away from zero. Never multiply by 1000 before checking ties.
String detachedCoordinate(double value) {
  if (!value.isFinite) throw const CoreError('Invalid component bounds');
  if (value == value.truncateToDouble()) return _fmt(value);
  if ((value.abs() * 16) % 4 == 1) {
    final exact = value.toStringAsFixed(4);
    return exact.substring(0, exact.length - 1);
  }
  final rounded = double.parse(value.toStringAsFixed(3));
  if (rounded == 0 && value.isNegative) return '-0.0';
  return pythonFloatText(rounded);
}

List<double> _rectOf(String text) => parseRect(text).take(4).toList();

Future<Json> applyEdits(
  SkinStore store,
  SdkKit kit,
  String source,
  String output,
  String expected,
  int tab,
  int screen,
  List<dynamic> edits, {
  Set<int>? knownParameters,
  Json? referencePalette,
  Json? importedPalette,
}) async {
  bool isHost(Object? value) =>
      value is int && (knownParameters?.contains(value) ?? (value >= 0 && value < plainCount));
  final root = storePath(source);
  if (await revision(store, root) != expected) throw const CoreError('Stale document revision');
  if (edits.isEmpty || !edits.every((e) => e is Map)) {
    throw const CoreError('Expected nonempty edit batch');
  }
  final batch = [for (final e in edits) Map<String, dynamic>.from(e as Map)];
  if (batch.any((e) => _structural.contains(e['op'])) && batch.length != 1) {
    throw const CoreError('Structural edits require a single operation per revision');
  }
  final paletteEdits = batch.where((e) => paletteEditOperations.contains(e['op'])).toList();
  final readsPalette = paletteEdits.isNotEmpty || batch.any((e) => e['op'] == 'setLabelColour');
  if (readsPalette && referencePalette == null) {
    throw const CoreError('Palette edits require the palette of a known plugin.');
  }

  int? insertedIndex;
  // Where layers were added below existing ones, so that layer locks can move with them.
  int? layersInsertedAt;
  Future<void> generate(String stage) async {
    await copyResources(store, root, stage, scratch: true);
    final (stagedRevision, snapshot) = await documentSnapshot(store, stage);
    if (stagedRevision != expected) throw const CoreError('Document changed during staging');
    final roles = readsPalette
        ? await applyDocumentPalette(
            store,
            stage,
            referencePalette!,
            paletteEdits,
            imported: importedPalette,
          )
        : null;
    final selection = await selectedScreen(snapshot, stage, tab, screen);
    final path = selection.path,
        qpath = selection.qpath,
        doc = selection.doc,
        t = selection.tab,
        q = selection.q;
    final entries = get(get(t, 'componentDefinition'), 'componentsData') as List<Object?>;
    final touched = <String>{};
    final extra = <String, Obj>{};
    final tuiPath = storeJoin(stage, nativeFiles[0]);

    // Resolve imported definition owners once. Grouping adds definitions only to this page document.
    MergedTui? resolved;
    Future<MergedTui> mergedDefinitions() async {
      final merged = resolved ??= await loadSkinTui(snapshot, tuiPath, parsedTui: doc);
      merged.throwFirst();
      return merged;
    }

    final dialTypes = <String, String>{};
    void shareDial(Obj instance, List<Object?> known, Obj row) {
      final dial = dialTemplate(instance, get(row, 'value') as Obj);
      if (dial == null) return;
      final owner = get(row, 'key') as String;
      final shared = dialTypes.putIfAbsent(dial.signature, () => owner);
      replace(instance, 'handle remapping', dial.mapping);
      if (shared == owner) {
        replace(row, 'value', dial.template);
      } else {
        replace(get(instance, 'componentData') as Obj, 'type', shared);
        known.remove(row);
      }
    }

    Future<void> groupEntries(Object? picked, Object? requestedName, {bool dial = false}) async {
      // The selected controls become one shared component: bounds relative to the group, every distinct handle a local
      // handle (H1, H2, ...), one instance with the matching remapping in their place. Detach is the exact reverse.
      if (picked is! List ||
          picked.isEmpty ||
          picked.toSet().length != picked.length ||
          picked.any((i) => i is! int || i < 0 || i >= entries.length)) {
        throw const CoreError('Select existing controls to group');
      }
      final order = [for (final i in picked) i as int]..sort();
      for (final i in order) {
        if (!canClone(entries[i]) || get(get(entries[i], 'bounds'), 'boundsType') != 'Absolute') {
          throw const CoreError('A selected control cannot be grouped');
        }
      }
      final merged = await mergedDefinitions();
      final holder = get(get(doc, 'pageData'), 'componentDefinitions');
      final known = get(holder, 'localComponentDefinitions') as List<Object?>;
      final definitionKeys = {...merged.sources.keys, for (final item in known) get(item, 'key')};
      final String name;
      if (requestedName == null) {
        final used = {
          ...definitionKeys,
          for (final item in entries) get(get(item, 'componentData'), 'name'),
        };
        var sequence = 1;
        while (used.contains('$generatedComponentPrefix$sequence')) {
          sequence++;
        }
        name = '$generatedComponentPrefix$sequence';
      } else {
        if (requestedName is! String ||
            !RegExp(r'^[A-Za-z][A-Za-z0-9_]{0,63}$').hasMatch(requestedName)) {
          throw const CoreError(
            'Component name: letters, digits and underscores, starting with a letter',
          );
        }
        name = requestedName;
        const sdkTemplates = {
          'knobUni',
          'knobBi',
          'toggle',
          'faderUni',
          'faderBi',
          'radio3',
          'radio4',
          'sliderWithFocus',
          'sliderWithFocusMenu',
        };
        if (builtinTypes.contains(name) || sdkTemplates.contains(name)) {
          throw const CoreError('Component name is reserved by the SDK');
        }
        if (protectedName.hasMatch(name)) {
          throw const CoreError('Component name is reserved for protected controls');
        }
        if (definitionKeys.contains(name)) {
          throw const CoreError('A component with this name exists');
        }
      }
      // A new skin has no imports. Use the same v2 layout as a blank screen.
      final skeleton = <String, dynamic>{
        'version': 2,
        'actions': [],
        'backgroundData': {
          'version': 1,
          for (final state in ['focussed', 'unfocussed'])
            state: {'version': 1, 'colour': '0', 'image': ''},
        },
        'ignoreMousePresses': false,
        'disableCoarseDataWheel': false,
        'componentsData': [],
      };
      final rects = [
        for (final i in order) _rectOf(get(get(entries[i], 'bounds'), 'bounds') as String),
      ];
      final gx = rects.map((r) => r[0]).reduce(math.min),
          gy = rects.map((r) => r[1]).reduce(math.min);
      final gw = rects.map((r) => r[0] + r[2]).reduce(math.max) - gx,
          gh = rects.map((r) => r[1] + r[3]).reduce(math.max) - gy;
      // Detach resolves both handleName and the remap targets. A parent
      // alias must never capture a child's own local handle such as H1.
      final reserved = {
        for (final i in order)
          for (final row in get(get(entries[i], 'handle remapping'), 'map') as List)
            get(row, 'key') as String,
      };
      final aliases = <String, String>{};
      var nextAlias = 1;
      String aliasFor(String handle) => aliases.putIfAbsent(handle, () {
        while (reserved.contains('H$nextAlias')) {
          nextAlias++;
        }
        return 'H${nextAlias++}';
      });
      final children = <Object?>[];
      for (var n = 0; n < order.length; n++) {
        final item = deepCopy(entries[order[n]]) as Obj;
        final r = rects[n];
        final cdata = get(item, 'componentData');
        replace(
          get(item, 'bounds') as Obj,
          'bounds',
          [r[0] - gx, r[1] - gy, r[2], r[3]].map(_fmt).join(' '),
        );
        final inner = has(cdata, 'data') ? get(cdata, 'data') : null;
        final rows = get(get(item, 'handle remapping'), 'map') as List;
        // A mapped child must keep its local handle; only its targets move to the parent.
        if (rows.isEmpty && has(inner, 'handleName') && get(inner, 'handleName') != 'Invalid') {
          replace(inner as Obj, 'handleName', aliasFor(get(inner, 'handleName') as String));
        }
        for (final row in rows) {
          // Wildcards expand in the child, where their captured text is available.
          if (!(get(row, 'key') as String).contains('*')) {
            replace(row as Obj, 'value', aliasFor(get(row, 'value') as String));
          }
        }
        children.add(item);
      }
      final definition = fromPlain(skeleton) as Obj;
      (get(definition, 'componentsData') as List<Object?>).addAll(children);
      known.add(fromPlain({'key': name, 'value': definition}));
      final instance = fromPlain({
        'version': 2,
        'componentData': {
          'version': 1,
          'name': name,
          'type': name,
          'data': {'version': 1, 'handleName': 'Data'},
        },
        'handle remapping': {
          'version': 1,
          'map': [
            for (final e in aliases.entries) {'key': e.value, 'value': e.key},
          ],
        },
        'bounds': {
          // No primary Data binding. Keep visibility decisions on the individual children.
          'version': 2,
          'additionalInvalidatingHandles': [],
          'acceptsHWFocus': 'Yes',
          'showWhenDataModelInvalid': 'Show',
          'whenVisible': 'Always',
          'boundsType': 'Absolute', 'bounds': [gx, gy, gw, gh].map(_fmt).join(' '),
        },
      });
      for (final i in order.reversed) {
        entries.removeAt(i);
      }
      if (dial) shareDial(instance as Obj, known, known.last as Obj);
      entries.insert(order.first, instance);
      touched.add(path);
    }

    /// The document that holds definition [owner] and the file it is written back to.
    Future<(Obj, String)> definitionDocument(String owner) async {
      final merged = await mergedDefinitions();
      final rel = merged.sources[owner] ?? nativeFiles[0];
      if (rel == nativeFiles[0]) return (doc, path);
      final target = storeJoin(stage, rel);
      return (extra[target] ??= await readDoc(snapshot, target) as Obj, target);
    }

    Future<Obj> cloneDefinition(Obj instance, String owner, Obj definition) async {
      final merged = await mergedDefinitions();
      final holder = get(get(doc, 'pageData'), 'componentDefinitions');
      final known = get(holder, 'localComponentDefinitions') as List<Object?>;
      final taken = {...merged.sources.keys, for (final item in known) get(item, 'key') as String};
      var number = 1;
      while (taken.contains('${owner}_own$number')) {
        number++;
      }
      final fresh = '${owner}_own$number';
      final copy = deepCopy(definition) as Obj;
      known.add(fromPlain({'key': fresh, 'value': copy}));
      replace(get(instance, 'componentData') as Obj, 'type', fresh);
      touched.add(path);
      return copy;
    }

    void setScreenBackground(String key, Object? value, {Object? tab}) {
      final background = get(get(tab ?? t, 'componentDefinition'), 'backgroundData');
      for (final state in const ['focussed', 'unfocussed']) {
        final block = get(background, state);
        if (get(block, key) != value) {
          replace(block as Obj, key, value);
          touched.add(path);
        }
      }
    }

    for (final edit in batch) {
      final op = edit['op'];
      if (op is! String) throw const CoreError("'op'");
      if (paletteEditOperations.contains(op)) continue;
      if (op == 'setDefinitionBackground') {
        final owner = edit['definition'], state = edit['state'], colour = edit['colour'];
        if (owner is! String ||
            !const ['both', 'focussed', 'unfocussed'].contains(state) ||
            colour is! String ||
            !_argb.hasMatch(colour)) {
          throw const CoreError('Invalid component background');
        }
        final (file, target) = await definitionDocument(owner);
        final definition = _definition(file, owner, identical(file, doc));
        final background = get(definition, 'backgroundData');
        final radius = edit['radius'] ?? 0;
        if (radius is! int ||
            radius < 0 ||
            radius > 1024 ||
            (radius > 0 && edit['bytes'] == null)) {
          throw const CoreError('Invalid corner radius');
        }
        // The MPC has no radius field. A transparent image stores the shape.
        // Keep its editable colour and radius in the generated PNG name.
        final image = edit['bytes'] != null
            ? await _stageImage(
                store,
                stage,
                edit,
                prefix: radius > 0 ? 'round_${colour.toLowerCase()}_$radius' : 'bg',
              )
            : edit['clearImage'] == true
            ? ''
            : null;
        for (final key in const ['unfocussed', 'focussed']) {
          if (state != 'both' && key != state) continue;
          final block = get(background, key) as Obj;
          replace(block, 'colour', radius > 0 ? '00000000' : colour.toLowerCase());
          if (image != null) replace(block, 'image', image);
        }
        touched.add(target);
        continue;
      }
      if (op == 'setBackgroundColour') {
        final colour = edit['colour'];
        if (colour is! String || !_argb.hasMatch(colour)) {
          throw const CoreError('Expected eight-digit ARGB colour');
        }
        setScreenBackground('colour', colour.toLowerCase());
        continue;
      }
      if (op == 'controlFinish') {
        final images = (edit['images'] as Map).cast<String, Uint8List>();
        final roles = (edit['roles'] as Map).cast<String, String>();
        if (images.isEmpty || roles.values.any((c) => !_argb.hasMatch(c))) {
          throw const CoreError('Invalid control finish.');
        }
        await forEachFile(images.keys, (name) async {
          if (studioSurface(name) == null) throw const CoreError('Unknown surface.');
          final target = storeJoin(stage, name);
          final old = await store.read(target), next = images[name]!;
          if (old == null ||
              next.length < 24 ||
              old.length < 24 ||
              !List.generate(24, (i) => i).every((i) => next[i] == old[i])) {
            throw const CoreError('Control image dimensions changed.');
          }
          await store.write(target, next);
        });
        if (finishFrames(doc, roles)) touched.add(path);
        for (final rel in (await mergedDefinitions()).sources.values.toSet()) {
          if (rel == nativeFiles[0]) continue;
          final target = storeJoin(stage, rel);
          final defs = extra[target] ??= await readDoc(snapshot, target) as Obj;
          if (finishFrames(defs, roles)) touched.add(target);
        }
        continue;
      }
      if (op == 'fillEmptyBackgrounds') {
        final tabs = (get(get(doc, 'pageData'), 'tabs') as List).where(hasEmptyBackground).toList();
        if (tabs.isEmpty || tabs.length != edit['count']) {
          throw const CoreError('The background selection changed.');
        }
        final String image;
        if (edit['reuse'] == true) {
          // Resolve the current asset locally. A model cannot supply a path.
          final bg = get(get(t, 'componentDefinition'), 'backgroundData');
          final current = get(get(bg, 'unfocussed'), 'image');
          if (current is! String ||
              current != get(get(bg, 'focussed'), 'image') ||
              !RegExp(r'^[a-zA-Z0-9 _.-]+\.png$', caseSensitive: false).hasMatch(current) ||
              !await store.exists(storeJoin(stage, current))) {
            throw const CoreError('Select a screen with one available PNG background.');
          }
          image = current;
        } else {
          image = await _stageImage(store, stage, {'bytes': edit['bytes']});
        }
        for (final tab in tabs) {
          setScreenBackground('image', image, tab: tab);
        }
        continue;
      }
      if (op == 'setBackgroundImage') {
        setScreenBackground('image', await _stageImage(store, stage, edit));
        continue;
      }
      if (op == 'setQLinkDirection') {
        if (q == null) throw const CoreError('This skin has no Q-Links.json.');
        final direction = edit['direction'];
        if (!qlinkDirections.contains(direction)) throw const CoreError('Invalid Q-Link direction');
        if (get(q, 'Bank Direction') != direction) {
          replace(q, 'Bank Direction', direction);
          touched.add(qpath);
        }
        continue;
      }
      if (op == 'setQLink') {
        if (q == null) throw const CoreError('This skin has no Q-Links.json.');
        final slot = edit['slot'], value = edit['parameter'];
        if (slot is! int ||
            slot < 1 ||
            slot > 16 ||
            value is! int ||
            (value != -1 && !isHost(value))) {
          throw const CoreError('Invalid Q-Link assignment');
        }
        final links = get(q, 'Q-Links') as Obj;
        final key = 'Q-Link $slot';
        if (get(links, key) != value) {
          replace(links, key, value);
          touched.add(qpath);
        }
        continue;
      }
      if (op == 'setDefinitionBounds') {
        final owner = edit['definition'], childIndex = edit['index'], coords = edit['rect'];
        if (owner is! String || !_validRect(coords)) {
          throw const CoreError(
            'Expected a definition name and integer x/y/width/height with positive size',
          );
        }
        final (ddoc, target) = await definitionDocument(owner);
        final entry = _definitionChild(ddoc, owner, childIndex, identical(ddoc, doc));
        final dbounds = get(entry, 'bounds') as Obj;
        if (get(dbounds, 'boundsType') != 'Absolute' ||
            protectedName.hasMatch(get(get(entry, 'componentData'), 'name') as String)) {
          throw const CoreError('Protected or non-absolute definition child is read-only');
        }
        final value = _coordText(coords);
        if (get(dbounds, 'bounds') != value) {
          replace(dbounds, 'bounds', value);
          touched.add(target);
        }
        continue;
      }
      (Obj, String)? definitionPart;
      if ((_labelOps.contains(op) ||
              op == 'fitLabelBounds' ||
              op == 'setElementImage' ||
              op == 'setElementColour' ||
              op == 'setDialStrip') &&
          edit['definition'] != null) {
        final (ddoc, target) = await definitionDocument(edit['definition'] as String);
        final child = _definitionChild(
          ddoc,
          edit['definition'] as String,
          edit['index'],
          identical(ddoc, doc),
        );
        definitionPart = (child, target);
        if (protectedName.hasMatch(get(get(child, 'componentData'), 'name') as String)) {
          throw const CoreError('Protected definition child is read-only');
        }
      }
      var index = 0;
      if (op == 'placeElements') {
        final parts = edit['parts'] as List;
        if (parts.isEmpty || parts.length > maxPlacedElements) {
          throw const CoreError('Invalid element count');
        }
        if (edit['background'] != null) {
          setScreenBackground(
            'image',
            await _stageImage(store, stage, {'bytes': edit['background']}),
          );
        }
        final used = {for (final e in entries) get(get(e, 'componentData'), 'name') as String};
        var at = entries.length;
        while (at > 0 && !canClone(entries[at - 1])) {
          at--;
        }
        layersInsertedAt = at;
        final groups = <String, List<int>>{};
        Future<void> insert(Json part) async {
          final id = part['sdk'] as String;
          final entry = kit.sdkEntries(id, part['rect'], used, part['name']).single;
          final cd = get(entry, 'componentData') as Obj;
          final data = get(cd, 'data') as Obj;
          used.add(get(cd, 'name') as String);
          final mappings = get(get(entry, 'handle remapping'), 'map') as List;
          if (part['unbound'] == true) {
            mappings.clear();
            replace(get(entry, 'bounds') as Obj, 'showWhenDataModelInvalid', 'Show');
          } else if (part['bindings'] case final Map bindings) {
            if (bindings.length != mappings.length ||
                mappings.any((mapping) => !isHost(bindings[get(mapping, 'key')]))) {
              throw const CoreError('Provide a parameter for each control binding');
            }
            for (final mapping in mappings) {
              replace(mapping as Obj, 'value', 'Parameter ${bindings[get(mapping, 'key')]}');
            }
          } else if (part['parameter'] != null) {
            if (!isHost(part['parameter'])) throw const CoreError('Invalid parameter');
            for (final mapping in mappings) {
              replace(mapping as Obj, 'value', 'Parameter ${part['parameter']}');
            }
          }
          if (id == 'button-toggle' && part['onImage'] != null) {
            for (final key in ['offImage', 'onImage']) {
              final image = await _stageImage(store, stage, {'bytes': part[key]}, prefix: 'switch');
              replace(data, key, image);
            }
          }
          if (part['dialStrip'] case final Uint8List strip) {
            await _setDialStrip(entry, store, stage, {'frames': part['frames'], 'bytes': strip});
          }
          if (id == 'envelope-adsr' && part['displayAccent'] is String) {
            final accent = part['displayAccent'] as String;
            if (!_argb.hasMatch(accent)) throw const CoreError('Invalid display colour');
            replace(data, 'backgroundColour', 'ff141312');
            replace(data, 'scaleColour', 'ff292520');
            replace(data, 'lineColour', accent);
            replace(data, 'fillColour', '50${accent.substring(2)}');
            replace(data, 'handleLineColour', accent);
            replace(data, 'handleFillColour', 'ff141312');
            replace(data, 'envelopeName', '');
            replace(data, 'lineWidth', 4);
          }
          if (id.startsWith('label-')) {
            final style = get(data, 'textStyle') as Obj;
            final font = get(style, 'font') as Obj;
            final height = part['height'] as num;
            if (!(height >= 1 && height <= 256) || !_argb.hasMatch(part['colour'] as String)) {
              throw const CoreError('Invalid text style');
            }
            replace(font, 'height', RawNumber.floating(height.toDouble()));
            replace(font, 'style', 'Bold');
            replace(style, 'colour', part['colour']);
            if (id == 'label-text') replace(data, 'text', part['text'] as String);
          }
          if (id == 'image') {
            final image = await _stageImage(store, stage, {
              'bytes': part['bytes'],
            }, prefix: 'shape');
            replace(data, 'image', image);
            replace(data, 'colour', '00000000');
          }
          entries.insert(at++, entry);
        }

        for (final raw in parts) {
          final part = raw as Json;
          final start = at;
          if (part['group'] case final String group) {
            (groups[group] ??= []).add(start);
          }
          if (part['sdk'] != 'knob-nolabel' || part['agentDial'] != true) {
            await insert(part);
            continue;
          }
          // Expand after placement so fitting and overlap checks include both optional rows.
          final r = (part['rect'] as List).cast<int>();
          final x = r[0], y = r[1], w = r[2], h = r[3];
          final named = part['dialCaption'] is String;
          final valued = part['dialValue'] == true;
          final rows = (named ? 1 : 0) + (valued ? 1 : 0);
          final row = math.max(1, math.min(36, h ~/ (4 + rows)));
          final available = h - rows * row;
          if (available < 1) throw const CoreError('Increase the dial height to fit its labels.');
          final side = math.min(w, available);
          final top = y + (named ? row : 0) + (available - side) ~/ 2;
          final style = <String, dynamic>{'height': math.max(1, row * .8), 'colour': 'FFF1EDE5'};
          if (named) {
            await insert({
              ...style,
              'sdk': 'label-text',
              'name': 'Caption',
              'text': part['dialCaption'],
              'unbound': true,
              'rect': [x, top - row, w, row],
            });
          }
          await insert({
            ...part,
            'rect': [x + (w - side) ~/ 2, top, side, side],
          });
          if (valued) {
            await insert({
              ...style,
              'sdk': 'label-value',
              'name': 'Value',
              'rect': [x, top + side, w, row],
              if (part['parameter'] != null) 'parameter': part['parameter'] else 'unbound': true,
            });
          }
          await groupEntries([for (var i = start; i < at; i++) i], null, dial: true);
          at = start + 1;
        }
        for (final indices in groups.values.toList().reversed) {
          if (indices.length > 1) {
            if (indices.last - indices.first + 1 != indices.length) {
              throw const CoreError('Component elements must be consecutive');
            }
            await groupEntries(indices, null);
          }
        }
        touched.add(path);
        continue;
      }
      if (op == 'pasteInstance') {
        final raw = edit['entry'], anchor = edit['anchor'], coords = edit['rect'];
        if (raw is! String || !_validRect(coords) || (anchor != null && anchor is! int)) {
          throw const CoreError('Invalid pasted layer or bounds.');
        }
        final template = loads(raw);
        if (template is! Obj || !canClone(template)) {
          throw const CoreError('Generated or protocol-owned components cannot be pasted.');
        }
        final component = get(template, 'componentData');
        final name = get(component, 'name');
        final kind = get(component, 'type');
        if (kind is! String) throw const CoreError('Missing copied component type.');
        if (!builtinTypes.contains(kind)) {
          final definitionName = kind.startsWith('NativeActive ')
              ? kind.substring('NativeActive '.length)
              : kind;
          final merged = await loadSkinTui(
            snapshot,
            tuiPath,
            parsedTui: doc,
            requireListed: knownParameters == null,
          );
          merged.throwFirst();
          if (!merged.sources.containsKey(definitionName)) {
            throw CoreError('The copied component definition is unavailable: $definitionName');
          }
        }

        // If the original is gone or belongs to a different screen, place
        // above the editable layers while keeping trailing protocol layers on top.
        var position = entries.length;
        while (position > 0 && !canClone(entries[position - 1])) {
          position--;
        }
        if (anchor is int) {
          bool matches(int index) {
            final candidate = get(entries[index], 'componentData');
            return get(candidate, 'name') == name &&
                get(candidate, 'type') == kind &&
                canClone(entries[index]);
          }

          if (anchor >= 0 && anchor < entries.length && matches(anchor)) {
            position = anchor + 1;
          } else {
            final matching = [
              for (var index = 0; index < entries.length; index++)
                if (matches(index)) index,
            ];
            if (matching.length == 1) position = matching.single + 1;
          }
        }
        final copy = uniqueInstance(template, entries);
        replace(get(copy, 'bounds') as Obj, 'bounds', _coordText(coords));
        entries.insert(position, copy);
        touched.add(path);
        insertedIndex = position;
        continue;
      }
      if (op == 'insertInstance') {
        final ref = edit['template'];
        final used = {
          for (final item in entries) get(get(item, 'componentData'), 'name') as String,
        };
        final List<Obj> created;
        if (ref is Map && ref['sdk'] is String) {
          created = kit.sdkEntries(ref['sdk'] as String, edit['rect'], used, edit['name']);
        } else {
          final origin = await selectedScreen(
            store,
            stage,
            (ref as Map)['tab'] as int,
            ref['screen'] as int,
          );
          final sourceEntries =
              get(get(origin.tab, 'componentDefinition'), 'componentsData') as List;
          final at = ref['index'];
          if (at is! int || at < 0 || at >= sourceEntries.length || !canClone(sourceEntries[at])) {
            throw const CoreError('Invalid or protected factory template');
          }
          created = [uniqueInstance(sourceEntries[at] as Obj, entries)];
          final base = edit['name'];
          if (base is String && RegExp(r'^[A-Za-z0-9 ]{1,32}$').hasMatch(base)) {
            var candidate = base;
            var number = 1;
            while (used.contains(candidate)) {
              number++;
              candidate = '$base $number';
            }
            replace(get(created[0], 'componentData') as Obj, 'name', candidate);
          }
        }
        final entry = created[0];
        // Insert before the first trailing protected layer, preserving the order of the existing nodes.
        var position = entries.length;
        while (position > 0 && !canClone(entries[position - 1])) {
          position--;
        }
        final text = edit['text'];
        final cdata = get(entry, 'componentData');
        final label = get(cdata, 'type') == 'Label' ? get(cdata, 'data') as Obj : null;
        if (text is String &&
            label != null &&
            has(label, 'text') &&
            get(label, 'type') == 'Text' &&
            text.isNotEmpty &&
            text.length <= 256) {
          replace(label, 'text', text);
        }
        entries.insertAll(position, created);
        layersInsertedAt = position;
        touched.add(path);
        index = position;
      } else if (!_structural.contains(op) && !_entryOps.contains(op)) {
        throw const CoreError('Unsupported edit operation');
      }
      Obj entry;
      if (definitionPart != null) {
        entry = definitionPart.$1;
      } else {
        if (op != 'insertInstance') {
          final given = edit['index'];
          if (given is! int) throw const CoreError('Invalid component index');
          index = given;
        }
        if (index < 0 || index >= entries.length) throw const CoreError('Invalid component index');
        entry = entries[index] as Obj;
        if (!canClone(entry)) {
          throw const CoreError('Generated or protocol-owned component is read-only');
        }
      }
      if (op == 'linkDials') {
        final page = (await mergedDefinitions()).page;
        final uses = definitionUses(page, {
          for (final item in page['componentDefinitions']['localComponentDefinitions'] as List)
            item['key'] as String: item['value'] as Json,
        });
        final indices = matchingDials(entries, localDialDefinitions(doc), uses)[index];
        if (indices == null) throw const CoreError('No matching independent dials on this screen.');
        final known = get(
          get(get(doc, 'pageData'), 'componentDefinitions'),
          'localComponentDefinitions',
        ) as List<Object?>;
        for (final i in indices) {
          final instance = entries[i] as Obj;
          final owner = get(get(instance, 'componentData'), 'type');
          shareDial(instance, known, known.singleWhere((item) => get(item, 'key') == owner) as Obj);
        }
        touched.add(path);
        continue;
      }
      if (op == 'bindControl') {
        final sdk = edit['sdk'];
        final parameter = edit['parameter'];
        if (!const {'combobox', 'button-toggle', 'label-value', 'knob-value'}.contains(sdk) ||
            !isHost(parameter)) {
          throw const CoreError('Invalid control or parameter.');
        }
        final widget = kit.widgets.firstWhere((w) => w.id == sdk);
        final component = get(entry, 'componentData') as Obj;
        final kind = get(component, 'type');
        final previous = get(component, 'data');
        final definitions = (await mergedDefinitions()).sources;
        final text = kind == 'Label' && get(previous, 'type') == 'Text';
        final picture =
            kind == 'Image' &&
            get(previous, 'imageType') == 'Regular' &&
            sdk == 'button-toggle' &&
            get(previous, 'image') != '';
        if ((!text && !picture) ||
            definitions.containsKey(kind) ||
            definitions.containsKey(widget.type)) {
          throw const CoreError('Choose a static text or picture layer.');
        }
        final data = deepCopy(widget.data) as Obj;
        if (has(previous, 'textStyle') && has(data, 'textStyle')) {
          replace(data, 'textStyle', deepCopy(get(previous, 'textStyle')));
        }
        if (picture) {
          replace(data, 'onImage', get(previous, 'image'));
        }
        // Keep remappings used by visibility gates intact. The SDK's dummy
        // text binding is safe to reuse when no conditional handles exist.
        final bounds = get(entry, 'bounds') as Obj;
        final prefix = edit['prefix'];
        if (sdk == 'knob-value' && prefix is String && prefix.isNotEmpty) {
          if (get(bounds, 'boundsType') != 'Absolute') {
            throw const CoreError('Choose an absolute text layer.');
          }
          final r = _rectOf(get(bounds, 'bounds') as String);
          if (r[2] < 48) throw const CoreError('Widen this field to at least 48 px.');
          final w = (r[2] * .33).roundToDouble();
          final title = deepCopy(entry) as Obj;
          final cd = get(title, 'componentData') as Obj;
          final td = get(cd, 'data') as Obj;
          final used = {for (final item in entries) get(get(item, 'componentData'), 'name')};
          var name = 'Caption';
          for (int i = 2; used.contains(name); i++) {
            name = 'Caption $i';
          }
          replace(cd, 'name', name);
          replace(td, 'text', prefix);
          replace(get(get(td, 'textStyle'), 'font') as Obj, 'height', RawNumber.floating(18.25));
          replace(get(title, 'bounds') as Obj, 'bounds', [r[0], r[1], w, r[3]].map(_fmt).join(' '));
          replace(bounds, 'bounds', [r[0] + w, r[1], r[2] - w, r[3]].map(_fmt).join(' '));
          entries.insert(index + 1, title);
          layersInsertedAt = index + 1;
        }
        final remap = get(entry, 'handle remapping') as Obj;
        final rows = get(remap, 'map') as List;
        final gates = has(bounds, 'additionalInvalidatingHandles')
            ? get(bounds, 'additionalInvalidatingHandles') as List
            : const [];
        if (rows.length == 1 &&
            gates.isEmpty &&
            get(rows.single, 'key') == 'Data' &&
            get(rows.single, 'value') == 'Parameter 0') {
          replace(rows.single as Obj, 'value', 'Parameter $parameter');
        } else {
          var alias = 'Data';
          var suffix = 1;
          while (rows.any((row) => get(row, 'key') == alias)) {
            alias = 'Data${++suffix}';
          }
          replace(data, 'handleName', alias);
          rows.add(fromPlain({'key': alias, 'value': 'Parameter $parameter'}));
        }
        replace(component, 'type', widget.type);
        replace(component, 'data', data);
        if (has(bounds, 'acceptsHWFocus')) replace(bounds, 'acceptsHWFocus', widget.focus);
        touched.add(path);
        continue;
      }
      if (op == 'replaceControl') {
        final template = edit['template'];
        final sdk = template is Map ? template['sdk'] : null;
        final widget = kit.widgets.where((candidate) => candidate.id == sdk).firstOrNull;
        if (widget == null || widget.radio != 1) {
          throw const CoreError('Choose a single SDK control.');
        }
        final component = get(entry, 'componentData') as Obj;
        final oldType = get(component, 'type');
        final definitions = (await mergedDefinitions()).sources;
        if (definitions.containsKey(oldType) ||
            definitions.containsKey(widget.type) ||
            !has(component, 'data')) {
          throw const CoreError('Shared components cannot be replaced as SDK controls.');
        }
        final oldData = get(component, 'data');
        final handles = replacementHandles(
          oldType: oldType,
          oldData: plain(oldData),
          bindings: [
            for (final row in get(get(entry, 'handle remapping'), 'map') as List)
              {'alias': get(row, 'key'), 'value': get(row, 'value')},
          ],
          newType: widget.type,
          newData: plain(widget.data),
        );
        if (handles == null) {
          throw const CoreError('Choose a compatible control with the same parameter inputs.');
        }
        final data = deepCopy(widget.data) as Obj;
        for (final handle in handles.entries) {
          replace(data, handle.key, handle.value);
        }
        if (has(oldData, 'textStyle') && has(data, 'textStyle')) {
          replace(data, 'textStyle', deepCopy(get(oldData, 'textStyle')));
        }
        // Keep the original entry and its remap, name, z-order, position,
        // visibility gates and Q-Link bounds. Only the widget changes.
        replace(component, 'type', widget.type);
        replace(component, 'data', data);
        final bounds = get(entry, 'bounds') as Obj;
        if (has(bounds, 'acceptsHWFocus')) replace(bounds, 'acceptsHWFocus', widget.focus);
        touched.add(path);
        continue;
      }
      if (op == 'setGates') {
        // The SDK visibility handles (ui-reference 7.3, 7.4): Local/<n>/<id> is a UI-only state of n steps.
        final gates = edit['gates'];
        final pattern = RegExp(
          r'^(IndexedEnabling/\d+/\d+|RangedEnabling/\d+/\d+/\d+)/(Local/\d+/[A-Za-z][A-Za-z0-9_]{0,31}|Parameter \d+)$',
        );
        if (gates is! List ||
            gates.length > 8 ||
            gates.any((g) => g is! String || !pattern.hasMatch(g))) {
          throw const CoreError('Invalid state conditions');
        }
        final gb = get(entry, 'bounds') as Obj;
        replace(gb, 'version', 2);
        if (has(gb, 'additionalInvalidatingHandles')) {
          replace(gb, 'additionalInvalidatingHandles', List<Object?>.of(gates));
        } else {
          put(gb, 'additionalInvalidatingHandles', List<Object?>.of(gates));
        }
        touched.add(path);
        continue;
      }
      if (op == 'renameInstance') {
        final name = edit['name'];
        final used = {
          for (final item in entries) get(get(item, 'componentData'), 'name') as String,
        };
        if (name is! String || name.isEmpty || name.length > 100 || used.contains(name)) {
          throw const CoreError('Name must be unique, 1-100 characters');
        }
        replace(get(entry, 'componentData') as Obj, 'name', name);
        touched.add(path);
        continue;
      }
      if (op == 'removeInstance') {
        entries.removeAt(index);
        touched.add(path);
        continue;
      }
      if (op == 'groupToComponent') {
        await groupEntries(edit['indices'], edit['name']);
        continue;
      }
      if (op == 'makeUnique' || op == 'setComponentLabelFont') {
        final owner = get(get(entry, 'componentData'), 'type') as String;
        final merged = await mergedDefinitions();
        if (!merged.sources.containsKey(owner)) {
          throw const CoreError('This control is not an instance of a shared component');
        }
        final (ddoc, target) = await definitionDocument(owner);
        final definition = _definition(ddoc, owner, identical(ddoc, doc));
        if (op == 'makeUnique') {
          await cloneDefinition(entry, owner, definition);
          continue;
        }

        final part = edit['part'], height = edit['height'], scope = edit['scope'];
        if (owner != edit['definition']) {
          throw const CoreError('The selected component definition changed.');
        }
        if (height is! num ||
            !height.isFinite ||
            height < 1 ||
            height > 256 ||
            !const {'instance', 'shared'}.contains(scope)) {
          throw const CoreError('Invalid component label size or edit scope.');
        }
        final child = _childAt(definition, part);
        final component = get(child, 'componentData');
        final data = get(component, 'data');
        final font = get(get(data, 'textStyle'), 'font');
        if (get(component, 'type') != 'Label' ||
            !const {'Name', 'Text', 'Value'}.contains(get(data, 'type')) ||
            get(get(child, 'bounds'), 'boundsType') != 'Absolute' ||
            protectedName.hasMatch(get(component, 'name') as String) ||
            font is! Obj ||
            get(font, 'height') is! num) {
          throw const CoreError('The selected component part has no editable label size.');
        }
        final originalHeight = get(font, 'height') as num;
        if (originalHeight == height) continue;
        final Obj destination;
        if (scope == 'instance') {
          final copy = await cloneDefinition(entry, owner, definition);
          final copiedData = get(get(_childAt(copy, part), 'componentData'), 'data');
          destination = get(get(copiedData, 'textStyle'), 'font') as Obj;
        } else {
          destination = font;
          touched.add(target);
        }
        replace(
          destination,
          'height',
          originalHeight is int && height == height.round()
              ? height.round()
              : RawNumber.floating(height.toDouble()),
        );
        continue;
      }
      if (op == 'detachInstance') {
        // The instance becomes its own plain controls at the instance position, shifted by its origin, with its handle remapping resolved.
        final owner = get(get(entry, 'componentData'), 'type') as String;
        final merged = await mergedDefinitions();
        final rel = merged.sources[owner];
        if (rel == null) {
          throw const CoreError('This control is not an instance of a shared component');
        }
        final ddoc = rel == nativeFiles[0]
            ? doc
            : await readDoc(store, storeJoin(stage, rel)) as Obj;
        final holder = rel == nativeFiles[0]
            ? get(get(ddoc, 'pageData'), 'componentDefinitions')
            : get(ddoc, 'componentDefinitions');
        Object? definition;
        for (final item in get(holder, 'localComponentDefinitions') as List) {
          if (get(item, 'key') == owner) {
            definition = get(item, 'value');
            break;
          }
        }
        if (definition == null) throw const CoreError('Component definition not found');
        final ibounds = get(entry, 'bounds') as Obj;
        if (get(ibounds, 'boundsType') != 'Absolute') {
          throw const CoreError('Only absolute instances can be detached');
        }
        final origin = _rectOf(get(ibounds, 'bounds') as String);
        final remap = {
          for (final row in get(get(entry, 'handle remapping'), 'map') as List)
            get(row, 'key') as String: get(row, 'value') as String,
        };
        final base = get(get(entry, 'componentData'), 'name') as String;
        final used = {
          for (final item in entries) get(get(item, 'componentData'), 'name') as String,
        };
        final copies = <Obj>[];
        for (final child in get(definition, 'componentsData') as List) {
          final item = deepCopy(child) as Obj;
          final cdata = get(item, 'componentData') as Obj;
          final name = '$base ${get(cdata, 'name')}';
          var suffix = 1;
          var finalName = name;
          while (used.contains(finalName)) {
            suffix++;
            finalName = '$name $suffix';
          }
          used.add(finalName);
          replace(cdata, 'name', finalName);
          final cb = get(item, 'bounds') as Obj;
          final kind = get(cb, 'boundsType');
          if (kind != 'Absolute' && kind != 'Proportional') {
            throw const CoreError('A component child has unsupported bounds');
          }
          var [x, y, w, h] = _rectOf(get(cb, 'bounds') as String);
          if (kind == 'Proportional') {
            // fractions of the instance rectangle become absolute page coordinates
            x *= origin[2];
            y *= origin[3];
            w *= origin[2];
            h *= origin[3];
            replace(cb, 'boundsType', 'Absolute');
          }
          replace(
            cb,
            'bounds',
            [x + origin[0], y + origin[1], w, h].map(detachedCoordinate).join(' '),
          );
          final inner = has(cdata, 'data') ? get(cdata, 'data') : null;
          if (inner != null &&
              has(inner, 'handleName') &&
              remap.containsKey(get(inner, 'handleName'))) {
            replace(inner as Obj, 'handleName', remap[get(inner, 'handleName')]);
          }
          for (final row in get(get(item, 'handle remapping'), 'map') as List) {
            if (remap.containsKey(get(row, 'value'))) {
              replace(row as Obj, 'value', remap[get(row, 'value')]);
            }
          }
          if (has(ibounds, 'additionalInvalidatingHandles')) {
            final gates = <Object?>[
              ...get(ibounds, 'additionalInvalidatingHandles') as List,
              if (has(cb, 'additionalInvalidatingHandles'))
                ...get(cb, 'additionalInvalidatingHandles') as List,
            ];
            replace(cb, 'version', 2);
            if (has(cb, 'additionalInvalidatingHandles')) {
              replace(cb, 'additionalInvalidatingHandles', gates);
            } else {
              put(cb, 'additionalInvalidatingHandles', gates);
            }
          }
          copies.add(item);
        }
        entries.removeAt(index);
        entries.insertAll(index, copies);
        touched.add(path);
        continue;
      }
      if (op == 'reorderInstance') {
        final target = edit['target'];
        if (target is! int || target < 0 || target >= entries.length) {
          throw const CoreError('Invalid target index');
        }
        if (!entries
            .sublist(math.min(index, target), math.max(index, target) + 1)
            .every(canClone)) {
          throw const CoreError('Cannot cross a generated or protocol-owned layer');
        }
        if (target != index) {
          final moved = entries.removeAt(index);
          entries.insert(target, moved);
          touched.add(path);
        }
        continue;
      }
      if (op == 'duplicateInstance') {
        entry = uniqueInstance(entry, entries);
        entries.insert(index + 1, entry);
        touched.add(path);
      }
      if (op == 'setDirectBinding') {
        if (knownParameters == null) {
          throw const CoreError('Direct binding editing requires generic mode');
        }
        final parameter = edit['parameter'];
        final component = get(entry, 'componentData');
        final data = has(component, 'data') ? get(component, 'data') : null;
        final previous = has(data, 'handleName') ? get(data, 'handleName') : null;
        if (data is! Obj ||
            !isHost(parameter) ||
            previous is! String ||
            !_directHandle.hasMatch(previous)) {
          throw const CoreError('Unknown observed parameter or unsupported direct handle');
        }
        final handle = 'Parameter $parameter';
        if (previous != handle) {
          replace(data, 'handleName', handle);
          touched.add(path);
        }
        continue;
      }
      if (op == 'setCaption') {
        final text = edit['text'];
        if (text is! String ||
            text.isEmpty ||
            text.length > 40 ||
            text.contains('[') ||
            text.contains(']') ||
            text.contains('/')) {
          throw const CoreError('Caption must be 1-40 characters without [ ] /');
        }
        final mapping = get(get(entry, 'handle remapping'), 'map') as List;
        final matches = [
          for (final item in mapping)
            if (get(item, 'key') == 'Caption') item as Obj,
        ];
        final found = matches.length == 1
            ? RegExp(r'^(?:WithName\[.*\]/)?(Parameter [0-9]+|Data)$')
                  .firstMatch(get(matches[0], 'value') as String)
            : null;
        if (found == null) throw const CoreError('This control has no editable caption');
        final value = 'WithName[$text]/${found.group(1)}';
        if (get(matches[0], 'value') != value) {
          replace(matches[0], 'value', value);
          touched.add(path);
        }
        continue;
      }
      if (op == 'setBinding') {
        final alias = edit['alias'], value = edit['parameter'];
        if (!isHost(value)) throw const CoreError('Unknown host parameter');
        final mapping = get(get(entry, 'handle remapping'), 'map') as List;
        final matches = [
          for (final item in mapping)
            if (get(item, 'key') == alias) item as Obj,
        ];
        if (matches.length != 1 ||
            !RegExp(r'^Parameter [0-9]+$').hasMatch(get(matches[0], 'value') as String)) {
          throw const CoreError('Only direct parameter aliases are editable');
        }
        final previous = get(matches[0], 'value') as String;
        if (!isHost(int.parse(previous.split(' ').last))) {
          throw const CoreError("Cannot change the binding's host parameter block");
        }
        if (previous != 'Parameter $value') {
          if (alias == 'Data' &&
              generatedComponentIdentifier.hasMatch(
                get(get(entry, 'componentData'), 'type') as String,
              )) {
            for (final row in mapping) {
              final old = get(row, 'value') as String;
              if (get(row, 'key') == 'Caption' &&
                  old.endsWith('/$previous') &&
                  nativeCaption(old) != null) {
                replace(row as Obj, 'value', 'WithName[${nativeCaption(old)}]/Parameter $value');
              }
            }
          }
          replace(matches[0], 'value', 'Parameter $value');
          touched.add(path);
        }
        continue;
      }
      if (op == 'setWaveStrip') {
        final component = get(entry, 'componentData') as Obj;
        final data = get(component, 'data');
        final parameter = edit['parameter'], frames = edit['frames'], bytes = edit['bytes'];
        if (get(component, 'type') != 'Image' ||
            data is! Obj ||
            !const {'Regular', 'FilmStrip'}.contains(get(data, 'imageType')) ||
            !isHost(parameter) ||
            frames is! int ||
            frames < 2 ||
            frames > 64 ||
            bytes is! Uint8List ||
            bytes.length < 33 ||
            edit['clear'] == true) {
          throw const CoreError('Select an image and a waveform parameter.');
        }
        final header = ByteData.sublistView(bytes);
        final width = header.getUint32(16), height = header.getUint32(20);
        if (width < 1 || width > 4096 || height < frames || height > 4096 || height % frames != 0) {
          throw const CoreError('Invalid waveform image dimensions.');
        }
        final image = await _stageImage(store, stage, edit, prefix: 'waves');
        replace(
          component,
          'data',
          Obj([
            Pair('version', 2),
            Pair('imageType', 'FilmStrip'),
            Pair('image', image),
            Pair('colour', '0'),
            Pair('numFrames', frames),
            Pair('handleName', 'Parameter $parameter'),
          ]),
        );
        touched.add(path);
        continue;
      }
      if (op == 'setDialStrip') {
        await _setDialStrip(entry, store, stage, edit);
        touched.add(definitionPart?.$2 ?? path);
        continue;
      }
      if (op == 'setElementColour' || op == 'setElementImage') {
        final cd = get(entry, 'componentData');
        final colour = op == 'setElementColour';
        final key = edit['property'] ?? (colour ? 'colour' : 'image');
        final data = get(cd, 'data');
        if ((edit['property'] == null && get(cd, 'type') != 'Image') ||
            key is! String ||
            !(colour ? nativeColourKeys : nativeImageKeys).contains(key) ||
            data is! Obj ||
            !has(data, key) ||
            get(data, key) is! String) {
          throw const CoreError('This control does not have the requested appearance property.');
        }
        Object? value = colour ? edit['colour'] : await _stageImage(store, stage, edit);
        if (colour && (value is! String || !_argb.hasMatch(value))) {
          throw const CoreError('Expected eight-digit ARGB colour');
        }
        if (colour) value = (value as String).toLowerCase();
        if (get(data, key) != value) {
          replace(data, key, value);
          touched.add(definitionPart?.$2 ?? path);
        }
        continue;
      }
      if (op == 'fitLabelBounds') {
        final width = edit['width'], height = edit['height'];
        final bounds = get(entry, 'bounds');
        if (width is! int ||
            height is! int ||
            width <= 0 ||
            height <= 0 ||
            get(get(entry, 'componentData'), 'type') != 'Label' ||
            bounds is! Obj ||
            get(bounds, 'boundsType') != 'Absolute') {
          throw const CoreError(
            'Fitting requires an editable label and positive integer dimensions.',
          );
        }
        final original = get(bounds, 'bounds') as String;
        final parts = original.trim().split(RegExp(r'\s+'));
        final rect = parseRect(original);
        if (rect.length != 4 || rect.any((coordinate) => !coordinate.isFinite)) {
          throw const CoreError('Invalid label bounds.');
        }
        if (rect[2] == width && rect[3] == height) continue;
        replace(bounds, 'bounds', '${parts[0]} ${parts[1]} $width $height');
        touched.add(definitionPart?.$2 ?? path);
        continue;
      }
      if (_labelOps.contains(op)) {
        final cd = get(entry, 'componentData');
        if (get(cd, 'type') != 'Label' &&
            (!const {'Knob', 'ComboBox'}.contains(get(cd, 'type')) ||
                (op != 'setLabelFont' && op != 'setLabelColourValue'))) {
          throw const CoreError('This control does not have an editable text style.');
        }
        final data = get(cd, 'data') as Obj;
        final written = definitionPart?.$2 ?? path;
        if (op == 'setLabelAlignment') {
          final style = get(data, 'textStyle') as Obj;
          final value = edit['justification'];
          if (value is! String ||
              !_labelAlignment.hasMatch(value) ||
              !has(style, 'justification') ||
              get(style, 'justification') is! String) {
            throw const CoreError('This text alignment is not available.');
          }
          if (get(style, 'justification') != value) {
            replace(style, 'justification', value);
            touched.add(written);
          }
        } else if (op == 'setLabelFont') {
          final name = edit['name'], styleName = edit['style'], height = edit['height'];
          if (!fontNames.contains(name) ||
              !fontStyles.contains(styleName) ||
              height is! num ||
              !height.isFinite ||
              height < 1 ||
              height > 256) {
            throw const CoreError('Invalid font properties');
          }
          final font = get(get(data, 'textStyle'), 'font') as Obj;
          for (final (key, val) in [('name', name), ('style', styleName), ('height', height)]) {
            if (get(font, key) != val) {
              final asFloat = key == 'height' && edit['heightIsDouble'] == true;
              replace(font, key, asFloat ? RawNumber.floating(height.toDouble()) : val);
              touched.add(written);
            }
          }
        } else if (op == 'setLabelText') {
          final value = edit['text'];
          if (value is! String ||
              value.length > 256 ||
              !has(data, 'text') ||
              get(data, 'type') != 'Text') {
            throw const CoreError('Only existing static text is editable');
          }
          if (get(data, 'text') != value) {
            replace(data, 'text', value);
            touched.add(written);
          }
        } else {
          final textStyle = get(data, 'textStyle') as Obj;
          final colour = op == 'setLabelColour'
              ? labelRoleColour(referencePalette!, roles!, edit['role'])
              : edit['colour'];
          if (colour is! String || !_argb.hasMatch(colour)) {
            throw const CoreError('Expected generic eight-digit ARGB colour');
          }
          if (get(textStyle, 'colour') != colour.toLowerCase()) {
            replace(textStyle, 'colour', colour.toLowerCase());
            touched.add(written);
          }
        }
        continue;
      }
      // setBounds, and the final step of insertInstance and duplicateInstance: the new bounds of the entry.
      final bounds = get(entry, 'bounds') as Obj;
      if (get(bounds, 'boundsType') != 'Absolute') {
        throw const CoreError('Only absolute bounds are editable at present');
      }
      final coords = edit['rect'];
      if (!_validRect(coords)) {
        throw const CoreError('Expected integer x/y/width/height with positive size');
      }
      final value = _coordText(coords);
      if (get(bounds, 'bounds') != value) {
        replace(bounds, 'bounds', value);
        touched.add(path);
      }
    }
    for (final entry in extra.entries) {
      if (touched.contains(entry.key)) await writeDoc(store, entry.key, entry.value);
    }
    if (touched.contains(path)) await writeDoc(store, path, doc);
    if (touched.contains(qpath) && qpath != path) await writeDoc(store, qpath, selection.qdoc);
  }

  await publish(store, output, root, generate);
  return {
    'output': storePath(output),
    'revision': await revision(store, output),
    'installable': false,
    if (insertedIndex != null) 'insertedIndex': insertedIndex,
    if (layersInsertedAt != null) 'layersInsertedAt': layersInsertedAt,
  };
}
