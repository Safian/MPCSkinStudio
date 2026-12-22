// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
part of 'skin_edits.dart';

/// SDK 6.2. The bounds, remappings, and visibility conditions stay on the
/// original instance. A FilmStrip uses a different data schema from Generic.
Future<void> _setDialStrip(Obj entry, SkinStore store, String stage, Json edit) async {
  final component = get(entry, 'componentData');
  final data = get(component, 'data');
  if (component is! Obj ||
      get(component, 'type') != 'Knob' ||
      data is! Obj ||
      !const {'GenericNoLabel', 'FilmStrip'}.contains(get(data, 'knobType'))) {
    throw const CoreError('Select a knob with a separate label.');
  }
  final frames = edit['frames'];
  final bytes = edit['bytes'];
  if (frames is! int || frames < 2 || frames > 1024 || bytes is! Uint8List || bytes.length < 33) {
    throw const CoreError('Invalid knob artwork.');
  }
  final header = ByteData.sublistView(bytes);
  final width = header.getUint32(16);
  final height = header.getUint32(20);
  if (width < 1 || width * frames != height || height > 4096) {
    throw const CoreError('Use square PNG frames in a vertical strip up to 4096 px.');
  }
  final path = await _stageImage(store, stage, edit, prefix: 'dial');
  replace(
    component,
    'data',
    Obj([
      Pair('version', 3),
      Pair('knobType', 'FilmStrip'),
      Pair('filmStrip', path),
      Pair('numFrames', frames),
      Pair('invert', has(data, 'invert') && get(data, 'invert') == true),
      Pair('dragOrientation', get(data, 'dragOrientation')),
      Pair('handleName', get(data, 'handleName')),
      if (has(data, 'ignoreMousePresses'))
        Pair('ignoreMousePresses', get(data, 'ignoreMousePresses')),
    ]),
  );
}
