// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter/widgets.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/label_layout.dart';
import 'package:synthyboy_skin_studio/tool_bridge.dart';

Json _label(String type, {String? text}) => {
  'type': 'Label',
  'nodes': [
    {
      'type': 'Label',
      'data': {
        'type': type,
        'handleName': 'Data',
        if (text != null) 'text': text,
        'textStyle': {
          'font': {'name': 'Titillium Web', 'style': 'Regular', 'height': 26.0},
        },
      },
    },
  ],
};

Size _naturalSize(String text) {
  final painter = TextPainter(
    text: TextSpan(
      text: text,
      style: const TextStyle(
        fontFamily: 'Titillium Web',
        fontSize: 26.0 / 1.521,
        fontWeight: FontWeight.w400,
      ),
    ),
    textDirection: TextDirection.ltr,
    maxLines: 1,
  );
  try {
    painter.layout();
    return Size(painter.width.ceilToDouble(), painter.height.ceilToDouble());
  } finally {
    painter.dispose();
  }
}

void main() {
  testWidgets('a Name label fits the Name sample exactly without padding', (_) async {
    expect(catalogueLabelSize(_label('Name')), _naturalSize('Name'));
  });

  testWidgets('a Text label uses its literal caption and natural single-line size', (_) async {
    const caption = 'FX';
    expect(catalogueLabelSize(_label('Text', text: caption)), _naturalSize(caption));
  });

  testWidgets('non-label catalogue entries retain their original size', (_) async {
    expect(
      catalogueLabelSize({
        'type': 'Knob',
        'nodes': [
          {
            'type': 'Knob',
            'data': {'handleName': 'Data'},
          },
        ],
      }),
      isNull,
    );
  });
}
