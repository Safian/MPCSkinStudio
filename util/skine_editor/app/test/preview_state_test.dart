// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/preview_state.dart';

void main() {
  test('unknown gates remain visible, known normalized values select states', () {
    final state = PreviewState();
    final node = {'previewGates':[{'parameter':8,'min':2,'max':4,'steps':8}]};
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

  test('filmstrip frames clamp and invert', () {
    final state = PreviewState();
    state.set(7, 0.5);
    expect(state.frame(7, 5), 2);
    state.set(7, 3);
    expect(state.frame(7, 5), 4);
    expect(state.frame(7, 5, invert:true), 0);
    expect(state.frame(7, 1), 0);
  });
}
