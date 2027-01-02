// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:typed_data';

import 'wav_processor.dart';

/// Length and root note of a WAV file, as the sample list shows them.
class WavSummary {
  const WavSummary({required this.seconds, this.rootNote});

  final double seconds;
  final int? rootNote;
}

/// Reads a [WavSummary] from a file of [size] bytes without reading the audio:
/// only the chunk headers and the small metadata chunks are fetched through
/// [read]. Returns `null` when the file is not a WAV that [WavFile] understands.
Future<WavSummary?> readWavSummary(
  int size,
  Future<Uint8List> Function(int offset, int length) read,
) async {
  if (size < 12) return null;
  final head = await read(0, 12);
  if (head.length < 12 ||
      String.fromCharCodes(head, 0, 4) != 'RIFF' ||
      String.fromCharCodes(head, 8, 12) != 'WAVE') {
    return null;
  }
  // The metadata chunks are collected into a WAV without audio, which the
  // ordinary parser then reads.
  final meta = BytesBuilder()..add(head);
  int? bytesPerSecond;
  int? dataBytes;
  var offset = 12;
  for (var count = 0; count < 64 && offset + 8 <= size; count++) {
    final header = await read(offset, 8);
    if (header.length < 8) break;
    final id = String.fromCharCodes(header, 0, 4);
    final length = ByteData.sublistView(header).getUint32(4, Endian.little);
    if (id == 'data') {
      dataBytes = length;
    } else if (const {'fmt ', 'acid', 'smpl', 'LIST'}.contains(id) && length <= 64 * 1024) {
      final body = await read(offset + 8, length);
      if (body.length < length) break;
      if (id == 'fmt ' && length >= 16) {
        final view = ByteData.sublistView(body);
        bytesPerSecond = view.getUint32(4, Endian.little) * view.getUint16(12, Endian.little);
      }
      meta
        ..add(header)
        ..add(body);
      if (length.isOdd) meta.addByte(0);
    }
    offset += 8 + length + (length.isOdd ? 1 : 0);
  }
  if (dataBytes == null || bytesPerSecond == null || bytesPerSecond <= 0) return null;
  meta.add(const [0x64, 0x61, 0x74, 0x61, 0, 0, 0, 0]); // an empty `data` chunk
  try {
    return WavSummary(
      seconds: dataBytes / bytesPerSecond,
      rootNote: WavFile.parse(meta.takeBytes()).info.rootNote,
    );
  } on FormatException {
    return null;
  }
}
