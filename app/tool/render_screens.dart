// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Draws the main screens into PNG files without a display, for layout review. Not a test and not part of the
// suite: run it through tool/render_screens.sh. Everything shown is made up: the MPCs are fakes that answer
// from this file, the network scan is replaced, the store is in memory and the assistant is a server on
// 127.0.0.1 with fixed replies.

// ignore_for_file: invalid_use_of_visible_for_testing_member

import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/foundation.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:tuiskindeck/ai_settings.dart';
import 'package:tuiskindeck/core/dart_bridge.dart';
import 'package:tuiskindeck/core/parameter_catalogue.dart';
import 'package:tuiskindeck/core/scene/scene.dart';
import 'package:tuiskindeck/core/scene/scene_agent.dart';
import 'package:tuiskindeck/core/skin_core.dart' show SdkKit;
import 'package:tuiskindeck/core/skin_projects.dart' show importSkinFiles;
import 'package:tuiskindeck/core/skin_store.dart';
import 'package:tuiskindeck/core/wav_envelope.dart';
import 'package:tuiskindeck/core/wav_processor.dart';
import 'package:tuiskindeck/document.dart';
import 'package:tuiskindeck/features/shell/app_shell.dart';
import 'package:tuiskindeck/features/skin_studio/scene_project.dart';
import 'package:tuiskindeck/main.dart';
import 'package:tuiskindeck/mpc/lan_device.dart';
import 'package:tuiskindeck/mpc/lan_sessions.dart';
import 'package:tuiskindeck/mpc/mpc_device_assets.dart';
import 'package:tuiskindeck/mpc/mpc_discovery.dart';
import 'package:tuiskindeck/mpc/mpc_remote_models.dart';
import 'package:tuiskindeck/mpc/remote_overlay.dart';
import 'package:tuiskindeck/mpc/saved_mpcs.dart';
import 'package:tuiskindeck/mpc/xl_screen.dart';
import 'package:tuiskindeck/platform/project_store.dart';
import 'package:tuiskindeck/platform/skin_store_default.dart';
import 'package:tuiskindeck/play_display.dart';
import 'package:tuiskindeck/preview_state.dart';
import 'package:tuiskindeck/remote/sample_batch_dialog.dart';
import 'package:tuiskindeck/shape_artwork.dart';
import 'package:tuiskindeck/studio_curves.dart';
import 'package:tuiskindeck/scene/scene_renderer.dart';
import 'package:tuiskindeck/studio_theme.dart';
import 'package:tuiskindeck/widgets/onboarding_dialog.dart';
import 'package:tuiskindeck/widgets/studio_settings_dialog.dart';

const _out = String.fromEnvironment('OUT');
const _sizes = [Size(1280, 800), Size(1728, 1080)];

// -- The fake MPC -------------------------------------------------------------

const _projects = ['Night Drive', 'Tape Loops', 'Warehouse Set', 'Sbtest'];
const _samples = [
  'Kick 01.wav',
  'Kick 02.wav',
  'Snare Tight.wav',
  'Hat Closed.wav',
  'Hat Open.wav',
  'Bass C1.wav',
  'Pad Warm C3.wav',
  'Vox Chop.wav',
];

/// A WAV of three seconds whose audio is never read.
final Uint8List _wavHead = () {
  final data = ByteData(44);
  void tag(int at, String text) {
    for (var i = 0; i < 4; i++) {
      data.setUint8(at + i, text.codeUnitAt(i));
    }
  }

  tag(0, 'RIFF');
  data.setUint32(4, 36 + 529200, Endian.little);
  tag(8, 'WAVE');
  tag(12, 'fmt ');
  data.setUint32(16, 16, Endian.little);
  data.setUint16(20, 1, Endian.little);
  data.setUint16(22, 2, Endian.little);
  data.setUint32(24, 44100, Endian.little);
  data.setUint32(28, 176400, Endian.little);
  data.setUint16(32, 4, Endian.little);
  data.setUint16(34, 16, Endian.little);
  tag(36, 'data');
  data.setUint32(40, 529200, Endian.little);
  return data.buffer.asUint8List();
}();

class _FakeMpc implements MpcLanDevice {
  _FakeMpc(this.peer, this.screen);

  @override
  final String peer;
  final XlScreen screen;
  final _done = Completer<void>();

  @override
  Future<void> get done => _done.future;
  @override
  bool get isClosed => false;
  @override
  void close() {}
  @override
  String? remoteTouchBinary;
  @override
  String? detectedModel = 'MPC Key 61';
  @override
  String? customMidiPort;
  @override
  bool get xlCutoffReady => false;
  @override
  Future<String?> modelName() async => detectedModel;
  @override
  Future<String?> detectTouchBinary() async => null;
  @override
  Future<String?> detectMidiOutput() async => null;
  @override
  // Frames keep coming, as from a live capture.
  Stream<XlScreen> watchXlScreen() =>
      Stream.periodic(const Duration(milliseconds: 200), (_) => screen);
  @override
  Stream<RemoteOverlay?> watchOverlay() => const Stream.empty();

  @override
  Future<Uint8List> runShell(
    String command, {
    Uint8List? input,
    int limit = 64 * 1024,
    Duration operationTimeout = const Duration(minutes: 2),
  }) async {
    final script = input == null ? command : utf8.decode(input);
    Uint8List text(List<String> lines) => utf8.encode(lines.join('\n'));
    if (script.contains('Enhancements.')) {
      return text(['<VALUE name="Enhancements.Enabled" val="0"/>']);
    }
    if (script.contains("-iname '*.xpj'")) {
      return text([
        for (final (i, name) in _projects.indexed)
          '/nvme/Projects/$name.xpj\t/nvme/Projects/${name}_[ProjectData]\t${8 + i * 7}',
      ]);
    }
    if (script.contains("-iname '*.wav' -exec stat")) {
      final folder = RegExp("find '([^']+)'").firstMatch(script)![1];
      return text([
        for (final (i, name) in _samples.indexed)
          '${529244 + i * 91000}\t${1798700000 + i * 3600}\t$folder/$name',
      ]);
    }
    if (script.contains('tail -c +')) {
      final at = RegExp(r'tail -c \+(\d+)').firstMatch(script)!;
      final count = int.parse(RegExp(r'head -c (\d+)').firstMatch(script)![1]!);
      final from = math.min(int.parse(at[1]!) - 1, _wavHead.length);
      return _wavHead.sublist(from, math.min(from + count, _wavHead.length));
    }
    if (script.contains('emit_drive')) {
      return text(['/nvme\t976000000\t612000000\texfat', '/sdcard\t124000000\t88000000\texfat']);
    }
    if (script.contains('for sub in')) return text(['/nvme\t/nvme/Projects']);
    if (script.contains('for f in *')) {
      return text([
        'directory 4096 1798700000\tDrum Kits',
        'directory 4096 1798600000\tLoops',
        for (final (i, name) in _projects.indexed) ...[
          'regular file ${48213 + i * 900} ${1798700000 - i * 86400}\t$name.xpj',
          'directory 4096 ${1798700000 - i * 86400}\t${name}_[ProjectData]',
        ],
      ]);
    }
    return Uint8List(0);
  }

  @override
  dynamic noSuchMethod(Invocation invocation) =>
      throw UnsupportedError('The fake MPC has no ${invocation.memberName}');
}

/// Two seconds of a made-up stereo drum loop, for the waveform.
final Uint8List _wavAudio = () {
  const rate = 44100, frames = rate * 2;
  final data = ByteData(44 + frames * 4);
  data.buffer.asUint8List().setRange(0, 44, _wavHead);
  data.setUint32(4, 36 + frames * 4, Endian.little);
  data.setUint32(40, frames * 4, Endian.little);
  final noise = math.Random(3);
  for (var i = 0; i < frames; i++) {
    final beat = (i % (rate ~/ 2)) / rate;
    final kick = math.sin(2 * math.pi * 55 * beat) * math.exp(-9 * beat);
    final hat = (noise.nextDouble() * 2 - 1) * math.exp(-30 * ((beat + .25) % .5));
    for (final (channel, value) in [kick * .55 + hat * .12, kick * .4 + hat * .3].indexed) {
      data.setInt16(44 + i * 4 + channel * 2, (value * 32000).round(), Endian.little);
    }
  }
  return data.buffer.asUint8List();
}();

/// The curves the editor draws over a skin page, which the made-up skins here do not have.
Widget _curves() {
  final preview = PreviewState();
  for (final (id, value) in const [.2, .45, .6, .4, .15, .35, .5, .65, .1, .5].indexed) {
    preview.values[id] = value;
  }
  Widget graph(String kind, List<int> inputs) => studioCurves({
    'graph': {
      'kind': kind,
      'inputs': inputs,
      'rect': [40, 40, 1200, 548],
    },
    'nodes': <dynamic>[],
  }, preview)!;

  return ColoredBox(
    color: const Color(0xff100f0e),
    child: Column(
      children: [
        for (final row in [
          [
            playDisplay({
              'graph': {
                'kind': 'play',
                'inputs': [0, 1, 2, 3, 4, 5],
              },
            }, preview)!,
            graph('env', [0, 1, 2, 3, 4, 5, 6, 7, 8]),
          ],
          [
            graph('osc', [0, -1]),
            graph('filter1', [1, 2]),
          ],
        ])
          Expanded(
            child: Row(
              textDirection: TextDirection.ltr,
              children: [
                for (final child in row) Expanded(child: FittedBox(child: child)),
              ],
            ),
          ),
      ],
    ),
  );
}

// -- The fake assistant -------------------------------------------------------

Future<HttpServer> _assistant(String scene) async {
  final server = await HttpServer.bind(InternetAddress.loopbackIPv4, 0);
  var variant = 0;
  server.listen((request) async {
    final body = await utf8.decodeStream(request);
    final String content;
    if (body.contains('Return only {\\"questions')) {
      content = jsonEncode({
        'questions': [
          {
            'question': 'Which era should it feel like?',
            'options': ['1950s broadcast', '1970s tape', '1980s rack'],
          },
          {
            'question': 'What is the centrepiece?',
            'options': ['Two tape reels', 'One large VU meter', 'A row of knobs'],
          },
          {
            'question': 'How dark should the panel be?',
            'options': ['Dark', 'Mid', 'Light'],
          },
        ],
      });
    } else {
      const accents = ['#ffaa3c', '#7fd1c4', '#e8684a'];
      const notes = [
        'Warm olive deck with walnut cheeks and amber lamps.',
        'Cool gunmetal with teal accents.',
        'Black front with a red accent and larger knobs.',
      ];
      final source = jsonDecode(scene) as Map<String, dynamic>;
      (source['palette'] as Map)['accent'] = accents[variant % 3];
      content = jsonEncode({'note': notes[variant % 3], 'scene': source});
      variant++;
    }
    request.response.headers.contentType = ContentType.json;
    request.response.write(
      jsonEncode({
        'choices': [
          {
            'message': {'content': content},
          },
        ],
      }),
    );
    await request.response.close();
  });
  return server;
}

// -- Fonts --------------------------------------------------------------------

Future<void> _font(String family, List<String> files) async {
  final loader = FontLoader(family);
  for (final path in files) {
    final bytes = File(path).readAsBytesSync();
    loader.addFont(Future.value(ByteData.sublistView(bytes)));
  }
  await loader.load();
}

Future<void> _loadFonts() async {
  const system = '/System/Library/Fonts';
  for (final family in const [
    '.AppleSystemUIFont',
    'CupertinoSystemText',
    'CupertinoSystemDisplay',
    'Roboto',
  ]) {
    await _font(family, ['$system/SFNS.ttf']);
  }
  await _font('Menlo', ['$system/Menlo.ttc']);
  await _font('Titillium Web', [
    'assets/fonts/TitilliumWeb-Regular.ttf',
    'assets/fonts/TitilliumWeb-Bold.ttf',
  ]);
  final flutter = Platform.environment['FLUTTER_ROOT']!;
  await _font('MaterialIcons', [
    '$flutter/bin/cache/artifacts/material_fonts/MaterialIcons-Regular.otf',
  ]);
}

/// A style without a family, such as a button theme's, draws as boxes under the test binding, where the app
/// gets the system font. Give such text the system family and lay it out again before the picture is taken.
void _useSystemFont(RenderObject node) {
  if (node is RenderParagraph) node.text = _withFamily(node.text);
  if (node is RenderEditable && node.text != null) node.text = _withFamily(node.text!);
  node.visitChildren(_useSystemFont);
}

InlineSpan _withFamily(InlineSpan span) {
  if (span is! TextSpan || span.style?.fontFamily != null) return span;
  return TextSpan(
    text: span.text,
    children: span.children,
    style: (span.style ?? const TextStyle()).copyWith(fontFamily: '.AppleSystemUIFont'),
    recognizer: span.recognizer,
    mouseCursor: span.mouseCursor,
    semanticsLabel: span.semanticsLabel,
    locale: span.locale,
  );
}

// -- Fake data ----------------------------------------------------------------

/// The example scene, bound to the ids that the app derives from its parameter names.
({String text, ParameterCatalogue catalogue}) _example(String source) {
  final scene = jsonDecode(source) as Map<String, dynamic>;
  final parameters = (scene['parameters'] as List).cast<Map<String, dynamic>>();
  final catalogue = ParameterCatalogue.fromHost({
    'name': 'FIELDHAND 7',
    'parameters': [
      for (final p in parameters) {'index': p['index'], 'name': p['name']},
    ],
  });
  final ids = {for (final p in sceneParameters(catalogue)) p.index: p.id};
  final renamed = {for (final p in parameters) p['id']: ids[p['index']]};
  for (final p in parameters) {
    p['id'] = renamed[p['id']];
  }
  for (final page in scene['pages'] as List) {
    for (final element in page['elements'] as List) {
      if (element['param'] != null) element['param'] = renamed[element['param']];
    }
  }
  return (text: jsonEncode(scene), catalogue: catalogue);
}

Future<XlScreen> _mpcScreen(Scene scene) async {
  final picture = await composePreview(scene, await renderScene(scene));
  final recorder = ui.PictureRecorder();
  final canvas = ui.Canvas(recorder);
  canvas.drawColor(const ui.Color(0xff111111), ui.BlendMode.src);
  canvas.drawImage(picture, const ui.Offset(0, 86), ui.Paint());
  final frame = await recorder.endRecording().toImage(XlScreen.width, XlScreen.height);
  final bytes = (await frame.toByteData())!.buffer.asUint8List();
  // RGBA to the BGRA of the MPC.
  for (var i = 0; i < bytes.length; i += 4) {
    final red = bytes[i];
    bytes[i] = bytes[i + 2];
    bytes[i + 2] = red;
  }
  return XlScreen(bytes);
}

void main() {
  // One test for both sizes: assets cached by one test never complete in the next.
  testWidgets('render the screens', timeout: const Timeout(Duration(minutes: 8)), (tester) async {
    expect(_out, isNotEmpty, reason: 'Run tool/render_screens.sh');
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    debugDisableShadows = false;
    // Layout faults are listed at the end instead of stopping the run.
    final faults = <String>[];
    var current = 'start';
    final reportError = FlutterError.onError;
    FlutterError.onError = (details) {
      final text = details.toString();
      faults.add(
        '$current: ${details.exceptionAsString().split('\n').first}'
        '${text.contains('overflowed') ? '\n${text.substring(0, math.min(text.length, 1600))}' : ''}',
      );
    };
    HttpOverrides.global = null;
    var size = _sizes.first;
    tester.view.devicePixelRatio = 1;
    // Plugin channels that have no host here.
    for (final channel in const [
      'org.synthyboy.skin_studio/project_share',
      'tuiskindeck/commander',
    ]) {
      tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
        MethodChannel(channel),
        (_) async => null,
      );
    }
    FlutterSecureStorage.setMockInitialValues({});

    Future<void> settle([int frames = 12]) async {
      for (var i = 0; i < frames; i++) {
        await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 40)));
        await tester.pump(const Duration(milliseconds: 100));
      }
    }

    Future<void> shot(String name) async {
      current = '$name-${size.width.round()}';
      await settle();
      final view = tester.binding.renderViews.single;
      _useSystemFont(view);
      await tester.pump();
      // ignore: invalid_use_of_protected_member
      final layer = view.layer! as OffsetLayer;
      await tester.runAsync(() async {
        final image = await layer.toImage(Offset.zero & size);
        final png = await image.toByteData(format: ui.ImageByteFormat.png);
        image.dispose();
        File('$_out/$name-${size.width.round()}.png').writeAsBytesSync(png!.buffer.asUint8List());
      });
    }

    Future<bool> tap(Finder finder, [int frames = 12]) async {
      if (finder.evaluate().isEmpty) {
        faults.add('$current: nothing to tap for $finder');
        return false;
      }
      await tester.tap(finder.first, warnIfMissed: false);
      await settle(frames);
      return true;
    }

    late HttpServer server;
    late SdkKit kit;
    final store = MemorySkinStore();
    useStore(store);
    await tester.runAsync(() async {
      await _loadFonts();
      await loadMpcDevicePhotos();
      kit = SdkKit.parse(await rootBundle.loadString('assets/sdk_widgets.json'));
      final schema = await loadSceneSchema();
      final example = _example(await rootBundle.loadString('assets/scene/fieldhand7.scene.json'));
      final scene = Scene.parse(example.text, schema);
      server = await _assistant(example.text);
      await AiSettings.save({'textUrl': 'http://127.0.0.1:${server.port}/v1', 'textModel': 'demo'});
      await OnboardingPrefs.markCompleted();

      await SceneProject.create(
        projectStore(),
        SceneBrief(
          request: 'A portable tape colour unit',
          parameters: scene.parameters.values.toList(),
        ),
        SceneProposal(scene, example.text, 'Olive deck with walnut cheeks.', const []),
        example.catalogue,
      );
      await importSkinFiles(
        store,
        projectStore(),
        await renderScene(scene),
        skins: const [''],
        source: '',
        kind: 'zip',
        fallback: 'Classic deck',
        projectSettings: {'parameterCatalogue': example.catalogue.record},
      );

      for (final (host, model) in const [
        ('192.168.1.21', 'MPC Key 61'),
        ('192.168.1.22', 'MPC XL'),
      ]) {
        await saveMpcDevice(SavedMpcDevice(host: host, port: 22, user: 'root', model: model));
      }
      scanResultOverride = const [
        DiscoveredMpc(host: '192.168.1.21', modelGuess: 'MPC Key 61', likelyMpc: true),
        DiscoveredMpc(host: '192.168.1.23', modelGuess: 'MPC Live III', likelyMpc: true),
      ];
      const address = MpcAddress('192.168.1.21', 22, 'root');
      registerMpc(
        LanSession(_FakeMpc('192.168.1.21:22', await _mpcScreen(scene)), 'demo', address),
        activate: true,
      );
    });
    final audio = (
      info: WavFile.parse(_wavAudio).info,
      analysis: analyzeWavBytes(_wavAudio),
      samples: decodeWavSamples(_wavAudio),
    );
    sampleAnalysisOverride = (_) async => audio;

    Future<void> start({StudioThemeMode mode = StudioThemeMode.dark}) async {
      await tester.pumpWidget(const SizedBox());
      await tester.pumpWidget(
        ProviderScope(
          key: UniqueKey(),
          overrides: [bridgeProvider.overrideWithValue(DartToolBridge(store, kit))],
          child: StudioApp(mode: mode),
        ),
      );
      await settle(20);
    }

    // The sidebar comes first in the tree, before a page header of the same name.
    Future<void> page(String title) async {
      current = title.toLowerCase();
      await tap(find.text(title), 20);
    }

    for (final next in _sizes) {
      size = next;
      tester.view.physicalSize = size;
      await start(mode: StudioThemeMode.light);
      await shot('devices-light');
      await page('Samples');
      await tap(find.text('Night Drive'), 30);
      await tap(find.text('Kick 01'), 30);
      await shot('samples-process-light');

      await start();
      await shot('devices');
      await page('Files');
      // The listing of this computer is real file I/O, one step for each frame.
      await settle(60);
      await shot('files');
      await page('Samples');
      await tap(find.text('Night Drive'), 30);
      await shot('samples');
      await tap(find.text('Kick 01'), 30);
      await shot('samples-process');
      await tap(find.text('Reverse'), 10);
      await shot('samples-process-reversed');
      await page('Screen');
      await shot('screen-sharing-off');
      await tap(find.text('SSH capture'), 30);
      await shot('screen');
      await page('Skins');
      await shot('skins');

      current = 'new skin';
      await tap(find.text('New skin'), 20);
      await shot('new-skin');
      await tester.enterText(find.byType(TextField).last, 'A 1970s portable tape machine');
      await settle(4);
      await tap(find.text('Continue'));
      await tap(find.text('Fill in what I don’t know'), 30);
      await shot('new-skin-questions');
      await tap(find.text('Make 3 variants'), 90);
      await shot('new-skin-variants');
      await tap(find.text('Skins'), 20);

      await start();
      await page('Skins');
      current = 'scene editor';
      await tap(find.text('FIELDHAND 7'), 40);
      await shot('scene-editor');
      // A control in the Library, then the Library itself.
      await tap(find.text('Library'), 30);
      await shot('scene-library');
      await tap(find.text('Close'), 10);
      // The layer list, then the properties of a part picked in it.
      await tap(find.text('Layers'), 10);
      await shot('scene-layers');
      await tap(find.byType(ListTile).first, 10);
      await shot('scene-selected');

      await start();
      await page('Skins');
      current = 'classic editor';
      await tap(find.text('Classic deck'), 40);
      await shot('classic-editor');
      // A control picked in the layer list, then the Library tab.
      await tap(find.text('Knob-input'), 30);
      await shot('classic-selected');
      await tap(find.text('Library'), 40);
      await shot('classic-library');

      await start();
      current = 'settings';
      unawaited(showStudioSettings(tester.element(find.byType(AppShell))));
      await shot('settings');
      await tap(find.byIcon(Icons.close), 10);

      current = 'curves';
      await tester.pumpWidget(Directionality(textDirection: TextDirection.ltr, child: _curves()));
      await shot('curves');
      await tester.runAsync(() async {
        File('$_out/wave-strip.png').writeAsBytesSync(await waveStripArtwork(['sine', 'saw']));
      });
    }

    await tester.pumpWidget(const SizedBox());
    await tester.runAsync(() => server.close(force: true));
    await tester.pump(const Duration(seconds: 30));
    FlutterError.onError = reportError;
    debugDisableShadows = true;
    debugDefaultTargetPlatformOverride = null;
    tester.view.reset();
    for (final fault in faults.toSet()) {
      // ignore: avoid_print
      print('FAULT $fault');
    }
  });
}
