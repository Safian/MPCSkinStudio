// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'lossless_json.dart';

// Only recognised Studio resources. Never take asset names from a model.
final _surface = RegExp(
  r'^(btn_|selector_(face|dropdown)_|native_(action|kbd|list)_|hdr_|play_(header|smooth)_|name_value_|filter_native_|osc_btn_|mod_(action|toggle)_|fx_(dropdown|subtab|tile)_|solo_mute_|tune_track_|lfo_edit_|(env|master|oscMultiEnv|oscSetup)NativeActiveText_|oscSetupActiveText_|voiceActive_|voiceNativeTargets_)[a-zA-Z0-9_.-]+\.png$',
);

enum SurfaceType { dial, pointer, frame, button }

SurfaceType? studioSurface(String name) {
  if (RegExp(r'^rotary_ring_(uni|bi)(_disabled)?_32f\.png$').hasMatch(name)) {
    return SurfaceType.dial;
  }
  if (name == 'rotary_pointer.png' || name == 'rotary_pointer_disabled.png') {
    return SurfaceType.pointer;
  }
  if (RegExp(r'^curve_host_[a-z]+\.png$').hasMatch(name)) {
    return SurfaceType.frame;
  }
  return _surface.hasMatch(name) ? SurfaceType.button : null;
}

bool finishFrames(Object? node, Map<String, String> roles) {
  var changed = false;
  if (node is List) {
    for (final child in node) {
      changed = finishFrames(child, roles) || changed;
    }
  } else if (node is Obj) {
    for (final pair in node.pairs) {
      final value = unraw(pair.value);
      if (value is String &&
          const {
            'colour',
            'outlineColour',
            'backgroundColour',
            'fillColour',
            'lineColour',
          }.contains(pair.key)) {
        final next = roles[value.toLowerCase()];
        if (next != null && next != value) {
          pair.value = next;
          changed = true;
        }
      } else if (value is List || value is Obj) {
        changed = finishFrames(value, roles) || changed;
      }
    }
  }
  return changed;
}
