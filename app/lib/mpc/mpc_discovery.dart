// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter/foundation.dart' show visibleForTesting;

import '../core/studio_log.dart';
import 'mpc_remote_models.dart';

const bool discoverySupported = true;

/// Replaces the network scan in a harness, such as tool/render_screens.dart, that must not touch the LAN.
@visibleForTesting
List<DiscoveredMpc>? scanResultOverride;

Future<List<DiscoveredMpc>> discoverLanMpcs({
  void Function(DiscoveredMpc)? onFound,
}) async {
  if (scanResultOverride case final results?) {
    results.forEach(onFound ?? (_) {});
    return results;
  }
  final watch = Stopwatch()..start();
  final found = <String, DiscoveredMpc>{};

  void emit(DiscoveredMpc candidate) {
    final existing = found[candidate.endpoint];
    if (existing == null) {
      found[candidate.endpoint] = candidate;
      onFound?.call(candidate);
      return;
    }
    final merged = DiscoveredMpc(
      host: existing.host,
      port: existing.port,
      hostname: existing.hostname ?? candidate.hostname,
      banner: existing.banner ?? candidate.banner,
      modelGuess: existing.modelGuess ?? candidate.modelGuess,
      likelyMpc: existing.likelyMpc || candidate.likelyMpc,
    );
    found[candidate.endpoint] = merged;
    if (merged.hostname != existing.hostname ||
        merged.modelGuess != existing.modelGuess ||
        merged.likelyMpc != existing.likelyMpc ||
        merged.banner != existing.banner) {
      onFound?.call(merged);
    }
  }

  await Future.wait([
    _lookupKnownMpcHostnames(emit).catchError((Object e) {
      StudioLog.warn('discovery', 'mDNS hostname lookup skipped: $e');
    }),
    _browseMdns(emit).catchError((Object e) {
      StudioLog.warn('discovery', 'mDNS browse skipped: $e');
    }),
    _probeLanSsh(emit).catchError((Object e) {
      StudioLog.warn('discovery', 'LAN SSH probe error: $e');
    }),
  ]);

  final results = found.values.toList()
    ..sort((a, b) {
      if (a.likelyMpc != b.likelyMpc) return a.likelyMpc ? -1 : 1;
      return a.displayTitle.toLowerCase().compareTo(b.displayTitle.toLowerCase());
    });
  StudioLog.info(
    'discovery',
    'LAN discovery finished (${results.length} hosts)',
    durationMs: watch.elapsedMilliseconds,
  );
  return results;
}

Future<void> _browseMdns(void Function(DiscoveredMpc) emit) async {
  final socket = await RawDatagramSocket.bind(InternetAddress.anyIPv4, 0, reuseAddress: true);
  final mdnsAddr = InternetAddress('224.0.0.251');
  final hostIps = <String, String>{};
  final srvTargets = <String, (String target, int port)>{};

  void handlePacket(Uint8List data) {
    if (data.length < 12) return;
    final view = ByteData.sublistView(data);
    final qdCount = view.getUint16(4);
    final anCount = view.getUint16(6);
    final nsCount = view.getUint16(8);
    final arCount = view.getUint16(10);

    var offset = 12;
    for (var i = 0; i < qdCount; i++) {
      final skipped = _skipDnsName(data, offset);
      if (skipped < 0 || skipped + 4 > data.length) return;
      offset = skipped + 4;
    }

    final totalRecords = anCount + nsCount + arCount;
    for (var i = 0; i < totalRecords && offset + 10 <= data.length; i++) {
      final (name, nextOffset) = _readDnsName(data, offset);
      if (name == null || nextOffset + 10 > data.length) return;
      final type = view.getUint16(nextOffset);
      final rdLen = view.getUint16(nextOffset + 8);
      final rdataStart = nextOffset + 10;
      if (rdataStart + rdLen > data.length) return;

      if (type == 1 && rdLen == 4) {
        // A record
        final ip =
            '${data[rdataStart]}.${data[rdataStart + 1]}.${data[rdataStart + 2]}.${data[rdataStart + 3]}';
        hostIps[name.toLowerCase()] = ip;
        emit(_classifyHost(ip, 22, hostname: name, banner: null));
      } else if (type == 33 && rdLen >= 6) {
        // SRV record
        final port = view.getUint16(rdataStart + 4);
        final (target, _) = _readDnsName(data, rdataStart + 6);
        if (target != null) {
          srvTargets[name.toLowerCase()] = (target, port);
        }
      }
      offset = rdataStart + rdLen;
    }

    for (final entry in srvTargets.entries) {
      final (target, port) = entry.value;
      final ip = hostIps[target.toLowerCase()];
      if (ip != null) {
        emit(_classifyHost(ip, port, hostname: target, banner: null));
      }
    }
  }

  final sub = socket.listen((event) {
    if (event != RawSocketEvent.read) return;
    while (true) {
      final dg = socket.receive();
      if (dg == null) break;
      handlePacket(dg.data);
    }
  });

  try {
    socket.send(_buildMdnsPtrQuery('_ssh._tcp.local'), mdnsAddr, 5353);
    socket.send(_buildMdnsPtrQuery('_workstation._tcp.local'), mdnsAddr, 5353);
    await Future<void>.delayed(const Duration(milliseconds: 1400));
  } finally {
    await sub.cancel();
    socket.close();
  }
}

Uint8List _buildMdnsPtrQuery(String service) {
  final labels = service.split('.');
  final buf = BytesBuilder(copy: false);
  // Header: ID=0, Flags=0, QDCOUNT=1, AN=0, NS=0, AR=0
  buf.add(const [0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0]);
  for (final label in labels) {
    final bytes = utf8.encode(label);
    buf.addByte(bytes.length);
    buf.add(bytes);
  }
  buf.addByte(0);
  // QTYPE = PTR (12), QCLASS = IN (1)
  buf.add(const [0, 12, 0, 1]);
  return buf.takeBytes();
}

int _skipDnsName(Uint8List data, int offset) {
  var pos = offset;
  var hops = 0;
  while (pos < data.length && hops < 64) {
    final len = data[pos];
    if (len == 0) return pos + 1;
    if ((len & 0xC0) == 0xC0) {
      return pos + 2 <= data.length ? pos + 2 : -1;
    }
    pos += 1 + len;
    hops++;
  }
  return -1;
}

(String?, int) _readDnsName(Uint8List data, int offset) {
  final parts = <String>[];
  var pos = offset;
  var endPos = -1;
  var hops = 0;
  while (pos < data.length && hops < 64) {
    final len = data[pos];
    if (len == 0) {
      if (endPos < 0) endPos = pos + 1;
      break;
    }
    if ((len & 0xC0) == 0xC0) {
      if (pos + 1 >= data.length) return (null, data.length);
      if (endPos < 0) endPos = pos + 2;
      final ptr = ((len & 0x3F) << 8) | data[pos + 1];
      if (ptr >= data.length) return (null, endPos);
      pos = ptr;
      hops++;
      continue;
    }
    pos++;
    if (pos + len > data.length) return (null, data.length);
    parts.add(utf8.decode(Uint8List.sublistView(data, pos, pos + len), allowMalformed: true));
    pos += len;
    hops++;
  }
  if (endPos < 0) endPos = pos;
  return (parts.isEmpty ? null : parts.join('.'), endPos);
}

const List<String> _knownMpcHostnames = [
  'mpc-xl.local',
  'mpc-x.local',
  'mpc-key-61.local',
  'mpc-key-37.local',
  'mpc-live-3.local',
  'mpc-live-iii.local',
  'mpc-live-2.local',
  'mpc-live-ii.local',
  'mpc-live.local',
  'mpc-one-plus.local',
  'mpc-one.local',
  'akai-force.local',
  'force.local',
  'mpc.local',
];

Future<void> _lookupKnownMpcHostnames(void Function(DiscoveredMpc) emit) async {
  await Future.wait([
    for (final host in _knownMpcHostnames)
      () async {
        try {
          final addrs = await InternetAddress.lookup(
            host,
            type: InternetAddressType.IPv4,
          ).timeout(const Duration(milliseconds: 2500));
          for (final addr in addrs) {
            final ip = addr.address;
            if (!_isPrivateLanIp(ip)) continue;
            await _probeHost(ip, emit, knownHostname: host);
          }
        } catch (_) {}
      }(),
  ]);
}

Future<void> _probeLanSsh(void Function(DiscoveredMpc) emit) async {
  final interfaces = await NetworkInterface.list(
    includeLoopback: false,
    type: InternetAddressType.IPv4,
  );
  interfaces.sort((a, b) {
    int rank(String name) {
      final n = name.toLowerCase();
      if (n.startsWith('en') || n.startsWith('wlan') || n.startsWith('eth')) return 0;
      if (n.startsWith('utun') || n.startsWith('tun') || n.startsWith('bridge')) return 2;
      return 1;
    }
    return rank(a.name).compareTo(rank(b.name));
  });

  final subnets = <String, String>{};
  for (final iface in interfaces) {
    for (final addr in iface.addresses) {
      final ip = addr.address;
      if (!_isPrivateLanIp(ip)) continue;
      final lastDot = ip.lastIndexOf('.');
      if (lastDot <= 0) continue;
      final prefix = ip.substring(0, lastDot);
      subnets.putIfAbsent(prefix, () => ip);
      if (subnets.length >= 4) break;
    }
    if (subnets.length >= 4) break;
  }

  for (final entry in subnets.entries) {
    final prefix = entry.key;
    final selfIp = entry.value;
    final ips = <String>[
      for (var host = 1; host <= 254; host++)
        if ('$prefix.$host' != selfIp) '$prefix.$host',
    ];

    const batchSize = 24;
    for (var i = 0; i < ips.length; i += batchSize) {
      final end = (i + batchSize < ips.length) ? i + batchSize : ips.length;
      await Future.wait([
        for (var j = i; j < end; j++) _probeHost(ips[j], emit),
      ]);
    }
  }
}

bool _isPrivateLanIp(String ip) {
  final parts = ip.split('.');
  if (parts.length != 4) return false;
  final a = int.tryParse(parts[0]);
  final b = int.tryParse(parts[1]);
  if (a == null || b == null) return false;
  if (a == 192 && b == 168) return true;
  if (a == 10) return true;
  if (a == 172 && b >= 16 && b <= 31 && b != 17) return true;
  return false;
}

Future<void> _probeHost(
  String ip,
  void Function(DiscoveredMpc) emit, {
  String? knownHostname,
}) async {
  Socket? socket;
  try {
    socket = await Socket.connect(ip, 22, timeout: const Duration(milliseconds: 800));
    String? banner;
    try {
      final chunk = await socket.first.timeout(const Duration(milliseconds: 450));
      final text = utf8.decode(chunk, allowMalformed: true).trim();
      if (text.startsWith('SSH-')) {
        banner = text.split('\n').first.trim();
      }
    } catch (_) {
      // Port 22 is open even if the banner didn't arrive within 450ms.
    }
    socket.destroy();
    socket = null;

    var hostname = knownHostname;
    if (hostname == null) {
      try {
        final rev = await InternetAddress(ip).reverse().timeout(const Duration(milliseconds: 350));
        if (rev.host.isNotEmpty && rev.host != ip) {
          hostname = rev.host;
        }
      } catch (_) {}
    }

    emit(_classifyHost(ip, 22, hostname: hostname, banner: banner));
  } catch (_) {
    // Unreachable or port 22 closed.
  } finally {
    socket?.destroy();
  }
}

DiscoveredMpc _classifyHost(
  String host,
  int port, {
  String? hostname,
  String? banner,
}) {
  final lowerName = (hostname ?? '').toLowerCase();
  final lowerBanner = (banner ?? '').toLowerCase();
  String? modelGuess;
  if (lowerName.contains('mpc-xl') || lowerName.contains('mpcxl')) {
    modelGuess = 'MPC XL';
  } else if (lowerName.contains('key-61') || lowerName.contains('mpckey61')) {
    modelGuess = 'MPC Key 61';
  } else if (lowerName.contains('key-37') || lowerName.contains('mpckey37')) {
    modelGuess = 'MPC Key 37';
  } else if (lowerName.contains('live-3') || lowerName.contains('live-iii')) {
    modelGuess = 'MPC Live III';
  } else if (lowerName.contains('live-2') || lowerName.contains('live-ii')) {
    modelGuess = 'MPC Live II';
  } else if (lowerName.contains('live')) {
    modelGuess = 'MPC Live';
  } else if (lowerName.contains('one-plus') || lowerName.contains('one+')) {
    modelGuess = 'MPC One+';
  } else if (lowerName.contains('mpc-one') || lowerName.contains('mpcone')) {
    modelGuess = 'MPC One';
  } else if (lowerName.contains('mpc-x') || lowerName.contains('mpcx')) {
    modelGuess = 'MPC X';
  } else if (lowerName.contains('force')) {
    modelGuess = 'Akai Force';
  }

  final likelyMpc =
      modelGuess != null ||
      RegExp(r'(mpc|akai|inmusic|force)').hasMatch(lowerName) ||
      lowerBanner.contains('dropbear');

  return DiscoveredMpc(
    host: host,
    port: port,
    hostname: hostname,
    banner: banner,
    modelGuess: modelGuess,
    likelyMpc: likelyMpc,
  );
}
