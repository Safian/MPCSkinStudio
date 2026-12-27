// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:convert';

import 'bridge_types.dart';

/// How Live Play sends parameter changes to the connected MPC.
enum LiveControlTransport {
  /// Sends MIDI CC when the parameter is mapped (background-safe, works even
  /// behind MPC popups), otherwise injects Touch while SynthyBoy is visible.
  auto('Auto (MIDI CC + Touch)'),

  /// Touch injection only (blocked automatically when an MPC popup covers SynthyBoy).
  touch('Touch only (foreground)'),

  /// MIDI CC over ALSA/SSH only (background-safe, never injects touch).
  midi('MIDI CC only (background)');

  const LiveControlTransport(this.label);

  final String label;

  static LiveControlTransport parse(String? raw) => switch (raw?.trim().toLowerCase()) {
    'touch' => LiveControlTransport.touch,
    'midi' => LiveControlTransport.midi,
    _ => LiveControlTransport.auto,
  };
}

/// Single VST parameter → MIDI Control Change binding.
class MidiCcBinding {
  const MidiCcBinding({
    required this.parameterId,
    required this.channel,
    required this.cc,
    this.label,
  });

  final int parameterId;
  final int channel;
  final int cc;
  final String? label;

  MidiCcBinding normalized() => MidiCcBinding(
    parameterId: parameterId < 0 ? 0 : parameterId,
    channel: channel.clamp(1, 16),
    cc: cc.clamp(0, 127),
    label: label?.trim().isEmpty == true ? null : label?.trim(),
  );

  int valueForNormalized(double normalized) =>
      (normalized.isFinite ? normalized.clamp(0.0, 1.0) * 127.0 : 0.0).round().clamp(0, 127);

  List<int> encodeNormalized(double normalized) => encodeValue(valueForNormalized(normalized));

  List<int> encodeValue(int value) {
    final ch = (channel.clamp(1, 16) - 1) & 0x0F;
    return [0xB0 | ch, cc.clamp(0, 127) & 0x7F, value.clamp(0, 127)];
  }

  String encodeHex(int value) {
    final bytes = encodeValue(value);
    return bytes.map((b) => b.toRadixString(16).toUpperCase().padLeft(2, '0')).join(' ');
  }

  Json toJson() => {
    'parameterId': parameterId,
    'channel': channel.clamp(1, 16),
    'cc': cc.clamp(0, 127),
    if (label != null && label!.trim().isNotEmpty) 'label': label!.trim(),
  };

  static MidiCcBinding? fromJson(Object? raw) {
    if (raw is! Map) return null;
    final id = raw['parameterId'];
    final channel = raw['channel'];
    final cc = raw['cc'];
    if (id is! num || channel is! num || cc is! num) return null;
    final paramId = id.toInt();
    if (paramId < 0) return null;
    return MidiCcBinding(
      parameterId: paramId,
      channel: channel.toInt().clamp(1, 16),
      cc: cc.toInt().clamp(0, 127),
      label: raw['label'] is String ? (raw['label'] as String).trim() : null,
    ).normalized();
  }
}

/// Immutable map of `parameterId -> MidiCcBinding`.
class MidiCcMap {
  const MidiCcMap(this._bindings);

  final Map<int, MidiCcBinding> _bindings;

  bool get isEmpty => _bindings.isEmpty;
  int get length => _bindings.length;
  Iterable<MidiCcBinding> get values => _bindings.values;
  Map<int, MidiCcBinding> get asMap => Map<int, MidiCcBinding>.unmodifiable(_bindings);

  MidiCcBinding? bindingFor(int parameterId) => _bindings[parameterId];

  MidiCcMap withBinding(MidiCcBinding binding) {
    final clean = binding.normalized();
    return MidiCcMap({..._bindings, clean.parameterId: clean});
  }

  MidiCcMap withAll(Iterable<MidiCcBinding> items) {
    final next = <int, MidiCcBinding>{..._bindings};
    for (final item in items) {
      final clean = item.normalized();
      next[clean.parameterId] = clean;
    }
    return MidiCcMap(next);
  }

  MidiCcMap withoutBinding(int parameterId) {
    if (!_bindings.containsKey(parameterId)) return this;
    final next = <int, MidiCcBinding>{..._bindings}..remove(parameterId);
    return MidiCcMap(next);
  }

  Json toJson() => {
    'version': 1,
    'bindings': [
      for (final b
          in _bindings.values.toList()..sort((a, b) => a.parameterId.compareTo(b.parameterId)))
        b.toJson(),
    ],
  };

  String toJsonString() => const JsonEncoder.withIndent('  ').convert(toJson());

  static MidiCcMap fromJson(Object? raw) {
    if (raw is! Map) return const MidiCcMap({});
    final list = raw['bindings'];
    if (list is! List) return const MidiCcMap({});
    final map = <int, MidiCcBinding>{};
    for (final item in list) {
      final parsed = MidiCcBinding.fromJson(item);
      if (parsed != null) map[parsed.parameterId] = parsed;
    }
    return MidiCcMap(map);
  }

  static MidiCcMap fromJsonString(String raw) {
    try {
      return fromJson(jsonDecode(raw));
    } catch (_) {
      return const MidiCcMap({});
    }
  }

  /// Builds a starter MIDI CC mapping for SynthyBoy-style parameter catalogues.
  static MidiCcMap synthyBoyStarterPreset(List<Json> parameters, {int channel = 1}) {
    final ch = channel.clamp(1, 16);
    const rules = <({int cc, List<String> exact, List<String> contains})>[
      (cc: 74, exact: ['filter 1 cutoff', 'f1 cutoff'], contains: ['filter 1', 'cutoff']),
      (
        cc: 71,
        exact: ['filter 1 resonance', 'filter 1 reso', 'f1 reso'],
        contains: ['filter 1', 'reso'],
      ),
      (cc: 76, exact: ['filter 2 cutoff', 'f2 cutoff'], contains: ['filter 2', 'cutoff']),
      (
        cc: 77,
        exact: ['filter 2 resonance', 'filter 2 reso', 'f2 reso'],
        contains: ['filter 2', 'reso'],
      ),
      (cc: 73, exact: ['env 1 attack'], contains: ['env 1', 'attack']),
      (cc: 75, exact: ['env 1 decay'], contains: ['env 1', 'decay']),
      (cc: 70, exact: ['env 1 sustain'], contains: ['env 1', 'sustain']),
      (cc: 72, exact: ['env 1 release'], contains: ['env 1', 'release']),
      (
        cc: 7,
        exact: ['master volume', 'output level', 'main level', 'volume'],
        contains: ['master', 'volume'],
      ),
      (cc: 10, exact: ['master pan', 'output pan', 'pan'], contains: ['master', 'pan']),
      (cc: 16, exact: ['lfo 1 rate', 'lfo1 rate'], contains: ['lfo 1', 'rate']),
      (cc: 17, exact: ['lfo 1 depth', 'lfo 1 amount', 'lfo1 depth'], contains: ['lfo 1', 'depth']),
      (cc: 20, exact: ['macro 1'], contains: ['macro 1']),
      (cc: 21, exact: ['macro 2'], contains: ['macro 2']),
      (cc: 22, exact: ['macro 3'], contains: ['macro 3']),
      (cc: 23, exact: ['macro 4'], contains: ['macro 4']),
    ];

    final rows = <(int id, String name, String lower)>[];
    for (final row in parameters) {
      final id = row['index'];
      final name = row['name']?.toString().trim() ?? '';
      if (id is int && id >= 0 && name.isNotEmpty) {
        rows.add((id, name, name.toLowerCase()));
      }
    }

    final usedIds = <int>{};
    final usedCcs = <int>{};
    final out = <int, MidiCcBinding>{};

    for (final rule in rules) {
      if (usedCcs.contains(rule.cc)) continue;
      (int id, String name, String lower)? match;
      for (final row in rows) {
        if (usedIds.contains(row.$1)) continue;
        if (rule.exact.contains(row.$3)) {
          match = row;
          break;
        }
      }
      if (match == null) {
        for (final row in rows) {
          if (usedIds.contains(row.$1)) continue;
          if (rule.contains.every((needle) => row.$3.contains(needle))) {
            match = row;
            break;
          }
        }
      }
      if (match != null) {
        usedIds.add(match.$1);
        usedCcs.add(rule.cc);
        out[match.$1] = MidiCcBinding(
          parameterId: match.$1,
          channel: ch,
          cc: rule.cc,
          label: match.$2,
        );
      }
    }
    return MidiCcMap(out);
  }
}

/// Serializable Live Play control preferences.
class LiveControlConfig {
  const LiveControlConfig({
    this.transport = LiveControlTransport.auto,
    this.syncTabsToMpc = true,
    this.midiCcMap = const MidiCcMap({}),
    this.customMidiPort,
  });

  final LiveControlTransport transport;
  final bool syncTabsToMpc;
  final MidiCcMap midiCcMap;
  final String? customMidiPort;

  LiveControlConfig copyWith({
    LiveControlTransport? transport,
    bool? syncTabsToMpc,
    MidiCcMap? midiCcMap,
    String? customMidiPort,
    bool clearCustomMidiPort = false,
  }) => LiveControlConfig(
    transport: transport ?? this.transport,
    syncTabsToMpc: syncTabsToMpc ?? this.syncTabsToMpc,
    midiCcMap: midiCcMap ?? this.midiCcMap,
    customMidiPort: clearCustomMidiPort ? null : (customMidiPort ?? this.customMidiPort),
  );

  Json toJson() => {
    'version': 1,
    'transport': transport.name,
    'syncTabsToMpc': syncTabsToMpc,
    if (customMidiPort != null && customMidiPort!.trim().isNotEmpty)
      'customMidiPort': customMidiPort!.trim(),
    'midiCcMap': midiCcMap.toJson(),
  };

  String toJsonString() => const JsonEncoder.withIndent('  ').convert(toJson());

  static LiveControlConfig fromJson(Object? raw) {
    if (raw is! Map) return const LiveControlConfig();
    final port = raw['customMidiPort'] is String ? (raw['customMidiPort'] as String).trim() : null;
    return LiveControlConfig(
      transport: LiveControlTransport.parse(raw['transport']?.toString()),
      syncTabsToMpc: raw['syncTabsToMpc'] is bool ? raw['syncTabsToMpc'] as bool : true,
      midiCcMap: MidiCcMap.fromJson(raw['midiCcMap']),
      customMidiPort: port == null || port.isEmpty ? null : port,
    );
  }

  static LiveControlConfig fromJsonString(String raw) {
    try {
      return fromJson(jsonDecode(raw));
    } catch (_) {
      return const LiveControlConfig();
    }
  }
}
