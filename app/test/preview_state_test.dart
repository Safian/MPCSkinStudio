// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/preview_state.dart';

void main() {
  test('unset gates use step zero, then follow defaults and explicit values', () {
    final state = PreviewState();
    final node = {
      'previewGates': [
        {'parameter': 8, 'min': 2, 'max': 4, 'steps': 8},
      ],
    };
    expect(state.visible(node), false);
    expect(state.visible(node, allLayers: true), true);
    state.defaults[8] = 0.5;
    expect(state.visible(node), true);
    state.set(8, 0);
    expect(state.visible(node), false);
    state.set(8, 0.5);
    expect(state.visible(node), true);
    state.set(8, 1);
    expect(state.visible(node), false);
    state.clear();
    expect(state.visible(node), true);
  });

  test('UI-local handle gates start and reset at step zero', () {
    final state = PreviewState();
    final upper = {
      'previewGates': [
        {'local': 'Local/3/layer', 'min': 1, 'max': 1, 'steps': 3},
      ],
    };
    expect(state.visible(upper), false);
    state.setLocal('Local/3/layer', 0);
    expect(state.visible(upper), false);
    state.setLocal('Local/3/layer', 1);
    expect(state.visible(upper), true);
    state.setLocal('Local/3/layer', null);
    expect(state.visible(upper), false);
    state.setLocal('Local/3/layer', 2);
    state.clear();
    expect(state.locals, isEmpty);
  });

  test('native Play shows a single oscillator layer and omits host markers', () {
    final state = PreviewState()..defaults = {593: 1 / 9};
    final layers = [
      for (var i = 1; i <= 2; i++)
        {
          'previewGates': [
            {'parameter': 593, 'min': 1, 'max': 2, 'steps': 10},
            {'parameter': 195, 'min': 0, 'max': 0, 'steps': 5},
            {'parameter': 593, 'min': i, 'max': i, 'steps': 10},
          ],
        },
    ];
    expect(layers.where(state.visible).single, same(layers.first));
    state.set(593, 2 / 9);
    expect(layers.where(state.visible).single, same(layers.last));
    state.set(195, 1 / 4);
    expect(layers.where(state.visible), isEmpty);
    for (final kind in ['Marker', 'Instance', 'Background Sentinel']) {
      final cue = {'type': 'Image', 'name': 'Overlay $kind play1'};
      expect(state.visible(cue), false);
      expect(state.visible(cue, allLayers: true), false);
    }
  });

  test('indicator groups light the member selected by the bound value', () {
    final state = PreviewState();
    expect(state.indicatorOn(null, 0, 2), false);
    expect(state.indicatorOn(5, 0, 2), true);
    expect(state.indicatorOn(5, 1, 2), false);
    state.set(5, 1);
    expect(state.indicatorOn(5, 1, 2), true);
    expect(state.indicatorOn(5, 0, 1), false);
  });

  test('slider reveal spans follow the reveal type', () {
    final state = PreviewState();
    expect(state.reveal('Normal', 0.25), (0.0, 0.25));
    expect(state.reveal(null, 0.25), (0.0, 0.25));
    expect(state.reveal('Inverted', 0.25), (0.75, 1.0));
    expect(state.reveal('Bipolar', 0.25), (0.25, 0.5));
    expect(state.reveal('Bipolar', 0.75), (0.5, 0.75));
  });

  test('WhenFocussed entries need focus rings and clear resets the overlay', () {
    final state = PreviewState();
    final ring = {
      'bounds': {'whenVisible': 'WhenFocussed'},
    };
    expect(state.visible(ring), false);
    state.showFocus = true;
    expect(state.visible(ring), true);
    state.overlay = 'nativeListOverlay';
    state.clear();
    expect(state.overlay, isNull);
    expect(state.visible(ring), false);
  });

  test('filmstrip frames clamp and invert', () {
    final state = PreviewState();
    state.set(7, 0.5);
    expect(state.frame(7, 5), 2);
    state.set(7, 3);
    expect(state.frame(7, 5), 4);
    expect(state.frame(7, 5, invert: true), 0);
    expect(state.frame(7, 1), 0);
  });

  test('value labels show the host display string of the engine scale', () {
    Map<String, dynamic> kit(String unit, int decimals) => {
      'style': 'kit',
      'unit': unit,
      'decimals': decimals,
      'pan': false,
    };
    expect(
      PreviewState.formatValue({
        'min': 0,
        'max': 100,
        'scale': 'linear',
        'format': kit('percent', 1),
      }, 0.3),
      '30.0%',
    );
    expect(
      PreviewState.formatValue({
        'min': -60,
        'max': 6,
        'scale': 'exp_skew',
        'skew': 2.5,
        'format': kit('dB', 1),
      }, 1),
      '+6.0 dB',
    );
    expect(
      PreviewState.formatValue({
        'min': 0,
        'max': 10000,
        'scale': 'exp_skew',
        'skew': 0.3,
        'format': kit('ms', 1),
      }, 0.1022565),
      '5.0 ms',
    );
    expect(
      PreviewState.formatValue({
        'min': 0,
        'max': 1,
        'scale': 'stepped',
        'choices': ['Off', 'On'],
        'format': kit('none', 0),
      }, 1),
      'On',
    );
    expect(PreviewState.formatValue({'text': 'MAIN'}, 0), 'MAIN');
  });

  test('hasLocalHold suppresses echo readings during active drag and settle window', () {
    final state = PreviewState()
      ..live = {
        42: {'value': 0.9},
      };
    expect(state.hasLocalHold, isFalse);
    expect(state.reading(42), isNotNull);
    state.beginInteraction(42);
    state.set(42, 0.25);
    expect(state.hasLocalHold, isTrue);
    expect(state.reading(42), isNull);
    expect(state.value(42), 0.25);
    state.endInteraction(42, hold: const Duration(milliseconds: 500));
    expect(state.activeParameter, isNull);
    expect(state.hasLocalHold, isTrue);
    expect(state.reading(42), isNull);
    expect(state.value(42), 0.25);
  });
}
